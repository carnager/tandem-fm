#pragma once

#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <atomic>
#include <memory>

class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListView;
class QStackedLayout;
class QWindow;

namespace tandem {

class KeyHintBar;
class PathCompleteModel;

// The panel's location: clickable path segments ("~ › Code › tandem-fm"),
// which turn into a text field on click in empty space or Ctrl+L. Leading
// segments collapse into a "…" menu when the path doesn't fit. Dragging over
// it selects that part of the path.
class PathBar : public QWidget {
    Q_OBJECT
public:
    explicit PathBar(QWidget* parent = nullptr);
    ~PathBar() override;

    void setPath(const QString& path);
    QString path() const { return m_path; }
    void startEditing();
    bool isEditing() const;

signals:
    void pathEntered(const QString& text);
    void segmentClicked(const QString& path);
    void segmentMiddleClicked(const QString& path);
    void focused();

protected:
    void resizeEvent(QResizeEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    void scheduleRebuild();
    void rebuild();
    void stopEditing();
    void watchDrag(QMouseEvent* press, int anchor);
    void dragSelect(QMouseEvent* e);
    void cancelScan();
    void updateCompletion();
    void applyCompletionFilter();
    void ensurePopup();
    void placePopup();
    void hidePopup();
    void completeWithTab();
    void acceptRow(int row, bool navigate);

    bool m_rebuildPending = false;
    int m_fitWidth = -1;  // the room all crumbs need, while none is folded into "…"

    // Selecting with the mouse: where the button went down, and that place in
    // the path's text (-1: beside the segments, known once the text shows).
    QPointer<QWindow> m_dragWindow;
    QPoint m_dragStart;
    int m_dragAnchor = -1;
    bool m_dragging = false;

    QString m_path;
    QStackedLayout* m_stack;
    QWidget* m_crumbs;
    QHBoxLayout* m_crumbLayout;
    QLineEdit* m_edit;

    QPointer<QFrame> m_popup;
    QPointer<QWidget> m_popupWindow;
    QListView* m_list = nullptr;
    KeyHintBar* m_popupHint = nullptr;
    PathCompleteModel* m_completeModel = nullptr;
    QString m_baseText;
    QString m_prefix;
    QString m_cachedDir;
    QStringList m_cachedDirs;
    quint64 m_scanGen = 0;
    std::shared_ptr<std::atomic<bool>> m_scanCancel;
    bool m_popupAllowed = false;
    bool m_tabPending = false;
};

}  // namespace tandem
