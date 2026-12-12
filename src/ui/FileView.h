#pragma once

#include <QStyledItemDelegate>
#include <QSet>
#include <QTreeView>
#include <QUrl>

#include "core/Mounts.h"

#include <functional>

namespace tandem {

class FileModel;

class ThumbGrid;

class FileDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit FileDelegate(QTreeView* view);
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
    void setEditorData(QWidget* editor, const QModelIndex& idx) const override;
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;

private:
    QTreeView* m_view;
};

class FileView : public QTreeView {
    Q_OBJECT
public:
    explicit FileView(QWidget* parent = nullptr);

    FileModel* fileModel() const;
    void setActive(bool active);
    // The filter or quick search drives this list: its cursor shows as focused.
    void setTypingFor(bool on);
    bool isActive() const { return m_active; }
    // The cursor of the list the keys go to is a solid bar in the accent colour.
    bool solidCursor(int row) const;
    // Which column the "colour by type" setting paints.
    static bool coloredByType(int column, bool typeColumnHidden);
    int currentRow() const { return currentIndex().row(); }
    void setVimKeys(bool on) { m_vim = on; if (!on) setVisual(0); }
    bool vimKeys() const { return m_vim; }
    // Visual mode (modal keys): 1 marks, -1 unmarks the range the cursor
    // moves over; 0 ends it, keeping the marks.
    void setVisual(int mode);
    int visualMode() const { return m_visual; }
    void setModel(QAbstractItemModel* model) override;
    // How much the panel that isn't active fades: 0 (not at all) to 1.
    QString dropText() const { return m_dropText; }  // for tests
    static void setInactiveDim(double amount);
    static double inactiveDim();
    static void setHighlightActiveHeader(bool on);
    static bool highlightActiveHeader();
    void updateHeaderStyle();
    // Zoom of the file lists, in percent (both panels alike).
    static constexpr int kMinZoom = 80, kMaxZoom = 180, kZoomStep = 10;
    static constexpr int kRowInset = 0;      // rows span the list, lines between them
    static void setListZoom(int percent);
    static int listZoom();
    static QFont zoomed(QFont f);  // a list font at the current zoom
    // What a drag of files offers other apps, with these keys held as it starts.
    static Qt::DropActions dragActions(Qt::KeyboardModifiers held);
    // A drop without Shift or Ctrl: copies (what the source proposes), or
    // moves; then maybe only when all of it stays on one drive.
    static void setDropMoves(bool moves, bool sameDriveOnly);
    static bool dropMoves();
    static bool dropMovesSameDriveOnly();
    // What such a drop does while moving is set: never a move into an
    // archive; a server counts as one drive, local ones by the device in mounts.
    static Qt::DropAction plainDropAction(const QStringList& sources, const QString& target, bool intoArchive,
                                          const QList<MountPoint>& mounts);
    void setInArchiveCheck(std::function<bool()> check) { m_inArchive = std::move(check); }
    void zoomChanged();            // re-measures the rows
    void columnsMadeForZoom() { m_zoomOfColumns = listZoom(); }  // after setting or restoring widths
    double fade() const { return m_active ? 0.0 : inactiveDim(); }
    void setArrowFolders(bool on) { m_arrowFolders = on; }  // Left/Right leave and enter folders
    // Header state as the user configured it (ignores columns hidden for width).
    QByteArray userHeaderState();
    QList<int> autoHiddenColumns() const { return m_autoHidden; }
    void fitColumns();  // also sizes the Ext column to the longest extension
    void setCurrentRow(int row, bool center = false);
    // F2 while renaming: the whole name, F2 again just the part before the
    // extension. False when no rename is going on.
    bool toggleRenameSelection();
    static int baseNameLength(const QString& name);  // before ".ext"; -1 without one
    // Thumbnails in a grid instead of the detailed list.
    void setThumbnails(bool on);
    bool thumbnails() const;
    ThumbGrid* thumbGrid() const { return m_grid; }

signals:
    void openRequested();               // Enter, double click
    void parentRequested();             // Backspace
    void intoRequested();               // Right: enter a folder, never launch a file
    void switchPanelRequested();        // Tab
    void escapePressed();
    void quickSearchRequested(const QString& firstText);
    void spaceMarkRequested(int row);   // Space: mark + folder size
    void markGroupRequested(int mode);  // Num+ (1), Num- (-1), Num* (0)
    void historyRequested(int step);    // mouse back/forward buttons
    void focused();
    void cursorMoved();
    void searchNextRequested(int direction);  // vim n / N
    void paletteRequested();                  // vim :
    void bookmarkJumpRequested(const QString& keys);  // vim ' and g<key>
    void bookmarkAssignRequested();                   // vim m
    void commandRequested();                          // vim !
    void dropRequested(const QStringList& locations, const QString& targetDir, Qt::DropAction action);
    void dragPathsRequested(QStringList& out);  // panel fills marked/current paths
    void contextMenuRequested(const QPoint& globalPos, int row);  // row -1: empty area
    void zoomStepRequested(int step);  // Ctrl+wheel: +1 bigger, -1 smaller
    void commandIdRequested(const QString& id);  // modal keys: run this command
    void hintRequested(const QString& text);     // a short note for the status line ("" clears)
    void modeChanged();                          // visual mode began or ended
    void fileDragging(bool on);                  // a drag of files from here starts / ends

protected:
    bool event(QEvent* e) override;
    void updateGeometries() override;
    void keyPressEvent(QKeyEvent* e) override;
    bool modalKey(QKeyEvent* e);
    void runModalAction(const QString& action);
    void keyboardSearch(const QString&) override {}
    void focusInEvent(QFocusEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void drawRow(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void currentChanged(const QModelIndex& current, const QModelIndex& previous) override;
    void applyVisual();
    void resizeEvent(QResizeEvent* e) override;

private:
    QWidget* m_headerCap = nullptr;  // above the scroll bar, beside the column header
    friend class ThumbGrid;
    void moveCursorBy(int delta);
    // Shift with a page or Home/End key: marks (or, from a marked file,
    // unmarks) the files passed over, then moves there.
    void markTo(int target, bool includeTarget);
    QString dropTargetFor(const QPoint& pos, int* row) const;
    Qt::DropAction dropActionFor(const QDropEvent* e, const QString& target) const;
    QList<MountPoint> m_dragMounts;  // read as a drag comes in
    std::function<bool()> m_inArchive;
    void startFileDrag();
    void showHeaderMenu(const QPoint& pos);
    void measureFitted(int first, int last);  // widens Ext and Size for these rows
    void applyFitted();

    bool m_active = false;
    int m_dropRow = -1;
    QString m_dropText;  // while something is dragged over: what dropping would do
    void updateDropText(const QMimeData* data, Qt::DropAction action, const QPoint& pos);
    QPoint m_pressPos;
    bool m_maybeDrag = false;
    bool m_vim = false;
    int m_visual = 0;
    bool m_typingFor = false;
    QString m_visualAnchor;  // where visual mode began, by name
    QString m_visualPath;
    QSet<QString> m_visualBase;  // marks before visual mode began
    QStringList m_pending;  // modal keys typed so far of a longer sequence ("g", ",")
    bool m_arrowFolders = true;
    int m_zoomOfColumns = 100;  // the zoom the column widths were made for
    QList<int> m_autoHidden;  // columns hidden because the panel is narrow
    int m_extWidth = 0;       // the longest extension's width; 0: not measured yet
    int m_sizeWidth = 0;      // the same for the sizes and item counts shown
    QList<QMetaObject::Connection> m_modelConnections;  // to the shown folder's model
    ThumbGrid* m_grid = nullptr;
};

}  // namespace tandem
