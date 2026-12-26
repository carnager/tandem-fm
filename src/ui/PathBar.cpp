#include "ui/PathBar.h"

#include "core/Backend.h"
#include "core/Remote.h"
#include "core/Util.h"
#include "ui/IconCache.h"
#include "ui/KeyButton.h"
#include "ui/Theme.h"

#include <QAbstractListModel>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStackedLayout>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>

namespace tandem {

struct PathCompleteMatch {
    QString name;
    int matchStart = -1;
    int matchLen = 0;
    bool isPrefix = false;
};

class PathCompleteModel : public QAbstractListModel {
public:
    explicit PathCompleteModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}

    void set(QList<PathCompleteMatch> rows)
    {
        beginResetModel();
        m_rows = std::move(rows);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : int(m_rows.size());
    }

    QVariant data(const QModelIndex& idx, int role) const override
    {
        if (!idx.isValid() || idx.row() < 0 || idx.row() >= m_rows.size())
            return {};
        if (role == Qt::DisplayRole)
            return m_rows[idx.row()].name;
        return {};
    }

    const QList<PathCompleteMatch>& rows() const { return m_rows; }
    const PathCompleteMatch* at(int row) const
    {
        return (row >= 0 && row < m_rows.size()) ? &m_rows[row] : nullptr;
    }

private:
    QList<PathCompleteMatch> m_rows;
};

namespace {

constexpr int kMaxMatches = 200;
constexpr int kVisibleRows = 8;

struct Segment {
    QString label;
    QString path;
};

QList<Segment> segmentsOf(const QString& path)
{
    QList<Segment> out;
    QString rest;
    if (isRemoteLocation(path)) {  // sftp://bob@host/srv → "⇄ sftp://bob@host" › srv
        const QString root = locationRoot(path);
        out.append({QStringLiteral("⇄ ") + locationAuthority(path), root});
        rest = locationPath(path);
        QString acc = root;
        for (const QString& part : rest.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            acc = joinPath(acc, part);
            out.append({part, acc});
        }
        return out;
    } else if (const auto r = remoteRootOf(path)) {
        out.append({QStringLiteral("⇄ ") + r->label, r->root});  // the GVfs folder name is unreadable
        rest = path.mid(r->root.size());
    } else {
        out.append({QStringLiteral("/"), QStringLiteral("/")});
        rest = path;
    }
    QString acc = out.first().path;
    for (const QString& part : rest.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        acc = joinPath(acc, part);
        out.append({part, acc});
    }
    return out;
}

struct PathInput {
    QString baseText;   // prefix kept in the line edit before the folder name
    QString dirToScan;  // cleaned local directory to list (empty = don't scan)
    QString prefix;     // typed folder-name fragment
};

PathInput splitPathInput(const QString& raw, const QString& currentPath)
{
    if (raw.trimmed().isEmpty())
        return {};
    // Strip leading spaces only; keep trailing spaces so folder names with spaces complete.
    int lead = 0;
    while (lead < raw.size() && raw[lead].isSpace())
        ++lead;
    const QString text = raw.mid(lead);
    if (isRemoteLocation(text) || text.startsWith(QLatin1String("file:")))
        return {};
    if (text == QLatin1String("~"))
        return {QStringLiteral("~/"), QDir::homePath(), {}};

    const int slash = int(text.lastIndexOf(QLatin1Char('/')));
    if (text.startsWith(QLatin1Char('/')) || text.startsWith(QLatin1String("~/"))) {
        const QString base = text.left(slash + 1);
        const QString prefix = text.mid(slash + 1);
        const QString dir = expandUserPath(base == QLatin1String("/") ? base : base.chopped(1));
        return {base, dir, prefix};
    }

    if (currentPath.isEmpty() || isRemoteLocation(currentPath))
        return {};
    if (slash < 0)
        return {QString(), expandUserPath(currentPath), text};
    const QString base = text.left(slash + 1);
    const QString prefix = text.mid(slash + 1);
    const QString dir = expandUserPath(joinPath(currentPath, text.left(slash)));
    return {base, dir, prefix};
}

// Blocking; call from a worker thread only. Uses d_type to skip regular files without stat().
QStringList listSubdirectories(const QString& dir, const std::atomic<bool>* cancel)
{
    QStringList out;
    const QByteArray native = toNative(dir);
    DIR* d = ::opendir(native.constData());
    if (!d)
        return out;
    const int dfd = ::dirfd(d);
    while (dirent* ent = ::readdir(d)) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            break;
        const char* n = ent->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
            continue;
        bool isDir = false;
        if (ent->d_type == DT_DIR) {
            isDir = true;
        } else if (ent->d_type == DT_LNK || ent->d_type == DT_UNKNOWN) {
            struct stat st;
            if (::fstatat(dfd, n, &st, 0) == 0 && S_ISDIR(st.st_mode))
                isDir = true;
        }
        if (isDir)
            out.append(fromNative(QByteArray(n)));
    }
    ::closedir(d);
    std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) {
        const int c = QString::compare(a, b, Qt::CaseInsensitive);
        return c != 0 ? c < 0 : a < b;
    });
    return out;
}

