#include "ui/Portal.h"

#include "core/FolderHistory.h"
#include "core/Util.h"
#include "ui/Keymap.h"
#include "ui/PickWindow.h"

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <functional>
#include <memory>
#include <optional>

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

namespace {
constexpr char kBusAddress[] = "DBUS_SESSION_BUS_ADDRESS";

// libdbus reads the variable once and remembers it, for
// QDBusConnection::SessionBus too: connections made around PortalStartGuard
// name the address themselves.
QDBusConnection connectToSessionBus(const QString& name)
{
    QString address = qEnvironmentVariable(kBusAddress);
    if (address.isEmpty())
        address = QStringLiteral("unix:path=") + qEnvironmentVariable("XDG_RUNTIME_DIR") + QStringLiteral("/bus");
    return QDBusConnection::connectToBus(address, name);
}
}  // namespace

PortalStartGuard::PortalStartGuard()
{
    const QString name = QStringLiteral("tandem-portal-check");
    {
        const QDBusConnection bus = connectToSessionBus(name);
        m_active = bus.isConnected()
                   && !bus.interface()->isServiceRegistered(QStringLiteral("org.freedesktop.portal.Desktop"));
    }
    QDBusConnection::disconnectFromBus(name);
    if (!m_active)
        return;
    m_wasSet = qEnvironmentVariableIsSet(kBusAddress);
    m_address = qgetenv(kBusAddress);
    qputenv(kBusAddress, "disabled:");
}

PortalStartGuard::~PortalStartGuard()
{
    if (!m_active)
        return;
    if (m_wasSet)
        qputenv(kBusAddress, m_address);
    else
        qunsetenv(kBusAddress);
}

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
    if (!bus.isConnected())  // PortalStartGuard hid it; Qt doesn't try again
        bus = connectToSessionBus(QStringLiteral("tandem-portal"));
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

