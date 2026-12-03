#pragma once

#include "core/FileEntry.h"
#include "core/Sorting.h"

#include <QFrame>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <vector>

class QLabel;
class QLineEdit;
class QCheckBox;
class QProgressBar;
class QSlider;
class QTabBar;
class QToolButton;

namespace tandem {

class DirTab;
class FuzzyPopup;
struct PopupItem;
class PathBar;
class FileView;

class Panel : public QFrame {
    Q_OBJECT
public:
    static constexpr int kCardInset = 3;      // room for the active panel's glow
    static constexpr double kCardRadius = 12;
    explicit Panel(QWidget* parent = nullptr);

    QWidget* starButton() const;  // the key popup opens under it
    DirTab* tab() const;
    FileView* view() const { return m_view; }
    QString path() const;
    const FileEntry* currentEntry() const;
    QString currentName() const;
    QString currentPath() const;      // full path of the cursor entry ("" on "..")
    QStringList selectedPaths() const; // override, else marked entries, else the cursor entry
    bool selectionHasFolder() const;   // among selectedPaths(), as listed
    // While a context menu runs, commands act on what was right-clicked.
    void setSelectionOverride(const QStringList& paths) { m_override = paths; }
    bool hasSelectionOverride() const { return !m_override.isEmpty(); }
    bool isActive() const { return m_active; }
    void setActive(bool active);

    void navigate(const QString& path, const QString& focus = {});
    void refresh();
    void openCurrent();
    void stepInto();  // like openCurrent, but files are left alone
    void enterCurrent();  // Ctrl+PgDn: also browses into files of any type as archives

    // Archive locations (read-only for now).
    bool inArchive() const;
    bool isRemote() const;  // on a server through a native backend (sftp://, …)
    QString archivePath() const;
    QString innerPath(const QString& path) const;  // path inside the archive
    void goUp();
    void back();
    void forward();
    void cancelLoading();

    // Tabs have fixed numbers (like yazi): slot 0 takes the lowest free one.
    // Asking for a slot that exists just switches to it.
    DirTab* addTab(const QString& path, bool activate = true, int slot = 0, const QString& focus = {});
    // A pinned tab stays unless force (its own menu's "Close tab").
    void closeCurrentTab(bool force = false);
    void togglePinTab();
    void cycleTab(int step);
    void selectSlot(int slot);  // Alt+1…9: go to tab N, creating it here if needed
    QStringList tabPaths() const;
    QList<bool> tabGrids() const;  // which tabs show thumbnails
    QList<bool> tabPins() const;   // which are pinned
    QList<int> tabSlots() const;
    int currentTabIndex() const;  // these four leave out tabs of search results
    void restoreTabs(const QStringList& paths, int current, const QList<int>& numbers = {},
                     const QList<bool>& grids = {}, const QList<bool>& pins = {});
    // Closes every tab but the pinned ones and opens these instead (a workspace).
    void replaceTabs(const QStringList& paths, int current, const QList<int>& numbers = {},
                     const QList<bool>& grids = {});

    void sortBy(SortColumn column);
    SortSpec sortSpec() const;
    void setSortSpec(const SortSpec& spec);
    void setShowHidden(bool on);
    bool showHidden() const { return m_showHidden; }
    void markGroup(int mode);
    void markAll(bool on);
    void markNames(const QStringList& names);  // names or paths in the shown folder
    void unmarkAll() { markAll(false); }
    void computeCurrentSize();
    void computeAllSizes();
    void startRename();
    void doRename(const QString& from, const QString& to);  // inside the current folder, off the UI thread
    void expectName(const QString& name);
    void focusPathEdit();
    void startFilter();
    // Ctrl+Shift+F: the filter bar, matching files in all subfolders too.
    void startDeepFilter();
    void startSearchBar();  // Alt+F7
    void clearFilter();
    void showMountMenu();
    void updateKeyHints();  // tooltips naming keys, after they changed
    void showLocations(bool server = false);  // server: Ctrl+K, a server address is asked for
    void toggleThumbnails();  // remembered for this folder
    void applyViewMode();
    QList<PopupItem> locationItems();
    // sftp://…, smb://…, user@host:path, …: mount through GVfs, then open.
    void connectTo(const QString& uri);
    void goTo(QString typed);  // a folder, server location or server address, as typed
    static QString takePassword(const QString& location);
    void disconnectMount(const QString& path);
    void showMessage(const QString& text, bool error = false);