QString longestCommonPrefix(const QList<PathCompleteMatch>& prefixMatches)
{
    if (prefixMatches.isEmpty())
        return {};
    QString lcp = prefixMatches.first().name;
    for (int i = 1; i < prefixMatches.size() && !lcp.isEmpty(); ++i) {
        const QString& s = prefixMatches[i].name;
        int n = 0;
        const int lim = int(qMin(lcp.size(), s.size()));
        while (n < lim && lcp[n].toLower() == s[n].toLower())
            ++n;
        lcp.truncate(n);
    }
    return lcp;
}

class PathCompleteDelegate : public QStyledItemDelegate {
public:
    explicit PathCompleteDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent)
    {
        refreshIcon();
        connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &PathCompleteDelegate::refreshIcon);
    }

    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const override
    {
        return {180, opt.fontMetrics.height() + 12};
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        const auto* model = static_cast<const PathCompleteModel*>(idx.model());
        const PathCompleteMatch* m = model->at(idx.row());
        if (!m)
            return;
        const Theme& t = theme();
        p->save();
        const bool selected = opt.state & QStyle::State_Selected;
        const bool hovered = opt.state & QStyle::State_MouseOver;
        if (selected) {
            p->fillRect(opt.rect, t.accent);
        } else if (hovered) {
            p->fillRect(opt.rect, t.hover());
        }
        if (!selected) {
            p->setPen(t.border);
            p->drawLine(opt.rect.left(), opt.rect.bottom(), opt.rect.right(), opt.rect.bottom());
        }
        QRect r = opt.rect.adjusted(10, 4, -10, -4);
        if (!m_folderIcon.isNull()) {
            const int s = qRound(16 * interfaceScale());
            m_folderIcon.paint(p, QRect(r.left(), r.top() + (r.height() - s) / 2, s, s));
            r.setLeft(r.left() + s + 8);
        }
        const QString shown = opt.fontMetrics.elidedText(m->name, Qt::ElideMiddle, r.width());
        QTextLayout layout(shown, opt.font);
        QTextOption one;
        one.setWrapMode(QTextOption::NoWrap);
        layout.setTextOption(one);
        if (shown == m->name && m->matchStart >= 0 && m->matchLen > 0) {
            QTextCharFormat fmt;
            fmt.setForeground(selected ? t.accentText : t.accent);
            fmt.setFontWeight(QFont::Bold);
            if (selected)
                fmt.setFontUnderline(true);
            layout.setFormats({{m->matchStart, m->matchLen, fmt}});
        }
        layout.beginLayout();
        QTextLine line = layout.createLine();
        line.setLineWidth(r.width());
        layout.endLayout();
        p->setPen(selected ? t.accentText : t.text);
        layout.draw(p, QPointF(r.left(), r.top() + (r.height() - line.height()) / 2));
        p->restore();
    }

private:
    void refreshIcon() { m_folderIcon = IconCache::themed("folder"); }

    QIcon m_folderIcon;
};

