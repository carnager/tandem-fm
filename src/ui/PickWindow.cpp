#include "ui/PickWindow.h"

#include "core/Backend.h"
#include "core/DirLister.h"
#include "core/FolderHistory.h"
#include "core/Fuzzy.h"
#include "core/Shelves.h"
#include "core/Util.h"
#include "ui/DragData.h"
#include "ui/FileModel.h"
#include "ui/IconCache.h"
#include "ui/Keymap.h"
#include "ui/Theme.h"
#include "ui/viewer/ViewerWindow.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QDrag>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QHBoxLayout>
#include <QVBoxLayout>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <functional>
#include <memory>

namespace tandem {

namespace {

constexpr int kMaxRows = 400;
constexpr int kPlaces = 12;  // visited folders before anything is typed
constexpr int kWidth = 600, kHeight = 460, kPreviewWidth = 460;

QString shortPath(const QString& path)
{
    const QString home = QDir::homePath();
    if (path == home)
        return QStringLiteral("~");
    return path.startsWith(home + QLatin1Char('/')) ? QLatin1Char('~') + path.mid(home.size()) : path;
}

// A button label from GTK: "_Open" means Open, "__" an underscore.
QString plainLabel(QString label)
{
    label.replace(QLatin1String("__"), QChar(1));
    label.remove(QLatin1Char('_'));
    return label.replace(QChar(1), QLatin1Char('_'));
}

QString nameOf(const QString& path)
{
    const QString name = baseName(path);
    return name.isEmpty() ? path : name;
}

// Tandem's keys for a command, single keys only.
QList<QKeySequence> commandKeys(const QString& id, const QString& fallback)
{
    QList<QKeySequence> keys;
    for (const QString& k : Keymap::instance().commandKeys(id).value_or(QStringList{fallback}))
        if (const QKeySequence seq(k, QKeySequence::PortableText); seq.count() == 1)
            keys << seq;
    return keys;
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

PickWindow::PickWindow(const PickRequest& request) : m_request(request)
{
    using Kind = PickRequest::Kind;
    setObjectName(QStringLiteral("pickWindow"));
    m_filter = m_request.filters.isEmpty() ? 0 : std::clamp(m_request.filter, 0, int(m_request.filters.size()) - 1);
    QString title = m_request.title, accept = plainLabel(m_request.acceptLabel);
    switch (m_request.kind) {
    case Kind::Drag: title = tr("Pick files"); break;
    case Kind::Open:
        title = title.isEmpty() ? tr("Open") : title;
        accept = accept.isEmpty() ? tr("Open") : accept;
        break;
    case Kind::Folder:
        title = title.isEmpty() ? tr("Choose a folder") : title;
        accept = accept.isEmpty() ? tr("Choose") : accept;
        break;
    case Kind::Save:
        title = title.isEmpty() ? tr("Save") : title;
        accept = accept.isEmpty() ? tr("Save") : accept;
        break;
    }
    setWindowTitle(title);
    const double scale = interfaceScale();
    setFixedSize(qRound(kWidth * scale), qRound(kHeight * scale));
    setAttribute(Qt::WA_StyledBackground);
    // Only the list's side: the preview has its own look.
    setThemeStyle(this, QStringLiteral(
        "#pickWindow { background: @header; }"
        "#pickList QLineEdit { background: @base; color: @text; border: 1px solid @border; border-radius: 8px;"
        "  padding: 7px 10px; }"
        "#pickList QLineEdit:focus { border-color: @accent; }"
        "#pickList QListView { background: transparent; border: none; outline: none; }"
        "#pickList QLabel { color: @dimText; }"
        "#pickList QLabel#pickPath { color: @accent; font-weight: 600; }"
        "#pickList QPushButton { background: @accent; color: @accentText; border: none; border-radius: 8px;"
        "  padding: 7px 18px; font-weight: 600; }"));
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("pickList"));
    side->setFixedWidth(qRound(kWidth * scale));
    outer->addWidget(side);
    auto* layout = new QVBoxLayout(side);
    layout->setContentsMargins(10, 10, 10, 8);
    layout->setSpacing(8);
    m_edit = new QLineEdit(this);
    m_edit->installEventFilter(this);
    layout->addWidget(m_edit);
    m_pathRow = new QWidget(this);
    auto* pathLayout = new QHBoxLayout(m_pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    m_path = new QLabel(m_pathRow);
    m_path->setObjectName(QStringLiteral("pickPath"));
    m_path->setTextFormat(Qt::PlainText);
    pathLayout->addWidget(m_path, 1);
    m_sortLabel = new QLabel(m_pathRow);
    m_sortLabel->setTextFormat(Qt::PlainText);
    pathLayout->addWidget(m_sortLabel);
    layout->addWidget(m_pathRow);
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
    if (chooser()) {  // the name to save as, and the button
        auto* row = new QHBoxLayout;
        row->setSpacing(8);
        if (m_request.kind == Kind::Save) {
            m_name = new QLineEdit(this);
            m_name->setPlaceholderText(tr("Name"));
            m_name->installEventFilter(this);
            connect(m_name, &QLineEdit::textChanged, this, [this] { m_confirm.clear(); });
            row->addWidget(m_name, 1);
        } else {
            row->addStretch(1);
        }
        auto* button = new QPushButton(accept, this);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCursor(Qt::PointingHandCursor);
        connect(button, &QPushButton::clicked, this, [this] { this->accept(); });
        row->addWidget(button);
        layout->addLayout(row);
    }
    m_popup = new FuzzyPopup(this);
    m_bookmarkKeys = commandKeys(QStringLiteral("bookmarks-key-chains"), QStringLiteral("Ctrl+D"));
    m_jumpKeys = commandKeys(QStringLiteral("jump-to-folder-search"), QStringLiteral("Ctrl+J"));
    m_hiddenKeys = commandKeys(QStringLiteral("show-hidden-files"), QStringLiteral("Ctrl+H"));
    m_previewKeys = commandKeys(QStringLiteral("preview"), QStringLiteral("Ctrl+Q"));
    m_detailsKeys = commandKeys(QStringLiteral("preview-details-instead-of-content"), QStringLiteral("Ctrl+I"));
    const std::pair<const char*, SortColumn> sorts[] = {
        {"sort-by-name", SortColumn::Name}, {"sort-by-extension", SortColumn::Ext},
        {"sort-by-date", SortColumn::Time}, {"sort-by-size", SortColumn::Size}};
    for (int i = 0; i < 4; ++i)
        for (const QKeySequence& k : commandKeys(QLatin1String(sorts[i].first), QStringLiteral("Ctrl+F%1").arg(i + 3)))
            m_sortKeys.append({k, sorts[i].second});
    // The picker's own sort, the newest first until another is chosen.
    QSettings settings;
    m_sort.column = SortColumn(settings.value(QStringLiteral("pick/sort"), int(SortColumn::Time)).toInt());
    m_sort.descending = settings.value(QStringLiteral("pick/descending"), true).toBool();
    m_sort.foldersFirst = m_sort.column != SortColumn::Time;
    m_hidden = settings.value(QStringLiteral("view/showHidden"), false).toBool();
    runDrag = [this](QMimeData* mime, const QPixmap& pixmap) { return dragOut(mime, pixmap); };

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(120);  // holding an arrow key doesn't decode every file
    connect(m_previewTimer, &QTimer::timeout, this, [this] { updatePreview(); });
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, m_previewTimer, qOverload<>(&QTimer::start));
    connect(m_model, &QAbstractItemModel::modelReset, m_previewTimer, qOverload<>(&QTimer::start));

    connect(m_edit, &QLineEdit::textChanged, this, [this] { textChanged(); });
    connect(m_list, &QListView::doubleClicked, this, [this](const QModelIndex& i) {
        const PopupItem* it = m_model->item(i.row());
        if (it && m_files.contains(it->key) && m_request.kind == PickRequest::Kind::Open)
            finish({it->key});
        else if (it && m_files.contains(it->key) && m_name)
            takeName(it->title);
        else
            enterRow(i.row());
    });
    connect(&FolderHistory::instance(), &FolderHistory::bookmarksChanged, this, [this] {
        if (m_folder.isEmpty() && m_typed.isEmpty())
            fillPlaces();
    });
    showMarks();
    showPlaces();
    if (m_request.kind == Kind::Save && m_request.folder.isEmpty())
        m_request.folder = QDir::homePath();
    if (!m_request.folder.isEmpty())
        openFolder(m_request.folder);
    setPreview(settings.value(QStringLiteral("pick/preview"), false).toBool());
    if (m_name)
        takeName(m_request.name);
    else
        m_edit->setFocus();
}

// Saving: the name, its stem selected to type over.
void PickWindow::takeName(const QString& name)
{
    m_name->setText(name);
    m_name->setFocus();
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    m_name->setSelection(0, dot > 0 ? dot : int(name.size()));
}

void PickWindow::finish(const QStringList& paths)
{
    m_done = true;
    hide();
    emit chosen(paths);
}

void PickWindow::accept()
{
    const PopupItem* it = m_model->item(m_list->currentIndex().row());
    switch (m_request.kind) {
    case PickRequest::Kind::Drag:
        return;
    case PickRequest::Kind::Open:
        if (!m_marked.isEmpty())
            finish(m_marked);
        else if (it && m_files.contains(it->key))
            finish({it->key});
        else if (it)
            openFolder(QString(it->key));
        return;
    case PickRequest::Kind::Folder:
        if (!m_marked.isEmpty())
            finish(m_marked);
        else if (it)
            finish({it->key});
        else if (!m_folder.isEmpty())
            finish({m_folder});
        return;
    case PickRequest::Kind::Save:
        save();
        return;
    }
}

// The name goes into the folder listed; a path in it goes there. Asks once
// before replacing a file, inline; a folder's name opens it.
void PickWindow::save()
{
    auto say = [this](const QString& text) {
        m_message->setText(text);
        m_message->show();
        m_name->setFocus();
    };
    const QString name = m_name->text().trimmed();
    if (name.isEmpty())
        return say(tr("Type a name to save as"));
    QString target;
    if (name.startsWith(QLatin1Char('/')) || name == QLatin1String("~") || name.startsWith(QLatin1String("~/")))
        target = expandUserPath(name);
    else if (m_folder.isEmpty())
        return say(tr("Open a folder to save in"));
    else
        target = QDir::cleanPath(m_folder + QLatin1Char('/') + name);
    QPointer<PickWindow> self(this);
    ioPool()->start([self, target, say] {
        const QFileInfo file(target);
        const bool exists = file.exists(), isDir = file.isDir();
        const bool parentOk = QFileInfo(parentPath(target)).isDir();
        postToUi([self, target, exists, isDir, parentOk, say] {
            if (!self || self->m_done)
                return;
            if (isDir) {
                self->m_name->clear();
                self->openFolder(target);
                self->m_name->setFocus();
            } else if (!parentOk) {
                say(tr("There is no folder “%1”").arg(shortPath(parentPath(target))));
            } else if (exists && self->m_confirm != target) {
                say(tr("“%1” already exists. Enter again replaces it.").arg(baseName(target)));
                self->m_confirm = target;  // typing in the name clears it
            } else {
                self->finish({target});
            }
        });
    });
}

void PickWindow::nextFilter()
{
    m_filter = (m_filter + 1) % int(m_request.filters.size());
    showSort();
    reload();
}

// A preview beside the list, as in Tandem's preview column; remembered.
void PickWindow::setPreview(bool on)
{
    if (on == (m_preview != nullptr))
        return;
    const double scale = interfaceScale();
    if (on) {
        m_preview = new ViewerWindow({}, -1, this, true);
        m_preview->setObjectName(QStringLiteral("pickPreview"));
        m_preview->setFocusPolicy(Qt::NoFocus);
        layout()->addWidget(m_preview);
        setFixedSize(qRound((kWidth + kPreviewWidth) * scale), qRound(kHeight * scale));
        updatePreview();
    } else {
        delete m_preview;
        m_preview = nullptr;
        setFixedSize(qRound(kWidth * scale), qRound(kHeight * scale));
    }
    QSettings().setValue(QStringLiteral("pick/preview"), on);
    showMarks();
    m_edit->setFocus();
}

void PickWindow::updatePreview()
{
    if (!m_preview)
        return;
    const PopupItem* it = m_model->item(m_list->currentIndex().row());
    if (!it)
        m_preview->showNote(tr("Nothing to preview"));
    else if (m_preview->currentPath() != it->key)
        m_preview->showFile(it->key);
    m_edit->setFocus();  // typing goes on searching
}

QListView* PickWindow::list() const
{
    return m_list;
}

void PickWindow::showPlaces()
{
    m_folder.clear();
    m_typed.clear();
    m_edit->clear();
    m_edit->setPlaceholderText(tr("Search shelves and folders, or type a path"));
    fillPlaces();
}

void PickWindow::fillPlaces()
{
    const quint64 gen = ++m_gen;
    QList<PopupItem> items;
    m_files.clear();
    m_pathRow->hide();  // places aren't sorted
    QStringList shelved;
    const bool files = m_request.kind == PickRequest::Kind::Drag || m_request.kind == PickRequest::Kind::Open;
    for (int shelf : files ? Shelves::instance().used() : QList<int>())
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
    m_edit->clear();
    m_edit->setPlaceholderText(tr("Search in %1").arg(nameOf(path)));
    load(path, m_hidden);
}

void PickWindow::showSort()
{
    QString text;
    switch (m_sort.column) {
    case SortColumn::Time: text = m_sort.descending ? tr("Newest first") : tr("Oldest first"); break;
    case SortColumn::Size: text = m_sort.descending ? tr("Largest first") : tr("Smallest first"); break;
    case SortColumn::Ext: text = m_sort.descending ? tr("By type, Z–A") : tr("By type, A–Z"); break;
    default: text = m_sort.descending ? tr("By name, Z–A") : tr("By name, A–Z"); break;
    }
    if (m_hidden)
        text += QStringLiteral("   ·   ") + tr("hidden files shown");
    if (!m_request.filters.isEmpty())
        text = m_request.filters[m_filter].name + QStringLiteral("   ·   ") + text;
    m_sortLabel->setText(text);
    const int room = width() - 40 - m_sortLabel->sizeHint().width();
    m_path->setText(m_path->fontMetrics().elidedText(shortPath(m_folder), Qt::ElideMiddle, room));
}

// Tandem's sort keys: another column, or the same one again turns it around.
void PickWindow::sortBy(SortColumn column)
{
    if (m_folder.isEmpty() && m_typed.isEmpty()) {  // the places have their own order
        m_message->setText(tr("Open a folder to sort it"));
        m_message->show();
        return;
    }
    if (m_sort.column == column) {
        m_sort.descending = !m_sort.descending;
    } else {
        m_sort.column = column;
        m_sort.descending = column == SortColumn::Time || column == SortColumn::Size;
        m_sort.foldersFirst = column != SortColumn::Time;  // the newest, whatever they are
    }
    QSettings settings;
    settings.setValue(QStringLiteral("pick/sort"), int(m_sort.column));
    settings.setValue(QStringLiteral("pick/descending"), m_sort.descending);
    showSort();
    reload();
}

void PickWindow::toggleHidden()
{
    m_hidden = !m_hidden;
    showSort();
    reload();
}

// The folder listed again, staying on the same row.
void PickWindow::reload()
{
    if (m_folder.isEmpty() && m_typed.isEmpty())
        return;
    const PopupItem* cur = m_model->item(m_list->currentIndex().row());
    m_keep = cur ? cur->key : QString();
    if (!m_typed.isEmpty())
        load(m_typed, m_typedHidden || m_hidden);
    else
        load(m_folder, m_hidden);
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
        const bool hidden = typedName().startsWith(QLatin1Char('.')) || m_hidden;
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
            load(m_folder, m_hidden);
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
    showSort();
    m_pathRow->show();
    ListOptions opt;
    opt.showHidden = hidden;
    opt.sort = m_sort;
    const bool folders = m_request.kind == PickRequest::Kind::Folder;
    const PickRequest::Filter filter = m_request.filters.value(m_filter);
    QPointer<PickWindow> self(this);
    ioPool()->start([self, gen, path, opt, folders, filter] {
        auto result = std::make_shared<ListResult>(listDirectory(path, opt));
        // What the app can open: folders, and files its filter takes.
        QList<QRegularExpression> globs;
        for (const QString& g : filter.globs)
            globs << QRegularExpression::fromWildcard(g, Qt::CaseInsensitive);
        const QMimeDatabase mimes;
        auto wanted = [&](const FileEntry& e) {
            if (e.isDir)
                return true;
            if (folders)
                return false;
            if (globs.isEmpty() && filter.mimeTypes.isEmpty())
                return true;
            for (const QRegularExpression& g : globs)
                if (g.match(e.name).hasMatch())
                    return true;
            if (filter.mimeTypes.isEmpty())
                return false;
            const QMimeType type = mimes.mimeTypeForFile(e.name, QMimeDatabase::MatchExtension);
            for (const QString& m : filter.mimeTypes)
                if (type.inherits(m))
                    return true;
            return false;
        };
        std::erase_if(result->entries, [&](const FileEntry& e) { return !wanted(e); });
        postToUi([self, gen, result] {
            if (!self || gen != self->m_gen)
                return;
            QList<PopupItem> items;
            const QDateTime now = QDateTime::currentDateTime();
            for (const FileEntry& e : result->entries) {
                PopupItem it;
                it.title = e.name;
                it.key = joinPath(result->path, e.name);
                it.icon = IconCache::forEntry(e);
                QStringList about;
                if (!e.isDir) {
                    about << formatSize(e.size);
                    self->m_files.insert(it.key);
                }
                if (e.mtime)
                    about << FileModel::relativeDate(e.mtime, now);
                it.subtitle = about.join(QStringLiteral("   ·   "));
                items << it;
            }
            // A file to start in: its folder, on the file.
            if (result->error == ENOTDIR && result->path == self->m_folder) {
                self->m_keep = self->m_folder;
                self->openFolder(parentPath(self->m_folder));
                return;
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
    // A file dialog takes files, or folders: one kind.
    if (m_request.kind == PickRequest::Kind::Open && !m_files.contains(it->key))
        return;
    if (!m_marked.removeOne(it->key))
        m_marked << it->key;
    showMarks();
}

void PickWindow::showMarks()
{
    m_list->viewport()->update();
    QString keys;
    const QString sep = QStringLiteral("   ·   ");
    switch (m_request.kind) {
    case PickRequest::Kind::Drag:
        keys = tr("Drag out   ·   →: open folder   ·   Space: mark   ·   %1: copy")
                   .arg(QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText));
        break;
    case PickRequest::Kind::Open:
        keys = tr("Enter: choose   ·   →: open folder");
        break;
    case PickRequest::Kind::Folder:
        keys = tr("Enter: choose   ·   →: open folder   ·   %1: this folder")
                   .arg(QKeySequence(Qt::CTRL | Qt::Key_Return).toString(QKeySequence::NativeText));
        break;
    case PickRequest::Kind::Save:
        keys = tr("Tab: name or search   ·   →: open folder");
        break;
    }
    if (m_request.multiple)
        keys += sep + tr("Space: mark");
    if (m_request.filters.size() > 1)
        keys += sep + tr("%1: file type").arg(QKeySequence(Qt::CTRL | Qt::Key_T).toString(QKeySequence::NativeText));
    if (!m_bookmarkKeys.isEmpty())
        keys += QStringLiteral("   ·   ") + tr("%1: bookmarks").arg(m_bookmarkKeys.first().toString(QKeySequence::NativeText));
    if (!m_jumpKeys.isEmpty())
        keys += QStringLiteral("   ·   ") + tr("%1: visited folders").arg(m_jumpKeys.first().toString(QKeySequence::NativeText));
    if (!m_previewKeys.isEmpty())
        keys += QStringLiteral("   ·   ") + (m_preview ? tr("%1: hide preview") : tr("%1: preview"))
                                              .arg(m_previewKeys.first().toString(QKeySequence::NativeText));
    if (!m_marked.isEmpty())
        keys = tr("%n marked", nullptr, int(m_marked.size())) + QStringLiteral("   ·   ") + keys;
    // Lines break between the hints only.
    QStringList hints = keys.split(sep);
    for (QString& h : hints)
        h.replace(QLatin1Char(' '), QChar(0x00A0));
    m_footer->setText(hints.join(sep));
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
    m_popup->open(tr("Type a bookmark's key"), items, tr("Enter: go   ·   Tab: search"));
}

// Every folder Tandem visited, as with its own jump key; what was typed searches.
void PickWindow::jumpToFolder()
{
    QList<PopupItem> items;
    const QIcon folder = IconCache::themed("folder");
    for (const FolderHistory::Item& f : FolderHistory::instance().items()) {
        if (isRemoteLocation(f.path))
            continue;
        PopupItem it;
        it.key = f.path;
        it.title = nameOf(f.path);
        it.subtitle = shortPath(f.path);
        it.matchSubtitle = true;
        it.icon = folder;
        it.bonus = int(12 * std::log2(1 + f.frecency)) + (f.pinned ? 24 : 0);
        it.run = [this, path = f.path] { openFolder(path); };
        items << it;
    }
    const QString query = typingPath() ? QString() : m_edit->text().trimmed();
    m_popup->open(tr("Jump to a folder: type parts of its path"), items, tr("Enter: go"));
    if (!query.isEmpty())
        m_popup->setQuery(query);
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
    if (chooser())
        return;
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

bool PickWindow::commonKey(QKeyEvent* ke)
{
    const QKeySequence pressed(ke->keyCombination());
    if (m_bookmarkKeys.contains(pressed)) {
        openBookmarks();
        return true;
    }
    if (m_jumpKeys.contains(pressed)) {  // before Ctrl+J as "down"
        jumpToFolder();
        return true;
    }
    if (m_previewKeys.contains(pressed)) {
        setPreview(!m_preview);
        return true;
    }
    if (m_detailsKeys.contains(pressed)) {  // as in Tandem: opens the preview too
        const bool on = !QSettings().value(QStringLiteral("preview/info"), false).toBool();
        setPreview(true);
        m_preview->setShowInfo(on);
        return true;
    }
    if (m_preview && (ke->modifiers() & Qt::ShiftModifier)
        && (ke->key() == Qt::Key_PageDown || ke->key() == Qt::Key_PageUp)) {
        m_preview->scrollPage(ke->key() == Qt::Key_PageDown ? 1 : -1);
        return true;
    }
    if (m_hiddenKeys.contains(pressed)) {
        toggleHidden();
        return true;
    }
    for (const auto& [key, column] : std::as_const(m_sortKeys))
        if (key == pressed) {
            sortBy(column);
            return true;
        }
    if (m_request.filters.size() > 1 && pressed == QKeySequence(Qt::CTRL | Qt::Key_T)) {
        nextFilter();
        return true;
    }
    if (ke->key() == Qt::Key_Escape) {
        close();
        return true;
    }
    return false;
}

bool PickWindow::eventFilter(QObject* obj, QEvent* e)
{
    if ((obj != m_edit && obj != m_name) || e->type() != QEvent::KeyPress)
        return QWidget::eventFilter(obj, e);
    auto* ke = static_cast<QKeyEvent*>(e);
    if (commonKey(ke))
        return true;
    if (obj == m_name) {  // saving: Enter saves, Tab goes to the search
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            save();
            return true;
        }
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            m_edit->setFocus();
            return true;
        }
        return false;
    }
    const int row = m_list->currentIndex().row();
    const int rows = m_model->rowCount();
    auto move = [&](int delta) {
        if (rows > 0)
            m_list->setCurrentIndex(m_model->index(std::clamp(row + delta, 0, rows - 1)));
    };
    const bool plain = !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier));
    const bool ctrl = ke->modifiers() & Qt::ControlModifier;
    if (!chooser() && ke->matches(QKeySequence::Copy) && !m_edit->hasSelectedText()) {
        copy();
        return true;
    }
    const PopupItem* current = m_model->item(row);
    const bool onFile = current && m_files.contains(current->key);
    switch (ke->key()) {
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        if (!m_name)
            return false;
        m_name->setFocus();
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
        if (chooser() && !m_request.multiple)
            return false;
        toggleMark(row);
        move(1);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (row < 0 && typingPath())
            openFolder(QString(m_typed));
        else if (m_request.kind == PickRequest::Kind::Folder && ctrl && !m_folder.isEmpty())
            finish({m_folder});  // the one listed
        else if (m_request.kind == PickRequest::Kind::Open && onFile)
            accept();
        else if (m_request.kind == PickRequest::Kind::Open && !m_marked.isEmpty() && !current)
            accept();
        else if (m_request.kind == PickRequest::Kind::Folder)
            accept();
        else if (m_name && onFile)
            takeName(current->title);  // to replace it
        else if (m_name && !current)
            save();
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
