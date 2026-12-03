#include "ui/Portal.h"

#include "core/FolderHistory.h"
#include "core/Util.h"
#include "ui/Keymap.h"
#include "ui/PickWindow.h"

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QFile>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <functional>
#include <memory>

namespace tandem {

// A filter as the portal sends it: a name and its rules, type 0 a glob
// ("*.png"), 1 a MIME type ("image/png").
struct PortalRule {
    uint type = 0;
    QString pattern;
    bool operator==(const PortalRule&) const = default;
};
struct PortalFilter {
    QString name;
    QList<PortalRule> rules;
    bool operator==(const PortalFilter&) const = default;
};

}  // namespace tandem

Q_DECLARE_METATYPE(tandem::PortalRule)
Q_DECLARE_METATYPE(tandem::PortalFilter)

namespace tandem {

QDBusArgument& operator<<(QDBusArgument& arg, const PortalRule& r)
{
    arg.beginStructure();
    arg << r.type << r.pattern;
    arg.endStructure();
    return arg;
}

const QDBusArgument& operator>>(const QDBusArgument& arg, PortalRule& r)
{
    arg.beginStructure();
    arg >> r.type >> r.pattern;
    arg.endStructure();
    return arg;
}

QDBusArgument& operator<<(QDBusArgument& arg, const PortalFilter& f)
{
    arg.beginStructure();
    arg << f.name << f.rules;
    arg.endStructure();
    return arg;
}

const QDBusArgument& operator>>(const QDBusArgument& arg, PortalFilter& f)
{
    arg.beginStructure();
    arg >> f.name >> f.rules;
    arg.endStructure();
    return arg;
}

namespace {

template <typename T>
T optionOf(const QVariantMap& options, const char* key)
{
    const QVariant v = options.value(QLatin1String(key));
    if (v.metaType() == QMetaType::fromType<QDBusArgument>())
        return qdbus_cast<T>(v.value<QDBusArgument>());
    return v.value<T>();
}

// Paths come as bytes, ending in a NUL.
QString pathOption(const QVariantMap& options, const char* key)
{
    QByteArray bytes = options.value(QLatin1String(key)).toByteArray();
    while (bytes.endsWith('\0'))
        bytes.chop(1);
    return QFile::decodeName(bytes);
}

PickRequest::Filter toPick(const PortalFilter& f)
{
    PickRequest::Filter out;
    out.name = f.name;
    for (const PortalRule& r : f.rules)
        (r.type == 1 ? out.mimeTypes : out.globs) << r.pattern;
    return out;
}

}  // namespace

// What xdg-desktop-portal calls: one at a time per handle, each with its own
// dialog; the answer goes back when the dialog is done.
class PortalRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.impl.portal.Request")
public:
    using QObject::QObject;
    std::function<void()> close;
public Q_SLOTS:
    void Close()
    {
        if (close)
            close();
    }
};

class FileChooser : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.impl.portal.FileChooser")
public:
    explicit FileChooser(QObject* parent) : QObject(parent)
    {
        m_quit.setSingleShot(true);
        connect(&m_quit, &QTimer::timeout, qApp, &QCoreApplication::quit);
        m_quit.start(30000);  // started for a request that never came
    }

public Q_SLOTS:
    uint OpenFile(const QDBusObjectPath& handle, const QString& appId, const QString& parentWindow,
                  const QString& title, const QVariantMap& options, QVariantMap& results)
    {
        Q_UNUSED(appId) Q_UNUSED(parentWindow) Q_UNUSED(results)
        PickRequest r;
        r.kind = options.value(QStringLiteral("directory")).toBool() ? PickRequest::Kind::Folder : PickRequest::Kind::Open;
        r.multiple = options.value(QStringLiteral("multiple")).toBool();
        r.title = title;
        r.acceptLabel = options.value(QStringLiteral("accept_label")).toString();
        r.folder = pathOption(options, "current_folder");
        ask(handle, r, options, [](const QStringList& paths) { return paths; });
        return 0;
    }

    uint SaveFile(const QDBusObjectPath& handle, const QString& appId, const QString& parentWindow,
                  const QString& title, const QVariantMap& options, QVariantMap& results)
    {
        Q_UNUSED(appId) Q_UNUSED(parentWindow) Q_UNUSED(results)
        PickRequest r;
        r.kind = PickRequest::Kind::Save;
        r.title = title;
        r.acceptLabel = options.value(QStringLiteral("accept_label")).toString();
        r.folder = pathOption(options, "current_folder");
        r.name = options.value(QStringLiteral("current_name")).toString();
        if (const QString file = pathOption(options, "current_file"); !file.isEmpty()) {
            r.folder = parentPath(file);
            r.name = baseName(file);
        }
        ask(handle, r, options, [](const QStringList& paths) { return paths; });
        return 0;
    }

    // Several files at once: a folder is chosen, their names go into it.
    uint SaveFiles(const QDBusObjectPath& handle, const QString& appId, const QString& parentWindow,
                   const QString& title, const QVariantMap& options, QVariantMap& results)
    {
        Q_UNUSED(appId) Q_UNUSED(parentWindow) Q_UNUSED(results)
        PickRequest r;
        r.kind = PickRequest::Kind::Folder;
        r.title = title;
        r.acceptLabel = options.value(QStringLiteral("accept_label")).toString();
        r.folder = pathOption(options, "current_folder");
        QStringList names;
        for (QByteArray name : optionOf<QList<QByteArray>>(options, "files")) {
            while (name.endsWith('\0'))
                name.chop(1);
            names << QFile::decodeName(name);
        }
        ask(handle, r, options, [names](const QStringList& paths) {
            QStringList out;
            for (const QString& name : names)
                out << joinPath(paths.value(0), name);
            return out;
        });
        return 0;
    }