namespace {

QMutex g_portalTestMutex;
std::optional<PortalTestEnv> g_portalTestEnv;

constexpr QLatin1StringView kFileChooserKey("org.freedesktop.impl.portal.FileChooser");
constexpr QLatin1StringView kTandemBackend("tandem");

QStringList splitEnvPaths(const char* name, const QStringList& fallback)
{
    const QString raw = qEnvironmentVariable(name);
    QStringList out;
    for (const QString& part : raw.split(QLatin1Char(':'), Qt::SkipEmptyParts)) {
        const QString clean = QDir::cleanPath(part);
        if (!clean.isEmpty() && !out.contains(clean))
            out << clean;
    }
    return out.isEmpty() ? fallback : out;
}

void appendUnique(QStringList& list, const QString& path)
{
    const QString clean = QDir::cleanPath(path);
    if (!clean.isEmpty() && !list.contains(clean))
        list << clean;
}

QStringList sanitizeDesktops(const QStringList& raw)
{
    QStringList out;
    for (const QString& d : raw) {
        const QString lower = d.trimmed().toLower();
        if (lower.isEmpty() || lower == QLatin1String(".") || lower == QLatin1String("..")
            || lower.contains(QLatin1Char('/')))
            continue;
        if (!out.contains(lower))
            out << lower;
    }
    return out;
}

struct ResolvedPortalEnv {
    QString configHome;
    QStringList configDirs;
    QString dataHome;
    QStringList dataDirs;
    QStringList desktops;
    std::function<bool()> restartPortal;
    bool isTest = false;
};

ResolvedPortalEnv resolvePortalEnv()
{
    {
        QMutexLocker lock(&g_portalTestMutex);
        if (g_portalTestEnv) {
            ResolvedPortalEnv env;
            env.configHome = QDir::cleanPath(g_portalTestEnv->configHome);
            env.configDirs = g_portalTestEnv->configDirs;
            env.dataHome = QDir::cleanPath(g_portalTestEnv->dataHome);
            env.dataDirs = g_portalTestEnv->dataDirs;
            env.desktops = sanitizeDesktops(g_portalTestEnv->desktops);
            env.restartPortal = g_portalTestEnv->restartPortal;
            env.isTest = true;
            return env;
        }
    }
    ResolvedPortalEnv env;
    const QString home = QDir::homePath();
    const QString xdgConfigHome = qEnvironmentVariable("XDG_CONFIG_HOME");
    env.configHome = QDir::cleanPath(xdgConfigHome.isEmpty() ? joinPath(home, QStringLiteral(".config")) : xdgConfigHome);
    env.configDirs = splitEnvPaths("XDG_CONFIG_DIRS", {QStringLiteral("/etc/xdg")});
    appendUnique(env.configDirs, QStringLiteral("/etc"));
    const QString xdgDataHome = qEnvironmentVariable("XDG_DATA_HOME");
    env.dataHome = QDir::cleanPath(xdgDataHome.isEmpty() ? joinPath(home, QStringLiteral(".local/share")) : xdgDataHome);
    env.dataDirs = splitEnvPaths("XDG_DATA_DIRS", {QStringLiteral("/usr/local/share"), QStringLiteral("/usr/share")});
    appendUnique(env.dataDirs, QStringLiteral("/usr/share"));
    env.desktops = sanitizeDesktops(
        qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(QLatin1Char(':'), Qt::SkipEmptyParts));
    return env;
}

bool portalFilesInstalled(const ResolvedPortalEnv& env)
{
    bool hasPortal = false;
    if (!env.isTest) {
        const QString overrideDir = qEnvironmentVariable("XDG_DESKTOP_PORTAL_DIR");
        if (!overrideDir.isEmpty() && QFileInfo(joinPath(overrideDir, QStringLiteral("tandem.portal"))).isFile())
            hasPortal = true;
    }
    for (const QString& d : env.dataDirs) {
        if (QFileInfo(joinPath(d, QStringLiteral("xdg-desktop-portal/portals/tandem.portal"))).isFile()) {
            hasPortal = true;
            break;
        }
    }
    if (!hasPortal)
        return false;

    const QString relService = QStringLiteral("dbus-1/services/org.freedesktop.impl.portal.desktop.tandem.service");
    if (!env.dataHome.isEmpty() && QFileInfo(joinPath(env.dataHome, relService)).isFile())
        return true;
    for (const QString& d : env.dataDirs) {
        if (QFileInfo(joinPath(d, relService)).isFile())
            return true;
    }
    return false;
}

QStringList candidateConfNames(const QStringList& desktops)
{
    QStringList names;
    for (const QString& d : desktops)
        names << (d + QStringLiteral("-portals.conf"));
    names << QStringLiteral("portals.conf");
    return names;
}

QString findConfIn(const QString& baseDir, const QStringList& names)
{
    if (baseDir.isEmpty())
        return {};
    const QString dir = joinPath(baseDir, QStringLiteral("xdg-desktop-portal"));
    for (const QString& name : names) {
        const QString path = joinPath(dir, name);
        if (QFileInfo(path).isFile())
            return path;
    }
    return {};
}

QString readUtf8(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

QString normalizeForCompare(QString text)
{
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    while (text.endsWith(QLatin1Char('\n')))
        text.chop(1);
    return text;
}

QString firstBackend(const QString& value)
{
    for (const QString& part : value.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty())
            return trimmed;
    }
    return {};
}

bool isTandemEnabledInText(const QString& text)
{
    bool inPreferred = false;
    bool hasFileChooser = false;
    QString fileChooserVal;
    QString defaultVal;
    for (QString line : QString(text).replace(QLatin1String("\r\n"), QLatin1String("\n")).split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#')) || trimmed.startsWith(QLatin1Char(';')))
            continue;
        if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))) {
            inPreferred = trimmed.mid(1, trimmed.size() - 2).trimmed() == QLatin1String("preferred");
            continue;
        }
        if (!inPreferred)
            continue;
        const qsizetype eq = line.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed();
        const QString val = line.mid(eq + 1).trimmed();
        if (key == kFileChooserKey) {
            hasFileChooser = true;
            fileChooserVal = val;
        } else if (key == QLatin1String("default")) {
            defaultVal = val;
        }
    }
    return (hasFileChooser ? firstBackend(fileChooserVal) : firstBackend(defaultVal)) == kTandemBackend;
}