    void setVimKeys(bool on);
    void setArrowFolders(bool on);
    void zoomBy(int step);  // +1 bigger, -1 smaller, 0 back to normal
    void syncZoom();        // the slider shows the zoom of what is shown
    QFrame* selectionBar() const { return m_selectionBar; }
    // A copy, move or extraction into the shown folder, as it happens (nullptr: none).
    void showTransfer(class Job* job, const QString& text);
    // The columns in their order, by name: "size 92" (its width), "-owner"
    // (hidden). Saved like this, columns added later don't upset it.
    QStringList columnLayout() const;
    void setColumnLayout(const QStringList& layout);
    // The same from the header state older versions saved (five columns).
    static QStringList columnLayoutFromHeaderState(const QByteArray& state);

signals:
    void activated(Panel* panel);
    void switchRequested();
    void openFileRequested(const QString& path);
    void zoomRequested(bool grid, int value);  // list percent, or thumbnail size
    void commandIdRequested(const QString& id);  // modal keys
    void fileDragging(bool on);                  // files dragged from here
    void dropRequested(const QStringList& locations, const QString& targetDir, Qt::DropAction action);
    void stateChanged();
    void statusChanged();  // folder, tab or selection: what the status line shows changed
    void contextMenuRequested(Panel* panel, const QPoint& globalPos, bool onItem);
    void renamed(const QString& dir, const QString& from, const QString& to);
    // Inside an archive renames are archive rewrites, which MainWindow queues.
    void archiveRenameRequested(const QString& from, const QString& to);
    void trashRequested();
    // The servers window; uri: show that saved server, or start one from it.
    void serversRequested(const QString& uri);
    void cursorChanged(Panel* panel);
    void paletteRequested();
    void bookmarkJumpRequested(const QString& keys);
    void bookmarkAssignRequested();
    void bookmarksRequested();  // the bookmark list (Ctrl+D), from Locations
    void commandRequested();

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;

private:
    void bindTab(DirTab* t);
    void showTab(int index);
    void onListingReady(DirTab* t, const QString& focus);
    void updateHeader();
    void updateStar();  // ☆ or ★ and the key, for this folder
    void updateStatus();
    void updateActiveStyle();
    void applyDefaultColumns();
    void applyColumnLayout();  // m_columnLayout, over the defaults
    void startQuickSearch(const QString& text);
    void quickSearchFind(int direction, bool includeCurrent);
    void endQuickSearch();
    void positionSearch();
    int tabIndexOf(DirTab* t) const;
    void updateTabTitles();
    void sortTabs();  // pinned first, then by number
    void showTabMenu(const QPoint& pos);
    int lowestFreeSlot() const;

    std::vector<DirTab*> m_tabs;
    int m_current = -1;
    bool m_active = false;
    bool m_showHidden = false;
    SortSpec m_sort;

    QTabBar* m_tabBar;
    QWidget* m_header;
    QToolButton* m_mountButton;
    QToolButton* m_star;
    PathBar* m_pathBar;
    QWidget* m_freeLabel;  // free space: a little bar and the amount
    QLabel* m_placeLabel;  // server and protocol, when on one
    QLabel* m_branchLabel;
    QToolButton* m_searchChip;
    QWidget* m_searchBar;
    QLineEdit* m_searchEdit;
    QCheckBox* m_searchAll;
    QLabel* m_searchInfo;
    void runSearch();
    void updateSearchUi();
    FileView* m_view;
    QLabel* m_status;
    QFrame* m_selectionBar = nullptr;
    QFrame* m_transfer = nullptr;
    QLabel* m_transferText = nullptr;
    QProgressBar* m_transferBar = nullptr;
    QToolButton* m_transferPause = nullptr;
    QPointer<class Job> m_transferJob;
    qint64 m_transferBytes = 0, m_transferMs = 0;
    qint64 m_transferSince = 0;    // since when a transfer has been going on here
    qint64 m_transferShownAt = 0;  // when the bar appeared
    QTimer m_transferHide;
    static constexpr qint64 kTransferDelay = 800;   // ms before the bar shows
    static constexpr qint64 kTransferMinShow = 1000;  // ms it stays once shown
    double m_transferSpeed = 0;
    QSlider* m_zoom = nullptr;
    QLineEdit* m_search;
    QWidget* m_filterBar;
    QLineEdit* m_filterEdit;
    QLabel* m_filterInfo;
    QCheckBox* m_filterAll;  // through all subfolders: hidden and ignored files too
    QLabel* m_filterLabel;
    QString m_pendingFilter;  // for the folder listing on its way (Alt+S from subfolders)
    void showFilterBarFor(DirTab* t);
    DirTab* resultsTab();  // this one if it shows results, else a new one
    void leaveResults();   // its tab closes if it was opened for them
    std::vector<DirTab*> keptTabs() const;
    void toggleFilterDepth();

    QTimer m_loadingTimer;
    QTimer m_messageTimer;
    QString m_message;
    bool m_messageError = false;
    QByteArray m_headerState;  // while switching tabs
    QStringList m_columnLayout;  // the saved one, until a tab shows
    QStringList m_override;
    QString m_lastSearch;
    QString m_pathBeforeReset;
    int m_scrollBeforeReset = 0;
    int m_rowBeforeReset = 0;
    FuzzyPopup* m_locations = nullptr;
    bool m_locationsForServer = false;  // opened by Ctrl+K: a bare name is a host
};

}  // namespace tandem