// Where in the whole path's text a spot on a segment is.
int textPosition(const QToolButton* crumb, double x)
{
    const QString path = crumb->property("path").toString();
    const QString label = crumb->text();
    if (!path.endsWith(label))  // a server's name stands for its whole address
        return 0;
    const QFontMetricsF fm(crumb->font());
    x -= (crumb->width() - fm.horizontalAdvance(label)) / 2;
    int n = 0;
    while (n < label.size() && (fm.horizontalAdvance(label.left(n)) + fm.horizontalAdvance(label.left(n + 1))) / 2 < x)
        ++n;
    return int(path.size() - label.size()) + n;
}

}  // namespace

PathBar::PathBar(QWidget* parent) : QWidget(parent)
{
    m_stack = new QStackedLayout(this);
    m_stack->setContentsMargins(0, 0, 0, 0);
    m_crumbs = new QWidget(this);
    m_crumbLayout = new QHBoxLayout(m_crumbs);
    m_crumbLayout->setContentsMargins(0, 0, 0, 0);
    m_crumbLayout->setSpacing(0);
    m_edit = new QLineEdit(this);
    m_edit->setFrame(false);
    m_edit->installEventFilter(this);
    m_stack->addWidget(m_crumbs);
    m_stack->addWidget(m_edit);
    // The segments shrink into "…" to fit, so the bar must never demand
    // their full width (that would stop the splitter from resizing panels).
    m_crumbs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_edit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setCursor(Qt::IBeamCursor);
    connect(m_edit, &QLineEdit::textEdited, this, [this] {
        m_popupAllowed = true;
        m_tabPending = false;
        updateCompletion();
    });
    connect(m_edit, &QLineEdit::returnPressed, this, [this] {
        if (m_popup && m_popup->isVisible() && m_list && m_list->currentIndex().isValid()) {
            acceptRow(m_list->currentIndex().row(), true);
            return;
        }
        const QString text = m_edit->text();
        stopEditing();
        emit pathEntered(text);
    });
}

PathBar::~PathBar()
{
    cancelScan();
    if (m_popup)
        delete m_popup;
}

bool PathBar::isEditing() const
{
    return m_stack->currentWidget() == m_edit;
}

void PathBar::setPath(const QString& path)
{
    if (path == m_path)
        return;
    m_path = path;
    if (!isEditing())
        scheduleRebuild();
}

// Rebuilding deletes and creates child widgets; never do that in the middle
// of a resize/layout pass, only from the event loop.
void PathBar::scheduleRebuild()
{
    if (m_rebuildPending)
        return;
    m_rebuildPending = true;
    QMetaObject::invokeMethod(this, [this] {
        m_rebuildPending = false;
        if (!isEditing())
            rebuild();
    }, Qt::QueuedConnection);
}

void PathBar::startEditing()
{
    cancelScan();
    hidePopup();
    m_popupAllowed = false;
    m_tabPending = false;
    m_cachedDir.clear();
    m_cachedDirs.clear();
    m_edit->setText(m_path);
    m_stack->setCurrentWidget(m_edit);
    m_edit->setFocus();
    m_edit->selectAll();
}

void PathBar::stopEditing()
{
    cancelScan();
    hidePopup();
    m_popupAllowed = false;
    m_tabPending = false;
    m_cachedDir.clear();
    m_cachedDirs.clear();
    m_stack->setCurrentWidget(m_crumbs);
    scheduleRebuild();
}

void PathBar::cancelScan()
{
    ++m_scanGen;
    if (m_scanCancel) {
        m_scanCancel->store(true, std::memory_order_relaxed);
        m_scanCancel.reset();
    }
}

