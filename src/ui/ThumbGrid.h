#pragma once

#include <QHash>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QWidget>

class QScrollBar;

namespace tandem {

class FileModel;
class FileView;

// The thumbnail view: a grid drawn over the file list, sharing its model,
// cursor and marks. The list keeps the keyboard (Enter, Insert, F5 …);
// the grid draws, scrolls and takes the mouse.
class ThumbGrid : public QWidget {
    Q_OBJECT
public:
    explicit ThumbGrid(FileView* view);

    int columns() const;
    int visibleRows() const;
    void ensureVisible(int row);
    static constexpr int kMinSize = 96, kMaxSize = 256, kSizeStep = 16, kDefaultSize = 150;
    // The size new grids start with; both panels share it.
    static void setDefaultSize(int thumb);
    static int defaultSize();
    void setCellSize(int thumb);  // kMinSize … kMaxSize
    int cellSize() const { return m_thumb; }
    int rowAt(const QPoint& pos) const;
    QRect cellRect(int row) const;  // in widget coordinates

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    QSize cell() const;
    int spacing() const;
    void relayout();
    void watchModel();

    FileView* m_view;
    QScrollBar* m_scroll;
    QPointer<FileModel> m_model;
    int m_thumb = defaultSize();
    QHash<QString, QPixmap> m_scaled;  // path|mtime -> thumbnail at the current size
    QSet<QString> m_onScreen;
    QPoint m_pressPos;
    bool m_maybeDrag = false;
};

}  // namespace tandem