private:
    void ask(const QDBusObjectPath& handle, PickRequest request, const QVariantMap& options,
             std::function<QStringList(const QStringList&)> paths)
    {
        setDelayedReply(true);
        auto filters = optionOf<QList<PortalFilter>>(options, "filters");
        if (options.contains(QStringLiteral("current_filter"))) {
            const auto current = optionOf<PortalFilter>(options, "current_filter");
            if (!filters.contains(current))
                filters << current;
            request.filter = int(filters.indexOf(current));
        }
        for (const PortalFilter& f : std::as_const(filters))
            request.filters << toPick(f);

        const QDBusMessage call = message();
        QDBusConnection bus = connection();
        auto* req = new PortalRequest(this);
        bus.registerObject(handle.path(), req, QDBusConnection::ExportAllSlots);
        auto* window = new PickWindow(request);
        m_quit.stop();
        ++m_open;
        auto done = std::make_shared<bool>(false);
        // 0: chosen, 1: cancelled, 2: closed by the portal.
        auto reply = [this, call, bus, req, window, handle, done](uint code, const QVariantMap& results) mutable {
            if (*done)
                return;
            *done = true;
            bus.send(call.createReply({QVariant::fromValue(code), QVariant::fromValue(results)}));
            bus.unregisterObject(handle.path());
            req->deleteLater();
            window->deleteLater();
            if (--m_open == 0)
                m_quit.start(1000);  // the answer is sent first
        };
        connect(window, &PickWindow::chosen, this, [reply, window, filters, paths](const QStringList& chosen) mutable {
            QStringList uris;
            for (const QString& p : paths(chosen))
                uris << QString::fromUtf8(QUrl::fromLocalFile(p).toEncoded());
            QVariantMap results{{QStringLiteral("uris"), uris}};
            if (!filters.isEmpty())
                results.insert(QStringLiteral("current_filter"), QVariant::fromValue(filters.value(window->filter())));
            reply(0, results);
        });
        connect(window, &PickWindow::closed, this, [reply]() mutable { reply(1, {}); });
        req->close = [reply]() mutable { reply(2, {}); };
        window->show();
        window->raise();
        window->activateWindow();
    }

    QTimer m_quit;
    int m_open = 0;
};

int runPortal(QApplication& app)
{
    // The picker's name: window rules for it (floating) apply to the dialog too.
    QGuiApplication::setDesktopFileName(QStringLiteral("tandem-fm-pick"));
    QApplication::setQuitOnLastWindowClosed(false);
    FolderHistory::instance().loadAsync();
    Keymap::instance().load();
    qDBusRegisterMetaType<PortalRule>();
    qDBusRegisterMetaType<QList<PortalRule>>();
    qDBusRegisterMetaType<PortalFilter>();
    qDBusRegisterMetaType<QList<PortalFilter>>();
    qDBusRegisterMetaType<QList<QByteArray>>();
    QDBusConnection bus = QDBusConnection::sessionBus();
    auto* chooser = new FileChooser(&app);
    if (!bus.isConnected() || !bus.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"), chooser,
                                                  QDBusConnection::ExportAllSlots)) {
        std::fputs("tandem-fm: no session bus\n", stderr);
        return 1;
    }
    if (!bus.registerService(QStringLiteral("org.freedesktop.impl.portal.desktop.tandem"))) {
        std::fputs("tandem-fm: the file dialog service is already running\n", stderr);
        return 1;
    }
    return app.exec();
}

}  // namespace tandem

#include "Portal.moc"