void PathBar::ensurePopup()
{
    QWidget* win = window();
    if (m_popup && m_popupWindow == win)
        return;
    if (m_popup) {
        if (m_popupWindow)
            m_popupWindow->removeEventFilter(this);
        delete m_popup;
    }
    m_popupWindow = win;
    m_popup = new QFrame(win);
    m_popup->setFocusPolicy(Qt::NoFocus);
    makeFloating(m_popup, QStringLiteral("pathComplete"), QStringLiteral(
        "QListView { background: @base; border: none; outline: none; }"
        "#pathHint { background: @window; border-top: 1px solid @border; }"),
                 true, true);
    auto* layout = new QVBoxLayout(m_popup);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_completeModel = new PathCompleteModel(m_popup);
    m_list = new QListView(m_popup);
    m_list->setModel(m_completeModel);
    m_list->setItemDelegate(new PathCompleteDelegate(m_list));
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->viewport()->setFocusPolicy(Qt::NoFocus);
    m_list->verticalScrollBar()->setFocusPolicy(Qt::NoFocus);
    m_list->setMouseTracking(true);
    m_list->viewport()->setAttribute(Qt::WA_Hover);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(m_list, &QListView::clicked, this, [this](const QModelIndex& idx) {
        if (idx.isValid())
            acceptRow(idx.row(), true);
    });
    layout->addWidget(m_list, 1);
    m_popupHint = new KeyHintBar(m_popup);
    m_popupHint->setObjectName(QStringLiteral("pathHint"));
    m_popupHint->setText(tr("Tab: complete   ·   ↑↓: pick   ·   Enter: open"));
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, m_popup, [this] {
        if (m_popup && m_popup->isVisible())
            placePopup();
    });
    layout->addWidget(m_popupHint);
    m_popup->hide();
    if (win)
        win->installEventFilter(this);
}

void PathBar::placePopup()
{
    if (!m_popup || !m_list || !m_popupWindow)
        return;
    const int count = m_completeModel ? m_completeModel->rowCount() : 0;
    if (count == 0) {
        m_popup->hide();
        return;
    }
    const int rowH = m_list->sizeHintForRow(0);
    const int visible = qMin(count, kVisibleRows);
    const int minW = qRound(280 * interfaceScale());
    const int maxW = qMax(120, m_popupWindow->width() - 16);
    const int w = qMin(qMax(width(), minW), maxW);
    const int listH = visible * (rowH > 0 ? rowH : fontMetrics().height() + 12);
    const int hintH = m_popupHint ? m_popupHint->heightForWidth(w - 4) : 0;
    const int totalH = listH + hintH + 4;  // 2px frame top and bottom

    const QPoint below = mapTo(m_popupWindow, QPoint(0, height() + 2));
    const int x = qBound(8, below.x(), qMax(8, m_popupWindow->width() - w - 8));
    const int availH = qMax(rowH + hintH + 20, m_popupWindow->height() - below.y() - 8);
    const int h = qMin(totalH, availH);
    m_popup->setGeometry(x, below.y(), w, h);
    m_popup->show();
    m_popup->raise();
}

void PathBar::hidePopup()
{
    if (m_popup)
        m_popup->hide();
    if (m_list) {
        m_list->clearSelection();
        m_list->setCurrentIndex({});
    }
}

void PathBar::updateCompletion()
{
    const PathInput in = splitPathInput(m_edit->text(), m_path);
    m_baseText = in.baseText;
    m_prefix = in.prefix;
    if (in.dirToScan.isEmpty()) {
        cancelScan();
        hidePopup();
        m_tabPending = false;
        return;
    }
    if (in.dirToScan == m_cachedDir) {
        applyCompletionFilter();
        if (m_tabPending) {
            m_tabPending = false;
            completeWithTab();
        }
        return;
    }
    cancelScan();
    hidePopup();
    const quint64 gen = m_scanGen;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_scanCancel = cancel;
    const QString dir = in.dirToScan;
    QPointer<PathBar> self(this);
    ioPool()->start([self, dir, gen, cancel] {
        QStringList dirs = listSubdirectories(dir, cancel.get());
        if (cancel->load(std::memory_order_relaxed))
            return;
        postToUi([self, dir, gen, dirs = std::move(dirs)]() mutable {
            if (!self || gen != self->m_scanGen || !self->isEditing() || !self->m_popupAllowed)
                return;
            self->m_cachedDir = dir;
            self->m_cachedDirs = std::move(dirs);
            self->applyCompletionFilter();
            if (self->m_tabPending) {
                self->m_tabPending = false;
                self->completeWithTab();
            }
        });
    });
}