QString updateBackendList(const QString& rawVal, bool enable)
{
    const QString trimmedVal = rawVal.trimmed();
    const bool trailingSemi = trimmedVal.endsWith(QLatin1Char(';'));
    QStringList backends;
    for (const QString& part : trimmedVal.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QString b = part.trimmed();
        if (!b.isEmpty() && b != kTandemBackend && !backends.contains(b))
            backends << b;
    }
    if (enable)
        backends.prepend(QString(kTandemBackend));
    if (backends.isEmpty())
        return {};
    QString joined = backends.join(QLatin1Char(';'));
    if (trailingSemi)
        joined += QLatin1Char(';');
    return joined;
}

QString editPortalsConf(QString text, bool enable)
{
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    QStringList lines;
    if (!text.isEmpty()) {
        if (text.endsWith(QLatin1Char('\n')))
            text.chop(1);
        lines = text.split(QLatin1Char('\n'));
    }

    int prefHeader = -1;
    int lastInPref = -1;
    QList<int> fileChooserLines;
    QList<int> defaultLines;
    bool inPreferred = false;

    for (int i = 0; i < lines.size(); ++i) {
        const QString trimmed = lines[i].trimmed();
        if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))) {
            const bool nowPref = trimmed.mid(1, trimmed.size() - 2).trimmed() == QLatin1String("preferred");
            if (nowPref && prefHeader < 0) {
                prefHeader = i;
                lastInPref = i;
                inPreferred = true;
            } else {
                inPreferred = false;
            }
            continue;
        }
        if (!inPreferred)
            continue;
        if (!trimmed.isEmpty())
            lastInPref = i;
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#')) || trimmed.startsWith(QLatin1Char(';')))
            continue;
        const qsizetype eq = lines[i].indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key = lines[i].left(eq).trimmed();
        if (key == kFileChooserKey)
            fileChooserLines << i;
        else if (key == QLatin1String("default"))
            defaultLines << i;
    }

    if (enable) {
        if (prefHeader < 0) {
            if (!lines.isEmpty() && !lines.last().trimmed().isEmpty())
                lines << QString();
            lines << QStringLiteral("[preferred]") << QStringLiteral("default=*")
                  << QStringLiteral("org.freedesktop.impl.portal.FileChooser=tandem");
        } else if (!fileChooserLines.isEmpty()) {
            const int keep = fileChooserLines.last();
            const qsizetype eq = lines[keep].indexOf(QLatin1Char('='));
            const QString val = updateBackendList(lines[keep].mid(eq + 1), true);
            lines[keep] = QStringLiteral("org.freedesktop.impl.portal.FileChooser=") + val;
            for (int i = fileChooserLines.size() - 2; i >= 0; --i)
                lines.removeAt(fileChooserLines[i]);
        } else {
            lines.insert(lastInPref + 1, QStringLiteral("org.freedesktop.impl.portal.FileChooser=tandem"));
        }
    } else {
        for (int i = fileChooserLines.size() - 1; i >= 0; --i) {
            const int idx = fileChooserLines[i];
            const qsizetype eq = lines[idx].indexOf(QLatin1Char('='));
            const QString val = updateBackendList(lines[idx].mid(eq + 1), false);
            if (val.isEmpty())
                lines.removeAt(idx);
            else
                lines[idx] = QStringLiteral("org.freedesktop.impl.portal.FileChooser=") + val;
        }
        if (fileChooserLines.isEmpty()) {
            for (int i = defaultLines.size() - 1; i >= 0; --i) {
                const int idx = defaultLines[i];
                const qsizetype eq = lines[idx].indexOf(QLatin1Char('='));
                const QString rawVal = lines[idx].mid(eq + 1);
                if (firstBackend(rawVal) == kTandemBackend) {
                    const QString val = updateBackendList(rawVal, false);
                    if (val.isEmpty())
                        lines.removeAt(idx);
                    else
                        lines[idx] = QStringLiteral("default=") + val;
                }
            }
        }
    }

    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    return lines.isEmpty() ? QString() : lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

// True when disabling left only the minimal boilerplate Tandem generated with no template.
bool isMinimalBoilerplate(const QString& text)
{
    for (const QString& line : QString(text).replace(QLatin1String("\r\n"), QLatin1String("\n")).split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed == QLatin1String("[preferred]"))
            continue;
        const qsizetype eq = trimmed.indexOf(QLatin1Char('='));
        if (eq > 0 && trimmed.left(eq).trimmed() == QLatin1String("default")
            && trimmed.mid(eq + 1).trimmed() == QLatin1String("*"))
            continue;
        return false;
    }
    return true;
}

