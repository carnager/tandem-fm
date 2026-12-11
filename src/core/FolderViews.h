#pragma once

#include "core/Sorting.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>

#include <atomic>
#include <optional>

namespace tandem {

struct FolderView {
    std::optional<SortSpec> sort;
    std::optional<bool> gridView;

    bool isEmpty() const { return !sort && !gridView; }
    bool operator==(const FolderView&) const = default;
};

// Saved sort order and view mode (list vs thumbnails) for individual folders.
// Thread-safe; stored as JSON in $XDG_DATA_HOME/tandem-fm/folder-views.json
// (or inside --config-dir when set) and loaded/saved off the UI thread.
class FolderViews : public QObject {
    Q_OBJECT
public:
    static FolderViews& instance();

    static bool enabled();
    static void setEnabled(bool on);

    void loadAsync();
    bool isLoaded() const { return m_loaded.load(); }
    void saveNow();  // blocking, small file; used at exit

    FolderView get(const QString& path) const;
    bool has(const QString& path) const;
    void setSort(const QString& path, const SortSpec& spec);
    void setGridView(const QString& path, bool grid);
    void reset(const QString& path);
    void resetAll();

    static QString normalizePath(const QString& path);

    QString storagePath() const;
    void setStoragePath(const QString& path);  // tests

signals:
    // Emitted when a folder's saved view changes (empty path: resetAll).
    void changed(const QString& path);
    // Emitted once the initial async load finishes.
    void loaded();

private:
    FolderViews() = default;
    void load();
    void scheduleSave();
    void pruneLocked();

    struct Entry {
        FolderView view;
        qint64 used = 0;
    };

    mutable QMutex m_mutex;
    QHash<QString, Entry> m_entries;
    QSet<QString> m_modified;  // paths changed/reset before load() finished
    QString m_storage;
    std::atomic<bool> m_loaded{false};
    std::atomic<bool> m_saveScheduled{false};
};

}  // namespace tandem