void PathBar::applyCompletionFilter()
{
    const bool showHidden = m_prefix.startsWith(QLatin1Char('.'));
    QList<PathCompleteMatch> prefixMatches;
    QList<PathCompleteMatch> subMatches;
    for (const QString& name : m_cachedDirs) {
        if (!showHidden && name.startsWith(QLatin1Char('.')))
            continue;
        if (m_prefix.isEmpty()) {
            prefixMatches.append({name, -1, 0, true});
        } else if (name.startsWith(m_prefix, Qt::CaseInsensitive)) {
            prefixMatches.append({name, 0, int(m_prefix.size()), true});
        } else if (const int pos = int(name.indexOf(m_prefix, 0, Qt::CaseInsensitive)); pos >= 0) {
            subMatches.append({name, pos, int(m_prefix.size()), false});
        }
        if (prefixMatches.size() >= kMaxMatches)
            break;
    }
    QList<PathCompleteMatch> all = std::move(prefixMatches);
    for (const PathCompleteMatch& m : subMatches) {
        if (all.size() >= kMaxMatches)
            break;
        all.append(m);
    }
    if (all.isEmpty()) {
        hidePopup();
        if (m_completeModel)
            m_completeModel->set({});
        return;
    }
    ensurePopup();
    m_completeModel->set(std::move(all));
    m_list->clearSelection();
    m_list->setCurrentIndex({});
    placePopup();
}

void PathBar::completeWithTab()
{
    if (!m_completeModel || m_completeModel->rowCount() == 0)
        return;
    if (m_list && m_list->currentIndex().isValid()) {
        acceptRow(m_list->currentIndex().row(), false);
        return;
    }
    const QList<PathCompleteMatch>& rows = m_completeModel->rows();
    if (rows.size() == 1) {
        acceptRow(0, false);
        return;
    }
    QList<PathCompleteMatch> prefixRows;
    for (const PathCompleteMatch& m : rows)
        if (m.isPrefix)
            prefixRows.append(m);
    if (prefixRows.size() >= 2) {
        const QString lcp = longestCommonPrefix(prefixRows);
        if (lcp.size() > m_prefix.size()) {
            m_edit->setText(m_baseText + lcp);
            m_edit->setCursorPosition(int(m_edit->text().size()));
            updateCompletion();
            return;
        }
    }
    acceptRow(0, false);
}

void PathBar::acceptRow(int row, bool navigate)
{
    if (!m_completeModel)
        return;
    const PathCompleteMatch* m = m_completeModel->at(row);
    if (!m)
        return;
    const QString path = m_baseText + m->name;
    if (navigate) {
        stopEditing();
        emit pathEntered(path);
        return;
    }
    m_edit->setText(path + QLatin1Char('/'));
    m_edit->setCursorPosition(int(m_edit->text().size()));
    m_popupAllowed = true;
    m_tabPending = false;
    updateCompletion();
}

void PathBar::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    // Only when what fits changes: rebuilt crumbs flicker, and the width
    // shifts often (the preview column follows the cursor).
    const int w = e->size().width();
    const bool stillFits = m_fitWidth >= 0 && qMax(60, w - 4) >= m_fitWidth;
    if (!isEditing() && w != e->oldSize().width() && !stillFits)
        scheduleRebuild();
    if (isEditing() && m_popup && m_popup->isVisible())
        placePopup();
}

void PathBar::mousePressEvent(QMouseEvent* e)
{
    // Clicks between/after the segments start typing.
    if (e->button() != Qt::LeftButton)
        return;
    startEditing();
    watchDrag(e, -1);
}

// The text field replaces the segments while the button is down, and Qt sends
// a hidden widget no more mouse events. So the window is watched instead.
void PathBar::watchDrag(QMouseEvent* press, int anchor)
{
    m_dragStart = press->globalPosition().toPoint();
    m_dragAnchor = anchor;
    m_dragging = false;
    m_dragWindow = window()->windowHandle();
    if (m_dragWindow)
        m_dragWindow->installEventFilter(this);
}

