#include "ui/PickWindow.h"

#include "core/Backend.h"
#include "core/DirLister.h"
#include "core/FolderHistory.h"
#include "core/Fuzzy.h"
#include "core/Shelves.h"
#include "core/Util.h"
#include "ui/DragData.h"
#include "ui/IconCache.h"
#include "ui/Keymap.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QDrag>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <memory>

namespace tandem {

namespace {

constexpr int kMaxRows = 400;
constexpr int kPlaces = 12;  // visited folders before anything is typed

QString shortPath(const QString& path)
{
    const QString home = QDir::homePath();
    if (path == home)
        return QStringLiteral("~");
    return path.startsWith(home + QLatin1Char('/')) ? QLatin1Char('~') + path.mid(home.size()) : path;
}

QString nameOf(const QString& path)
{
    const QString name = baseName(path);
    return name.isEmpty() ? path : name;
}

// What other programs read from us, noticed. Compositors that don't report
// whether a drop was accepted (niri) leave no other sign of it.
class WatchedMimeData : public QMimeData {
public:
    explicit WatchedMimeData(QMimeData* from, std::shared_ptr<bool> read) : m_read(std::move(read))
    {
        const QStringList formats = from->formats();
        for (const QString& f : formats)
            setData(f, from->data(f));
        setUrls(from->urls());
    }

protected:
    QVariant retrieveData(const QString& format, QMetaType type) const override
    {
        *m_read = true;
        return QMimeData::retrieveData(format, type);
    }

private:
    std::shared_ptr<bool> m_read;
};

}  // namespace

// A marked row has a band in the theme's mark colour under the usual painting.
class PickDelegate : public PopupDelegate {
public:
    PickDelegate(QObject* parent, const QStringList* marked) : PopupDelegate(parent), m_marked(marked) {}
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        const auto* model = static_cast<const PopupModel*>(idx.model());
        const PopupItem* it = model->item(idx.row());
        if (it && m_marked->contains(it->key)) {
            QRectF r = opt.rect;
            if (!model->header(idx.row()).isEmpty())
                r.setTop(r.bottom() + 1 - (opt.fontMetrics.height() + 14));
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(Qt::NoPen);
            p->setBrush(theme().markBg);
            p->drawRoundedRect(r.adjusted(4, 1, -4, -1), 6, 6);
            p->setBrush(theme().mark);
            p->drawRoundedRect(QRectF(r.left() + 5, r.top() + 6, 3, r.height() - 12), 1.5, 1.5);
            p->restore();
        }
        PopupDelegate::paint(p, opt, idx);
    }

private:
    const QStringList* m_marked;
};

class PickList : public QListView {
public:
    using QListView::QListView;
    std::function<void()> dragged;
    std::function<void(int)> marked;

protected:
    void mousePressEvent(QMouseEvent* e) override
    {
        const QModelIndex i = indexAt(e->position().toPoint());
        m_press = e->button() == Qt::LeftButton && i.isValid() ? std::optional(e->position().toPoint()) : std::nullopt;
        if (!m_press)
            return;
        setCurrentIndex(i);
        if (e->modifiers() & Qt::ControlModifier) {
            m_press.reset();
            marked(i.row());
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_press && (e->buttons() & Qt::LeftButton)) {
            if ((e->position().toPoint() - *m_press).manhattanLength() >= QApplication::startDragDistance()) {
                m_press.reset();
                dragged();
            }
            return;  // the row pressed stays the current one
        }
        QListView::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent*) override { m_press.reset(); }

private:
    std::optional<QPoint> m_press;
};

