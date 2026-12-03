#include "core/Shelves.h"

#include "core/TomlSettings.h"

#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QSettings>
#include <QTimer>

#include <algorithm>

namespace tandem {

namespace {
QString key(int shelf)
{
    return QStringLiteral("shelves/%1").arg(shelf);
}
}  // namespace

Shelves& Shelves::instance()
{
    static Shelves s;
    return s;
}

Shelves::Shelves()
{
    reload();
}

void Shelves::reload()
{
    QSettings s;
    m_items.clear();
    for (int n = 1; n <= kCount; ++n)
        m_items.append(s.value(key(n)).toStringList());
    int last = s.value(QStringLiteral("shelves/last"), 1).toInt();
    for (int old = kCount + 1; old <= 9; ++old) {
        const QStringList items = s.value(key(old)).toStringList();
        if (!s.contains(key(old)))
            continue;
        s.remove(key(old));
        if (items.isEmpty())
            continue;
        int to = kCount;
        for (int n = 1; n <= kCount; ++n)
            if (m_items[n - 1].isEmpty()) {
                to = n;
                break;
            }
        QStringList& onto = m_items[to - 1];
        for (const QString& p : items)
            if (!onto.contains(p))
                onto.append(p);
        s.setValue(key(to), onto);
        if (last == old)
            last = to;
    }
    m_last = std::clamp(last, 1, kCount);
    if (s.value(QStringLiteral("shelves/last"), 1).toInt() != m_last)
        s.setValue(QStringLiteral("shelves/last"), m_last);
    emit changed();
}

void Shelves::followFile()
{
    if (m_watcher)
        return;
    const QString file = stateFilePath();
    m_watcher = new QFileSystemWatcher(this);
    // The folder too: the file is replaced on every save, which ends a watch on it.
    m_watcher->addPath(QFileInfo(file).path());
    m_watcher->addPath(file);
    m_reloadTimer = new QTimer(this);
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(150);
    connect(m_reloadTimer, &QTimer::timeout, this, [this, file] {
        if (!m_watcher->files().contains(file) && QFileInfo::exists(file))
            m_watcher->addPath(file);
        const QList<QStringList> before = m_items;
        const int last = m_last;
        refresh();
        if (m_items != before || m_last != last)
            emit changed();
    });
    auto later = [this] { m_reloadTimer->start(); };
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, later);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, later);
}

void Shelves::refresh()
{
    QSettings s;
    for (int n = 1; n <= kCount; ++n)
        m_items[n - 1] = s.value(key(n)).toStringList();
    m_last = std::clamp(s.value(QStringLiteral("shelves/last"), m_last).toInt(), 1, int(kCount));
}

QStringList Shelves::items(int shelf) const
{
    return shelf >= 1 && shelf <= kCount ? m_items[shelf - 1] : QStringList();
}

QList<int> Shelves::used() const
{
    QList<int> out;
    for (int n = 1; n <= kCount; ++n)
        if (!m_items[n - 1].isEmpty())
            out.append(n);
    return out;
}

void Shelves::store(int shelf, const QStringList& items)
{
    m_items[shelf - 1] = items;
    QSettings s;
    if (items.isEmpty())
        s.remove(key(shelf));
    else
        s.setValue(key(shelf), items);
    emit changed();
}

int Shelves::add(int shelf, const QStringList& paths)
{
    if (shelf < 1 || shelf > kCount)
        return 0;
    refresh();
    QStringList items = m_items[shelf - 1];
    int added = 0;
    for (const QString& p : paths)
        if (!p.isEmpty() && !items.contains(p)) {
            items.append(p);
            ++added;
        }
    m_last = shelf;
    QSettings().setValue(QStringLiteral("shelves/last"), shelf);
    if (added)
        store(shelf, items);
    return added;
}

void Shelves::remove(int shelf, const QStringList& paths)
{
    if (shelf < 1 || shelf > kCount)
        return;
    refresh();
    QStringList items = m_items[shelf - 1];
    for (const QString& p : paths)
        items.removeAll(p);
    if (items != m_items[shelf - 1])
        store(shelf, items);
}

void Shelves::clear(int shelf)
{
    if (shelf < 1 || shelf > kCount)
        return;
    refresh();
    if (!m_items[shelf - 1].isEmpty())
        store(shelf, {});
}

}  // namespace tandem