void PathBar::dragSelect(QMouseEvent* e)
{
    const bool held = e->buttons() & Qt::LeftButton;
    if (held && !m_dragging
        && (e->globalPosition().toPoint() - m_dragStart).manhattanLength() >= QApplication::startDragDistance()) {
        if (!isEditing())
            startEditing();
        m_edit->repaint();  // a long path scrolls to its end only when painted
        if (m_dragAnchor < 0)
            m_dragAnchor = m_edit->cursorPositionAt(m_edit->mapFromGlobal(m_dragStart));
        m_dragging = true;
    }
    if (m_dragging) {
        const int here = m_edit->cursorPositionAt(m_edit->mapFromGlobal(e->globalPosition().toPoint()));
        m_edit->setSelection(m_dragAnchor, here - m_dragAnchor);
        // For pasting with the middle button, as in any text field.
        QClipboard* clipboard = QGuiApplication::clipboard();
        if (!held && m_edit->hasSelectedText() && clipboard->supportsSelection())
            clipboard->setText(m_edit->selectedText(), QClipboard::Selection);
    }
    if (!held) {
        m_dragWindow->removeEventFilter(this);
        m_dragWindow = nullptr;
        m_dragging = false;
    }
}

bool PathBar::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == m_dragWindow) {
        if (e->type() == QEvent::MouseMove || e->type() == QEvent::MouseButtonRelease)
            dragSelect(static_cast<QMouseEvent*>(e));
        return false;
    }
    if (obj == m_popupWindow) {
        if (e->type() == QEvent::Resize && m_popup && m_popup->isVisible())
            placePopup();
        return false;
    }
    if (obj == m_edit) {
        if (e->type() == QEvent::FocusIn)
            emit focused();
        if (e->type() == QEvent::FocusOut && isEditing())
            stopEditing();
        if (e->type() == QEvent::ShortcutOverride && isEditing()) {
            auto* ke = static_cast<QKeyEvent*>(e);
            const Qt::KeyboardModifiers mods = ke->modifiers();
            if (mods == Qt::NoModifier &&
                (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Down ||
                 (ke->key() == Qt::Key_Up && m_popup && m_popup->isVisible()))) {
                e->accept();
                return true;
            }
        }
        if (e->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(e);
            if (ke->key() == Qt::Key_Escape) {
                stopEditing();
                return false;  // let the panel move focus back to the list
            }
            if (ke->key() == Qt::Key_Tab && ke->modifiers() == Qt::NoModifier) {
                m_popupAllowed = true;
                if (m_edit->text().trimmed() == QLatin1String("~")) {
                    m_edit->setText(QStringLiteral("~/"));
                    m_edit->setCursorPosition(2);
                    updateCompletion();
                    return true;
                }
                const PathInput in = splitPathInput(m_edit->text(), m_path);
                if (in.dirToScan.isEmpty())
                    return true;
                m_baseText = in.baseText;
                m_prefix = in.prefix;
                if (in.dirToScan == m_cachedDir) {
                    if (!m_popup || !m_popup->isVisible())
                        applyCompletionFilter();
                    completeWithTab();
                } else {
                    m_tabPending = true;
                    updateCompletion();
                }
                return true;
            }
            if ((ke->key() == Qt::Key_Down || ke->key() == Qt::Key_Up) && ke->modifiers() == Qt::NoModifier) {
                if (m_popup && m_popup->isVisible() && m_completeModel && m_completeModel->rowCount() > 0) {
                    const int count = m_completeModel->rowCount();
                    const int cur = m_list->currentIndex().isValid() ? m_list->currentIndex().row() : -1;
                    const int next = ke->key() == Qt::Key_Down
                                         ? (cur < 0 ? 0 : (cur + 1) % count)
                                         : (cur <= 0 ? count - 1 : cur - 1);
                    const QModelIndex idx = m_completeModel->index(next, 0);
                    m_list->setCurrentIndex(idx);
                    m_list->scrollTo(idx);
                    return true;
                }
                if (ke->key() == Qt::Key_Down) {
                    m_popupAllowed = true;
                    m_tabPending = false;
                    updateCompletion();
                    return true;
                }
            }
        }
        return false;
    }
    if (e->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) {
        auto* press = static_cast<QMouseEvent*>(e);
        watchDrag(press, textPosition(static_cast<QToolButton*>(obj), press->position().x()));
        return false;
    }
    if (e->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(e)->button() == Qt::MiddleButton) {
        const QString target = obj->property("path").toString();
        if (!target.isEmpty())
            emit segmentMiddleClicked(target);
        return true;
    }
    return false;
}