PickWindow::PickWindow()
{
    setObjectName(QStringLiteral("pickWindow"));
    setWindowTitle(tr("Pick files"));
    const double scale = interfaceScale();
    setFixedSize(qRound(600 * scale), qRound(460 * scale));
    setAttribute(Qt::WA_StyledBackground);
    setThemeStyle(this, QStringLiteral(
        "#pickWindow { background: @header; }"
        "QLineEdit { background: @base; color: @text; border: 1px solid @border; border-radius: 8px;"
        "  padding: 7px 10px; }"
        "QLineEdit:focus { border-color: @accent; }"
        "QListView { background: transparent; border: none; outline: none; }"
        "QLabel { color: @dimText; }"
        "QLabel#pickPath { color: @accent; font-weight: 600; }"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 8);
    layout->setSpacing(8);
    m_edit = new QLineEdit(this);
    m_edit->installEventFilter(this);
    layout->addWidget(m_edit);
    m_path = new QLabel(this);
    m_path->setObjectName(QStringLiteral("pickPath"));
    m_path->setTextFormat(Qt::PlainText);
    layout->addWidget(m_path);
    m_message = new QLabel(this);
    m_message->setTextFormat(Qt::PlainText);
    m_message->setWordWrap(true);
    layout->addWidget(m_message);
    m_model = new PopupModel(this);
    m_list = new PickList(this);
    m_list->setModel(m_model);
    m_list->setItemDelegate(new PickDelegate(m_list, &m_marked));
    m_list->setMouseTracking(true);
    m_list->viewport()->setAttribute(Qt::WA_Hover);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->dragged = [this] { drag(); };
    m_list->marked = [this](int row) { toggleMark(row); };
    layout->addWidget(m_list, 1);
    m_footer = new QLabel(this);
    m_footer->setWordWrap(true);
    layout->addWidget(m_footer);
    m_bookmarks = new FuzzyPopup(this);
    const QStringList keys = Keymap::instance().commandKeys(QStringLiteral("bookmarks-key-chains")).value_or(QStringList{QStringLiteral("Ctrl+D")});
    for (const QString& k : keys)
        m_bookmarkKeys << QKeySequence(k, QKeySequence::PortableText);
    runDrag = [this](QMimeData* mime, const QPixmap& pixmap) { return dragOut(mime, pixmap); };

    connect(m_edit, &QLineEdit::textChanged, this, [this] { textChanged(); });
    connect(m_list, &QListView::doubleClicked, this, [this](const QModelIndex& i) { enterRow(i.row()); });
    connect(&FolderHistory::instance(), &FolderHistory::bookmarksChanged, this, [this] {
        if (m_folder.isEmpty() && m_typed.isEmpty())
            fillPlaces();
    });
    showMarks();
    showPlaces();
    m_edit->setFocus();
}

QListView* PickWindow::list() const
{
    return m_list;
}

void PickWindow::showPlaces()
{
    m_folder.clear();
    m_typed.clear();
    m_path->hide();
    m_edit->clear();
    m_edit->setPlaceholderText(tr("Search shelves and folders, or type a path"));
    fillPlaces();
}

void PickWindow::setFirstShelf(int shelf)
{
    m_firstShelf = shelf;
    if (m_folder.isEmpty() && m_typed.isEmpty())
        fillPlaces();
}

void PickWindow::fillPlaces()
{
    const quint64 gen = ++m_gen;
    QList<PopupItem> items;
    m_files.clear();
    QStringList shelved;
    QList<int> shelves = Shelves::instance().used();
    if (shelves.removeOne(m_firstShelf))
        shelves.prepend(m_firstShelf);
    for (int shelf : shelves)
        for (const QString& path : Shelves::instance().items(shelf)) {
            if (isRemoteLocation(path))
                continue;
            PopupItem it;
            it.title = nameOf(path);
            it.subtitle = shortPath(parentPath(path));
            it.key = path;
            it.section = tr("Shelf %1").arg(shelf);
            it.bonus = 20;
            FileEntry e;
            e.name = it.title;
            it.icon = IconCache::forEntry(e);
            items << it;
            m_files.insert(path);  // until we know better
            shelved << path;
        }
    const QIcon folder = IconCache::themed("folder");
    const QString chosen = tr("Bookmarks"), visited = tr("Visited folders");
    for (const FolderHistory::Item& f : FolderHistory::instance().items()) {
        if (isRemoteLocation(f.path))
            continue;
        PopupItem it;
        it.title = nameOf(f.path);
        it.subtitle = it.title == f.path ? QString() : shortPath(parentPath(f.path));
        it.key = f.path;
        it.icon = folder;
        it.section = f.pinned ? chosen : visited;
        it.bonus = f.pinned ? 10 : int(std::min(f.frecency, 10.0));
        items << it;
    }
    setItems(std::move(items), m_keep);
    m_keep.clear();
    if (shelved.isEmpty())
        return;
    // Which of the shelved ones are folders, and which are gone.
    QPointer<PickWindow> self(this);
    ioPool()->start([self, gen, shelved] {
        QHash<QString, std::optional<FileEntry>> found;
        for (const QString& path : shelved)
            for (const EntryUpdate& u : statNames(parentPath(path), {baseName(path)}, true))
                found.insert(path, u.second);
        postToUi([self, gen, found] {
            if (!self || gen != self->m_gen)
                return;
            QList<PopupItem> items;
            for (PopupItem it : std::as_const(self->m_items)) {
                if (const auto f = found.constFind(it.key); f != found.cend()) {
                    if (!*f)
                        continue;
                    it.icon = IconCache::forEntry(**f);
                    if ((*f)->isDir)
                        self->m_files.remove(it.key);
                }
                items << it;
            }
            const int row = self->m_list->currentIndex().row();
            const PopupItem* cur = self->m_model->item(row);
            self->setItems(items, cur ? cur->key : QString());
        });
    });
}

void PickWindow::openFolder(const QString& path)
{
    m_folder = path;
    m_typed.clear();
    m_path->setText(m_path->fontMetrics().elidedText(shortPath(path), Qt::ElideMiddle, width() - 24));
    m_path->show();
    m_edit->clear();
    m_edit->setPlaceholderText(tr("Search in %1").arg(nameOf(path)));
    load(path, QSettings().value(QStringLiteral("view/showHidden"), false).toBool());
}

bool PickWindow::typingPath() const
{
    const QString text = m_edit->text();
    return text.startsWith(QLatin1Char('/')) || text == QLatin1String("~") || text.startsWith(QLatin1String("~/"));
}

QString PickWindow::typedName() const
{
    const QString text = m_edit->text();
    return text == QLatin1String("~") ? QString() : text.mid(text.lastIndexOf(QLatin1Char('/')) + 1);
}

void PickWindow::textChanged()
{
    if (typingPath()) {
        const QString text = m_edit->text();
        const QString dir = expandUserPath(text.chopped(typedName().size()));
        // A dot asks for hidden ones, as in a shell.
        const bool hidden = typedName().startsWith(QLatin1Char('.'))
                            || QSettings().value(QStringLiteral("view/showHidden"), false).toBool();
        if (dir != m_typed || hidden != m_typedHidden) {
            m_typed = dir;
            m_typedHidden = hidden;
            m_keep.clear();
            load(dir, hidden);
            return;
        }
    } else if (!m_typed.isEmpty()) {  // the path is gone: back to where we were
        m_typed.clear();
        if (m_folder.isEmpty())
            fillPlaces();
        else
            load(m_folder, QSettings().value(QStringLiteral("view/showHidden"), false).toBool());
        return;
    }
    refilter();
}

void PickWindow::load(const QString& path, bool hidden)
{
    const quint64 gen = ++m_gen;
    m_files.clear();
    setItems({});
    m_message->hide();  // not "empty" before we know
    ListOptions opt;
    opt.showHidden = hidden;
    opt.sort = {SortColumn::Time, true, false};  // the newest, whatever they are
    QPointer<PickWindow> self(this);
    ioPool()->start([self, gen, path, opt] {
        auto result = std::make_shared<ListResult>(listDirectory(path, opt));
        postToUi([self, gen, result] {
            if (!self || gen != self->m_gen)
                return;
            QList<PopupItem> items;
            for (const FileEntry& e : result->entries) {
                PopupItem it;
                it.title = e.name;
                it.key = joinPath(result->path, e.name);
                it.icon = IconCache::forEntry(e);
                if (!e.isDir) {
                    it.subtitle = formatSize(e.size);
                    self->m_files.insert(it.key);
                }
                items << it;
            }
            self->setItems(items, self->m_keep);
            self->m_keep.clear();
            if (result->error) {
                self->m_message->setText(errnoString(result->error));
                self->m_message->show();
            }
        });
    });
}

void PickWindow::setItems(QList<PopupItem> items, const QString& selectPath)
{
    m_items = std::move(items);
    refilter();
    for (int r = 0; !selectPath.isEmpty() && r < m_model->rowCount(); ++r)
        if (m_model->item(r)->key == selectPath) {
            m_list->setCurrentIndex(m_model->index(r));
            break;
        }
}

void PickWindow::refilter()
{
    const bool path = typingPath();
    const QString q = path ? typedName() : m_edit->text().trimmed();
    QList<PopupModel::Row> rows;
    QList<int> scores;
    QString last;
    int visited = 0;
    for (int i = 0; i < m_items.size(); ++i) {
        const PopupItem& it = m_items[i];
        PopupModel::Row row{i, {}, {}};
        if (!q.isEmpty()) {
            int s = fuzzyScore(q, it.title, &row.positions);
            if (s < 0)
                continue;
            // A path is usually typed from the start of each name.
            if (path && it.title.startsWith(q, Qt::CaseInsensitive))
                s += it.title.size() == q.size() ? 2000 : 1000;
            const auto at = std::upper_bound(scores.begin(), scores.end(), s + it.bonus, std::greater<int>());
            rows.insert(at - scores.begin(), row);
            scores.insert(at, s + it.bonus);
            continue;
        }
        if (it.section != last)
            row.header = it.section;
        last = it.section;
        if (m_folder.isEmpty() && it.section == tr("Visited folders") && ++visited > kPlaces)
            continue;
        rows << row;
    }
    if (rows.size() > kMaxRows)
        rows.resize(kMaxRows);
    m_message->setText(q.isEmpty() ? tr("Nothing here") : tr("Nothing found"));
    m_message->setVisible(rows.isEmpty());
    m_model->set(&m_items, rows);
    // "~/Music/": no row yet, Enter opens Music itself.
    if (m_model->rowCount() > 0 && !(path && q.isEmpty()))
        m_list->setCurrentIndex(m_model->index(0));
}

QStringList PickWindow::dragPaths() const
{
    if (!m_marked.isEmpty())
        return m_marked;
    const PopupItem* it = m_model->item(m_list->currentIndex().row());
    return it ? QStringList{it->key} : QStringList();
}

void PickWindow::toggleMark(int row)
{
    const PopupItem* it = m_model->item(row);
    if (!it)
        return;
    if (!m_marked.removeOne(it->key))
        m_marked << it->key;
    showMarks();
}

void PickWindow::showMarks()
{
    m_list->viewport()->update();
    QString keys = tr("Drag out   ·   → open folder   ·   Space mark   ·   %1 copy")
                       .arg(QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText));
    if (!m_bookmarkKeys.isEmpty())
        keys += QStringLiteral("   ·   ") + tr("%1 bookmarks").arg(m_bookmarkKeys.first().toString(QKeySequence::NativeText));
    m_footer->setText(m_marked.isEmpty() ? keys : tr("%n marked", nullptr, int(m_marked.size())) + QStringLiteral("   ·   ") + keys);
}

