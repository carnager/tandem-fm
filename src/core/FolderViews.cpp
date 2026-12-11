#include "core/FolderViews.h"

#include "core/ConfigDir.h"
#include "core/Util.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <vector>

namespace tandem {

namespace {

constexpr int kMaxEntries = 2000;
std::atomic<bool> g_enabled{true};

struct ColumnName {
    SortColumn col;
    QLatin1String name;
};

constexpr ColumnName kColumns[] = {
    {SortColumn::Name, QLatin1String("name")},
    {SortColumn::Ext, QLatin1String("ext")},
    {SortColumn::Size, QLatin1String("size")},
    {SortColumn::Time, QLatin1String("time")},
    {SortColumn::Attr, QLatin1String("attr")},
    {SortColumn::Owner, QLatin1String("owner")},
    {SortColumn::Group, QLatin1String("group")},
    {SortColumn::Octal, QLatin1String("octal")},
    {SortColumn::Created, QLatin1String("created")},
    {SortColumn::Accessed, QLatin1String("accessed")},
    {SortColumn::LinkTarget, QLatin1String("linkTarget")},
};

QString columnToName(SortColumn col)
{
    for (const auto& c : kColumns)
        if (c.col == col)
            return QString(c.name);
    return QStringLiteral("name");
}

std::optional<SortColumn> columnFromName(const QString& name)
{
    for (const auto& c : kColumns)
        if (name == c.name)
            return c.col;
    return std::nullopt;
}

}  // namespace

FolderViews& FolderViews::instance()
{
    static FolderViews v;
    return v;
}

bool FolderViews::enabled()
{
    return g_enabled.load();
}

void FolderViews::setEnabled(bool on)
{
    g_enabled.store(on);
}

QString FolderViews::normalizePath(const QString& path)
{
    QString p = path;
    const int schemeEnd = p.indexOf(QStringLiteral("://"));
    int minLen = 1;
    if (schemeEnd >= 0) {
        const int slashAfterHost = p.indexOf(QLatin1Char('/'), schemeEnd + 3);
        if (slashAfterHost < 0)
            return p;
        minLen = slashAfterHost + 1;  // keep "sftp://host/"
    }
    while (p.size() > minLen && p.endsWith(QLatin1Char('/')))
        p.chop(1);
    return p;
}

QString FolderViews::storagePath() const
{
    QMutexLocker lock(&m_mutex);
    if (!m_storage.isEmpty())
        return m_storage;
    if (!configDir().isEmpty())
        return QFileInfo(QSettings().fileName()).path() + QStringLiteral("/folder-views.json");
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/tandem-fm/folder-views.json");
}

void FolderViews::setStoragePath(const QString& path)
{
    {
        QMutexLocker lock(&m_mutex);
        m_storage = path;
        m_entries.clear();
        m_modified.clear();
        m_loaded.store(false);
    }
    emit changed(QString());
}

void FolderViews::loadAsync()
{
    ioPool()->start([this] { load(); });
}

void FolderViews::load()
{
    QFile f(storagePath());
    QHash<QString, Entry> disk;
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        const QJsonObject folders = doc.object().value(QStringLiteral("folders")).toObject();
        for (auto it = folders.constBegin(); it != folders.constEnd(); ++it) {
            const QString key = normalizePath(it.key());
            if (key.isEmpty() || !it.value().isObject())
                continue;
            const QJsonObject obj = it.value().toObject();
            Entry e;
            e.used = obj.value(QStringLiteral("used")).toInteger();
            if (obj.contains(QStringLiteral("sortColumn"))) {
                if (const auto col = columnFromName(obj.value(QStringLiteral("sortColumn")).toString())) {
                    SortSpec s;
                    s.column = *col;
                    s.descending = obj.value(QStringLiteral("sortDescending")).toBool(false);
                    s.foldersFirst = obj.value(QStringLiteral("foldersFirst")).toBool(true);
                    e.view.sort = s;
                }
            }
            if (obj.contains(QStringLiteral("gridView")) && obj.value(QStringLiteral("gridView")).isBool())
                e.view.gridView = obj.value(QStringLiteral("gridView")).toBool();
            if (!e.view.isEmpty())
                disk.insert(key, e);
        }
    }