PortalStatus inspectPortal(const ResolvedPortalEnv& env)
{
    PortalStatus status;
    status.installed = portalFilesInstalled(env);
    const QStringList names = candidateConfNames(env.desktops);
    const QString userFile = findConfIn(env.configHome, names);

    QStringList systemBases = env.configDirs;
    if (!env.dataHome.isEmpty())
        systemBases << env.dataHome;
    systemBases << env.dataDirs;
    for (const QString& base : std::as_const(systemBases)) {
        status.templateFile = findConfIn(base, names);
        if (!status.templateFile.isEmpty())
            break;
    }

    status.activeFile = !userFile.isEmpty() ? userFile : status.templateFile;
    const QString userDir = joinPath(env.configHome, QStringLiteral("xdg-desktop-portal"));
    if (!userFile.isEmpty()) {
        status.targetFile = userFile;
    } else if (!status.templateFile.isEmpty() && baseName(status.templateFile) != QLatin1String("portals.conf")) {
        status.targetFile = joinPath(userDir, baseName(status.templateFile));
    } else if (!env.desktops.isEmpty()) {
        status.targetFile = joinPath(userDir, env.desktops.first() + QStringLiteral("-portals.conf"));
    } else {
        status.targetFile = joinPath(userDir, QStringLiteral("portals.conf"));
    }

    if (!status.activeFile.isEmpty())
        status.enabled = isTandemEnabledInText(readUtf8(status.activeFile));
    return status;
}

bool restartDesktopPortal(const ResolvedPortalEnv& env)
{
    if (env.restartPortal)
        return env.restartPortal();
    if (env.isTest)
        return true;
    if (QStandardPaths::findExecutable(QStringLiteral("systemctl")).isEmpty())
        return false;
    QProcess p;
    p.start(QStringLiteral("systemctl"),
            {QStringLiteral("--user"), QStringLiteral("restart"), QStringLiteral("xdg-desktop-portal")});
    if (!p.waitForFinished(5000)) {
        p.kill();
        p.waitForFinished(1000);
        return false;
    }
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

}  // namespace

bool portalConfigSupported() { return true; }

PortalStatus readPortalStatus() { return inspectPortal(resolvePortalEnv()); }

PortalApplyResult setPortalEnabled(bool enable)
{
    const ResolvedPortalEnv env = resolvePortalEnv();
    const PortalStatus status = inspectPortal(env);
    PortalApplyResult out;
    out.targetFile = status.targetFile;

    const bool userExists = QFileInfo(status.targetFile).isFile();
    const QString sourceText = userExists ? readUtf8(status.targetFile)
                                          : (status.templateFile.isEmpty() ? QString() : readUtf8(status.templateFile));
    const QString newText = editPortalsConf(sourceText, enable);

    bool removeTarget = false;
    if (!enable) {
        const bool sameAsTemplate = !status.templateFile.isEmpty()
            && baseName(status.targetFile) == baseName(status.templateFile)
            && normalizeForCompare(newText) == normalizeForCompare(readUtf8(status.templateFile));
        const bool emptyBoilerplate = status.templateFile.isEmpty() && isMinimalBoilerplate(newText);
        removeTarget = sameAsTemplate || emptyBoilerplate;
    }

    if (removeTarget) {
        if (userExists) {
            QFile f(status.targetFile);
            if (!f.remove()) {
                out.error = f.errorString();
                return out;
            }
        }
    } else {
        if (!QDir().mkpath(parentPath(status.targetFile))) {
            out.error = QStringLiteral("Could not create %1").arg(parentPath(status.targetFile));
            return out;
        }
        QSaveFile f(status.targetFile);
        if (!f.open(QIODevice::WriteOnly)) {
            out.error = f.errorString();
            return out;
        }
        f.write(newText.toUtf8());
        if (!f.commit()) {
            out.error = f.errorString();
            return out;
        }
    }

    out.ok = true;
    out.restarted = restartDesktopPortal(env);
    return out;
}

void setPortalTestEnv(const PortalTestEnv* env)
{
    QMutexLocker lock(&g_portalTestMutex);
    if (env)
        g_portalTestEnv = *env;
    else
        g_portalTestEnv.reset();
}

}  // namespace tandem

#include "Portal.moc"