void PickWindow::enterRow(int row)
{
    const PopupItem* it = m_model->item(row);
    if (it && !m_files.contains(it->key))
        openFolder(QString(it->key));
}

void PickWindow::goUp()
{
    if (m_folder.isEmpty())
        return;
    const QString from = m_folder;
    const QString parent = parentPath(from);
    m_keep = from;
    if (from == QLatin1String("/"))
        showPlaces();
    else
        openFolder(parent);
}

// The list Tandem opens with the same key: a bookmark's keys jump at once.
void PickWindow::openBookmarks()
{
    QList<PopupItem> items;
    for (const FolderHistory::Bookmark& b : FolderHistory::instance().pinnedBookmarks()) {
        if (isRemoteLocation(b.path))
            continue;
        PopupItem it;
        it.icon = IconCache::themed("folder");
        it.title = nameOf(b.path);
        it.subtitle = it.title == b.path ? QString() : b.path;
        it.matchSubtitle = !it.subtitle.isEmpty();
        it.hint = b.key;
        it.chord = b.key;
        it.key = b.path;
        it.run = [this, path = b.path] { openFolder(path); };
        items << it;
    }
    m_bookmarks->open(tr("Type a bookmark's key"), items, tr("Enter: go   ·   Tab: search"));
}

void PickWindow::copy()
{
    const QStringList paths = dragPaths();
    if (paths.isEmpty())
        return;
    QApplication::clipboard()->setMimeData(clipboardMimeData(paths, false));
    m_done = true;
    hide();
    emit copied();
}