void PathBar::rebuild()
{
    while (QLayoutItem* item = m_crumbLayout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();  // never delete widgets synchronously during a rebuild
        }
        delete item;
    }
    m_fitWidth = -1;
    if (m_path.isEmpty())
        return;
    const QList<Segment> segs = segmentsOf(m_path);

    auto makeButton = [this](const Segment& s, bool last) {
        auto* b = new QToolButton(m_crumbs);
        b->setObjectName(QStringLiteral("crumb"));
        b->setText(s.label);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(s.path + QLatin1Char('\n') + tr("Middle-click: open in a new tab   ·   click beside: type a path"));
        b->setProperty("path", s.path);
        if (last) {
            QFont f = b->font();
            f.setWeight(QFont::DemiBold);
            b->setFont(f);
        }
        b->installEventFilter(this);
        connect(b, &QToolButton::clicked, this, [this, p = s.path] { emit segmentClicked(p); });
        b->ensurePolished();  // measured as it will look, style sheet and all
        return b;
    };
    auto makeSeparator = [this] {
        auto* l = new QLabel(QStringLiteral("/"), m_crumbs);
        l->setObjectName(QStringLiteral("crumbSep"));
        l->setContentsMargins(2, 0, 2, 0);
        l->ensurePolished();
        return l;
    };

    // Fit from the end; what doesn't fit goes into a "…" menu at the front.
    const int available = qMax(60, width() - 4);
    const int overflowReserve = fontMetrics().horizontalAdvance(QStringLiteral("…")) + 24;
    QList<QWidget*> kept;
    int used = 0;
    int first = int(segs.size());
    for (int i = int(segs.size()) - 1; i >= 0; --i) {
        QToolButton* b = makeButton(segs[i], i == segs.size() - 1);
        const int w = b->sizeHint().width() + (i > 0 ? 14 : 0);
        const int reserve = i > 0 ? overflowReserve : 0;
        if (used + w + reserve > available && i < segs.size() - 1) {
            b->deleteLater();
            break;
        }
        used += w;
        kept.prepend(b);
        first = i;
    }
    // Shown before going into the layout: otherwise Qt queues a deferred show
    // for each new child, which misbehaves when the bar is rebuilt quickly.
    auto add = [this](QWidget* w) {
        w->show();
        m_crumbLayout->addWidget(w);
    };
    m_fitWidth = first == 0 ? used : -1;
    if (first > 0) {
        auto* more = new QToolButton(m_crumbs);
        more->setObjectName(QStringLiteral("crumb"));
        more->setText(QStringLiteral("…"));
        more->setAutoRaise(true);
        more->setFocusPolicy(Qt::NoFocus);
        more->setPopupMode(QToolButton::InstantPopup);
        auto* menu = new QMenu(more);
        for (int i = first - 1; i >= 0; --i)
            menu->addAction(segs[i].path, this, [this, p = segs[i].path] { emit segmentClicked(p); });
        more->setMenu(menu);
        add(more);
        add(makeSeparator());
    }
    for (int i = 0; i < kept.size(); ++i) {
        // The root is a slash already: "/ home", not "/ / home".
        if (i > 0 && static_cast<QToolButton*>(kept[i - 1])->text() != QLatin1String("/"))
            add(makeSeparator());
        add(kept[i]);
    }
    m_crumbLayout->addStretch(1);
}

}  // namespace tandem