    bool hadPendingEdits = false;
    {
        QMutexLocker lock(&m_mutex);
        // Edits or resets made before loading finished win over what was on disk.
        for (auto it = disk.cbegin(); it != disk.cend(); ++it)
            if (!m_modified.contains(it.key()))
                m_entries.insert(it.key(), it.value());
        hadPendingEdits = !m_modified.isEmpty();
        m_modified.clear();
        pruneLocked();
        m_loaded.store(true);
    }
    if (hadPendingEdits)
        scheduleSave();
    emit loaded();
}

void FolderViews::saveNow()
{
    QHash<QString, Entry> entries;
    {
        QMutexLocker lock(&m_mutex);
        entries = m_entries;
    }
    const QString path = storagePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonObject folders;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        if (it->view.isEmpty())
            continue;
        QJsonObject obj;
        if (it->view.sort) {
            obj.insert(QStringLiteral("sortColumn"), columnToName(it->view.sort->column));
            obj.insert(QStringLiteral("sortDescending"), it->view.sort->descending);
            obj.insert(QStringLiteral("foldersFirst"), it->view.sort->foldersFirst);
        }
        if (it->view.gridView)
            obj.insert(QStringLiteral("gridView"), *it->view.gridView);
        if (it->used > 0)
            obj.insert(QStringLiteral("used"), it->used);
        folders.insert(it.key(), obj);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("folders"), folders);

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    f.commit();
}

void FolderViews::scheduleSave()
{
    if (m_saveScheduled.exchange(true))
        return;
    postToUi([this] {
        QTimer::singleShot(1500, this, [this] {
            m_saveScheduled.store(false);
            if (m_loaded.load())
                ioPool()->start([this] { saveNow(); });
        });
    });
}

void FolderViews::pruneLocked()
{
    if (m_entries.size() <= kMaxEntries)
        return;
    std::vector<std::pair<qint64, QString>> order;
    order.reserve(size_t(m_entries.size()));
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
        order.emplace_back(it->used, it.key());
    std::sort(order.begin(), order.end());
    const size_t drop = order.size() - size_t(kMaxEntries);
    for (size_t i = 0; i < drop; ++i)
        m_entries.remove(order[i].second);
}

FolderView FolderViews::get(const QString& path) const
{
    const QString key = normalizePath(path);
    if (key.isEmpty())
        return {};
    QMutexLocker lock(&m_mutex);
    const auto it = m_entries.constFind(key);
    return it == m_entries.cend() ? FolderView{} : it->view;
}

bool FolderViews::has(const QString& path) const
{
    return !get(path).isEmpty();
}

void FolderViews::setSort(const QString& path, const SortSpec& spec)
{
    const QString key = normalizePath(path);
    if (key.isEmpty())
        return;
    {
        QMutexLocker lock(&m_mutex);
        Entry& e = m_entries[key];
        e.view.sort = spec;
        e.used = QDateTime::currentSecsSinceEpoch();
        if (!m_loaded.load())
            m_modified.insert(key);
        pruneLocked();
    }
    scheduleSave();
    emit changed(key);
}

void FolderViews::setGridView(const QString& path, bool grid)
{
    const QString key = normalizePath(path);
    if (key.isEmpty())
        return;
    {
        QMutexLocker lock(&m_mutex);
        Entry& e = m_entries[key];
        e.view.gridView = grid;
        e.used = QDateTime::currentSecsSinceEpoch();
        if (!m_loaded.load())
            m_modified.insert(key);
        pruneLocked();
    }
    scheduleSave();
    emit changed(key);
}

void FolderViews::reset(const QString& path)
{
    const QString key = normalizePath(path);
    if (key.isEmpty())
        return;
    bool removed = false;
    {
        QMutexLocker lock(&m_mutex);
        removed = m_entries.remove(key) > 0;
        if (!m_loaded.load())
            m_modified.insert(key);
    }
    if (removed)
        scheduleSave();
    emit changed(key);
}

void FolderViews::resetAll()
{
    {
        QMutexLocker lock(&m_mutex);
        m_entries.clear();
        m_modified.clear();
    }
    scheduleSave();
    emit changed(QString());
}

}  // namespace tandem