void PickWindow::drag()
{
    // A drag from a row that isn't marked means that row, not the marked ones.
    const PopupItem* it = m_model->item(m_list->currentIndex().row());
    if (!it)
        return;
    const QStringList paths = m_marked.contains(it->key) ? m_marked : QStringList{it->key};
    QPixmap pixmap = it->icon.pixmap(32);
    if (paths.size() > 1) {
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        const QString count = QString::number(paths.size());
        const qreal w = std::max(16, p.fontMetrics().horizontalAdvance(count) + 8);
        const QRectF badge(32 - w, 16, w, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(theme().accent);
        p.drawRoundedRect(badge, 8, 8);
        p.setPen(theme().accentText);
        p.drawText(badge, Qt::AlignCenter, count);
    }
    if (runDrag(locationsMimeData(paths), pixmap)) {
        m_done = true;
        hide();
        emit dropped();
        return;
    }
    show();
    raise();
    activateWindow();
    m_edit->setFocus();
}

bool PickWindow::dragOut(QMimeData* mime, const QPixmap& pixmap)
{
    const auto read = std::make_shared<bool>(false);
    auto* data = new WatchedMimeData(mime, read);
    delete mime;
    auto* drag = new QDrag(this);
    drag->setMimeData(data);
    drag->setPixmap(pixmap);
    // Only once the drag runs: before, the compositor wouldn't let it start.
    // What Qt reads to set it up isn't a drop either.
    QTimer::singleShot(0, this, [this, read] {
        hide();
        *read = false;
    });
    // Copies and links only: a file you hand to an app should not leave its folder.
    const Qt::DropAction action = drag->exec(Qt::CopyAction | Qt::LinkAction, Qt::CopyAction);
    return action != Qt::IgnoreAction || (QGuiApplication::platformName() == QLatin1String("wayland") && *read);
}

void PickWindow::closeEvent(QCloseEvent* e)
{
    QWidget::closeEvent(e);
    if (e->isAccepted() && !m_done)
        emit closed();
}

bool PickWindow::eventFilter(QObject* obj, QEvent* e)
{
    if (obj != m_edit || e->type() != QEvent::KeyPress)
        return QWidget::eventFilter(obj, e);
    auto* ke = static_cast<QKeyEvent*>(e);
    const int row = m_list->currentIndex().row();
    const int rows = m_model->rowCount();
    auto move = [&](int delta) {
        if (rows > 0)
            m_list->setCurrentIndex(m_model->index(std::clamp(row + delta, 0, rows - 1)));
    };
    const bool plain = !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier));
    const bool ctrl = ke->modifiers() & Qt::ControlModifier;
    if (m_bookmarkKeys.contains(QKeySequence(ke->keyCombination()))) {
        openBookmarks();
        return true;
    }
    if (ke->matches(QKeySequence::Copy) && !m_edit->hasSelectedText()) {
        copy();
        return true;
    }
    switch (ke->key()) {
    case Qt::Key_Escape:
        close();
        return true;
    case Qt::Key_Down:
        move(1);
        return true;
    case Qt::Key_Up:
        move(-1);
        return true;
    case Qt::Key_PageDown:
        move(8);
        return true;
    case Qt::Key_PageUp:
        move(-8);
        return true;
    case Qt::Key_N:
    case Qt::Key_J:
        if (!ctrl)
            return false;
        move(1);
        return true;
    case Qt::Key_K:
        if (!ctrl)
            return false;
        move(-1);
        return true;
    case Qt::Key_Space:
    case Qt::Key_Insert:
        if (ke->key() == Qt::Key_Space && typingPath())
            return false;  // names have spaces too
        toggleMark(row);
        move(1);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (row < 0 && typingPath())
            openFolder(QString(m_typed));
        else
            enterRow(row);
        return true;
    case Qt::Key_Right:
        if (!plain || m_edit->cursorPosition() < m_edit->text().size())
            return false;
        enterRow(row);
        return true;
    case Qt::Key_Left:
        if (!plain || m_edit->cursorPosition() > 0)
            return false;
        goUp();
        return true;
    case Qt::Key_Backspace:
        if (!m_edit->text().isEmpty())
            return false;
        goUp();
        return true;
    default:
        return false;
    }
}

}  // namespace tandem
