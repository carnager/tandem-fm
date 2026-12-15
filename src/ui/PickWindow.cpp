#include "ui/PickWindow.h"

#include "core/Backend.h"
#include "core/DirLister.h"
#include "core/DirWatcher.h"
#include "core/FolderHistory.h"
#include "core/Fuzzy.h"
#include "core/Mounts.h"
#include "core/Shelves.h"
#include "core/Util.h"
#include "ui/DragData.h"
#include "ui/FileModel.h"
#include "ui/IconCache.h"
#include "ui/KeyButton.h"
#include "ui/Keymap.h"
#include "ui/PathBar.h"
#include "ui/Theme.h"
#include "ui/viewer/ViewerWindow.h"

#include <QAction>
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
#include <QMenu>
#include <QMimeData>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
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
constexpr int kWidth = 680, kHeight = 480, kPreviewWidth = 460;

QKeySequence clearShelfKey()
{
    return QKeySequence(Qt::CTRL | Qt::Key_X);  // ⌘X on macOS
}

// Wrapping row of bottom-bar KeyButtons so longer translations never clip.
class PickFlowLayout : public QLayout {
public:
    explicit PickFlowLayout(QWidget* parent, int spacing = 5) : QLayout(parent) { setSpacing(spacing); }
    ~PickFlowLayout() override
    {
        while (QLayoutItem* item = takeAt(0))
            delete item;
    }
    void addItem(QLayoutItem* item) override { m_items.append(item); }
    int count() const override { return int(m_items.size()); }
    QLayoutItem* itemAt(int i) const override { return m_items.value(i); }
    QLayoutItem* takeAt(int i) override { return i >= 0 && i < m_items.size() ? m_items.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
    QSize sizeHint() const override
    {
        const QMargins m = contentsMargins();
        int w = 0, h = 0;
        for (QLayoutItem* item : m_items) {
            if (item->isEmpty())
                continue;
            const QSize s = item->sizeHint();
            w += s.width() + spacing();
            h = qMax(h, s.height());
        }
        return {qMax(0, w - spacing()) + m.left() + m.right(), h + m.top() + m.bottom()};
    }
    QSize minimumSize() const override
    {
        const QMargins m = contentsMargins();
        QSize s;
        for (QLayoutItem* item : m_items)
            if (!item->isEmpty())
                s = s.expandedTo(item->minimumSize());
        return {s.width() + m.left() + m.right(), s.height() + m.top() + m.bottom()};
    }
    void setGeometry(const QRect& r) override
    {
        QLayout::setGeometry(r);
        arrange(r, true);
    }

private:
    int arrange(const QRect& r, bool place) const
    {
        const QMargins m = contentsMargins();
        const QRect inner = r.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
        int x = inner.x(), y = inner.y(), line = 0;
        for (QLayoutItem* item : m_items) {
            if (item->isEmpty())
                continue;
            const QSize s = item->sizeHint();
            if (x > inner.x() && x + s.width() > inner.right() + 1) {
                x = inner.x();
                y += line + spacing();
                line = 0;
            }
            if (place)
                item->setGeometry(QRect(QPoint(x, y), s));
            x += s.width() + spacing();
            line = qMax(line, s.height());
        }
        return y + line - r.y() + m.bottom();
    }
    QList<QLayoutItem*> m_items;
};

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

QString firstKeyText(const QList<QKeySequence>& keys)
{
    return keys.isEmpty() ? QString() : keys.first().toString(QKeySequence::NativeText);
}

QString tipWithKey(const QString& label, const QList<QKeySequence>& keys)
{
    const QString k = firstKeyText(keys);
    return k.isEmpty() ? label : QStringLiteral("%1 (%2)").arg(label, k);
}

// Mounts nobody browses to: system subvolumes, caches, temp space.
bool isSystemMount(const MountPoint& m)
{
    if (m.isNetwork || m.isRemovable)
        return false;
    if (m.fsType == QLatin1String("tmpfs") || m.fsType == QLatin1String("efivarfs"))
        return true;
    for (const char* p : {"/var", "/tmp", "/usr", "/opt", "/srv", "/root", "/boot/efi", "/efi", "/nix", "/snap"})
        if (m.path == QLatin1String(p) || m.path.startsWith(QLatin1String(p) + QLatin1Char('/')))
            return true;
    const QString home = QDir::homePath();
    return home == m.path || home.startsWith(m.path + QLatin1Char('/'));
}

void setToolGlyph(QToolButton* b, const char* icon, const char* fallback, const QString& textFallback,
                  const QColor& color, const QColor& disabledColor, const QColor& checkedColor = {})
{
    const QIcon normal = IconCache::glyph(icon, fallback, color);
    if (!normal.isNull()) {
        QIcon combined;
        const QIcon off = IconCache::glyph(icon, fallback, disabledColor);
        const QIcon on = checkedColor.isValid() ? IconCache::glyph(icon, fallback, checkedColor) : QIcon();
        for (int size : {16, 22, 24, 32}) {
            if (const QPixmap pm = normal.pixmap(size); !pm.isNull())
                combined.addPixmap(pm, QIcon::Normal, QIcon::Off);
            if (const QPixmap pm = off.pixmap(size); !pm.isNull())
                combined.addPixmap(pm, QIcon::Disabled, QIcon::Off);
            if (const QPixmap pm = on.pixmap(size); !pm.isNull())
                combined.addPixmap(pm, QIcon::Normal, QIcon::On);
        }
        b->setIcon(combined);
        b->setText({});
    } else {
        b->setIcon({});
        b->setText(textFallback);
    }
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

// A marked row has a full-width tint under the row and a crisp stripe along the
// left edge that stays visible even under the solid accent cursor.
class PickDelegate : public PopupDelegate {
public:
    PickDelegate(QObject* parent, const QStringList* marked) : PopupDelegate(parent), m_marked(marked) {}
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        const auto* model = static_cast<const PopupModel*>(idx.model());
        const PopupItem* it = model->item(idx.row());
        const bool isMarked = it && m_marked->contains(it->key);
        QRect r = opt.rect;
        if (isMarked) {
            if (!model->header(idx.row()).isEmpty())
                r.setTop(r.top() + rowHeight(opt.fontMetrics));
            p->fillRect(r, theme().markBg);
        }
        PopupDelegate::paint(p, opt, idx);
        if (isMarked)
            p->fillRect(QRect(r.left(), r.top(), 4, r.height()), theme().mark);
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
        if (e->button() == Qt::BackButton || e->button() == Qt::ForwardButton) {
            e->ignore();
            return;
        }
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
    QSettings settings;
    m_litHeader = settings.value(QStringLiteral("view/highlightActiveHeader"), true).toBool();

    m_bookmarkKeys = commandKeys(QStringLiteral("bookmarks-key-chains"), QStringLiteral("Ctrl+D"));
    m_jumpKeys = commandKeys(QStringLiteral("jump-to-folder-search"), QStringLiteral("Ctrl+J"));
    m_hiddenKeys = commandKeys(QStringLiteral("show-hidden-files"), QStringLiteral("Ctrl+H"));
    m_previewKeys = commandKeys(QStringLiteral("preview"), QStringLiteral("Ctrl+Q"));
    m_detailsKeys = commandKeys(QStringLiteral("preview-details-instead-of-content"), QStringLiteral("Ctrl+I"));
    m_mkdirKeys = commandKeys(QStringLiteral("new-folder"), QStringLiteral("F7"));
    if (const QKeySequence altNew(Qt::CTRL | Qt::SHIFT | Qt::Key_N); !m_mkdirKeys.contains(altNew))
        m_mkdirKeys << altNew;
    m_backKeys = commandKeys(QStringLiteral("back"), QStringLiteral("Alt+Left"));
    m_forwardKeys = commandKeys(QStringLiteral("forward"), QStringLiteral("Alt+Right"));
    m_homeKeys = commandKeys(QStringLiteral("home"), QStringLiteral("Ctrl+`"));
    m_rootKeys = commandKeys(QStringLiteral("root"), QStringLiteral("Ctrl+\\"));
    m_pathKeys = commandKeys(QStringLiteral("go-to-path"), QStringLiteral("Ctrl+L"));
    m_refreshKeys = commandKeys(QStringLiteral("refresh"), QStringLiteral("Ctrl+R"));
    const std::pair<const char*, SortColumn> sorts[] = {
        {"sort-by-name", SortColumn::Name}, {"sort-by-extension", SortColumn::Ext},
        {"sort-by-date", SortColumn::Time}, {"sort-by-size", SortColumn::Size}};
    for (int i = 0; i < 4; ++i)
        for (const QKeySequence& k : commandKeys(QLatin1String(sorts[i].first), QStringLiteral("Ctrl+F%1").arg(i + 3)))
            m_sortKeys.append({k, sorts[i].second});

    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(2, 2, 2, 2);  // inside the 2px accent frame
    outer->setSpacing(0);
    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("pickList"));
    side->setFixedWidth(qRound(kWidth * scale) - 4);
    outer->addWidget(side);
    auto* layout = new QVBoxLayout(side);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Header bar: matches the active panel's bar, with navigation and tools.
    m_pathRow = new QWidget(side);
    m_pathRow->setObjectName(QStringLiteral("pickHeader"));
    m_pathRow->setAttribute(Qt::WA_StyledBackground);
    auto* pathLayout = new QHBoxLayout(m_pathRow);
    pathLayout->setContentsMargins(8, 6, 8, 6);
    pathLayout->setSpacing(3);

    auto makeTool = [this](const QString& tip, bool checkable = false) {
        auto* b = new QToolButton(m_pathRow);
        b->setObjectName(QStringLiteral("pickTool"));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(checkable);
        b->setToolTip(tip);
        return b;
    };

    m_backBtn = makeTool(tipWithKey(tr("Back"), m_backKeys));
    m_forwardBtn = makeTool(tipWithKey(tr("Forward"), m_forwardKeys));
    m_upBtn = makeTool(tr("Parent folder (%1)").arg(QKeySequence(Qt::ALT | Qt::Key_Up).toString(QKeySequence::NativeText)));
    m_placesBtn = makeTool(tr("Places"), true);
    connect(m_backBtn, &QToolButton::clicked, this, [this] { goBack(); });
    connect(m_forwardBtn, &QToolButton::clicked, this, [this] { goForward(); });
    connect(m_upBtn, &QToolButton::clicked, this, [this] { goUp(); });
    connect(m_placesBtn, &QToolButton::clicked, this, [this] {
        showPlaces();
        restoreInputFocus();
    });
    pathLayout->addWidget(m_backBtn);
    pathLayout->addWidget(m_forwardBtn);
    pathLayout->addWidget(m_upBtn);
    pathLayout->addWidget(m_placesBtn);
    pathLayout->addSpacing(4);

    QFont pathFont = sized(font(), TextSize::Larger);
    pathFont.setWeight(QFont::Bold);

    m_pathBar = new PathBar(m_pathRow);
    m_pathBar->setObjectName(QStringLiteral("pickPathBar"));
    m_pathBar->setFont(pathFont);
    m_pathEdit = m_pathBar->findChild<QLineEdit*>();
    if (m_pathEdit)
        m_pathEdit->installEventFilter(this);
    connect(m_pathBar, &PathBar::segmentClicked, this, [this](const QString& p) {
        const QString cur = currentFolder();
        if (cur.startsWith(p + QLatin1Char('/'))) {
            const QString child = cur.mid(p == QLatin1String("/") ? 1 : p.size() + 1).section(QLatin1Char('/'), 0, 0);
            m_keep = joinPath(p, child);
        }
        openFolder(p);
        restoreInputFocus();
    });
    connect(m_pathBar, &PathBar::pathEntered, this, [this](const QString& text) {
        const QString trimmed = text.trimmed();
        if (!trimmed.isEmpty()) {
            QString target;
            if (trimmed.startsWith(QLatin1Char('/')) || trimmed == QLatin1String("~")
                || trimmed.startsWith(QLatin1String("~/")))
                target = expandUserPath(trimmed);
            else if (!m_folder.isEmpty())
                target = QDir::cleanPath(m_folder + QLatin1Char('/') + trimmed);
            else
                target = expandUserPath(trimmed);
            openFolder(target);
        }
        restoreInputFocus();
        updateNav();
    });
    pathLayout->addWidget(m_pathBar, 1);

    m_placesTitle = new QLabel(tr("Places"), m_pathRow);
    m_placesTitle->setObjectName(QStringLiteral("pickPlacesTitle"));
    m_placesTitle->setFont(pathFont);
    m_placesTitle->setTextFormat(Qt::PlainText);
    m_placesTitle->setCursor(Qt::IBeamCursor);
    m_placesTitle->setToolTip(tipWithKey(tr("Click to type a path"), m_pathKeys));
    m_placesTitle->installEventFilter(this);
    pathLayout->addWidget(m_placesTitle, 1);

    m_hiddenBtn = makeTool(tipWithKey(tr("Show hidden files"), m_hiddenKeys), true);
    m_hiddenBtn->setText(QStringLiteral(".*"));
    QFont hf = m_hiddenBtn->font();
    hf.setWeight(QFont::Bold);
    m_hiddenBtn->setFont(hf);
    connect(m_hiddenBtn, &QToolButton::clicked, this, [this] { toggleHidden(); });

    m_sortBtn = new QToolButton(m_pathRow);
    m_sortBtn->setObjectName(QStringLiteral("pickDrop"));
    m_sortBtn->setAutoRaise(true);
    m_sortBtn->setFocusPolicy(Qt::NoFocus);
    m_sortBtn->setCursor(Qt::PointingHandCursor);
    m_sortBtn->setPopupMode(QToolButton::InstantPopup);
    QFont sf = sized(font(), TextSize::Small);
    sf.setWeight(QFont::Bold);
    sf.setCapitalization(QFont::AllUppercase);
    m_sortBtn->setFont(sf);
    m_sortMenu = new QMenu(m_sortBtn);
    m_sortBtn->setMenu(m_sortMenu);
    pathLayout->addWidget(m_hiddenBtn);
    pathLayout->addWidget(m_sortBtn);
    layout->addWidget(m_pathRow);

    // Search / path input strip.
    auto* searchRow = new QWidget(side);
    searchRow->setObjectName(QStringLiteral("pickSearchRow"));
    searchRow->setAttribute(Qt::WA_StyledBackground);
    auto* searchLayout = new QHBoxLayout(searchRow);
    searchLayout->setContentsMargins(8, 7, 8, 7);
    searchLayout->setSpacing(6);
    m_edit = new QLineEdit(searchRow);
    QFont editFont = font();
    if (editFont.pointSizeF() > 0)
        editFont = sized(editFont, TextSize::Larger);
    else
        editFont.setPixelSize(qRound(editFont.pixelSize() * 1.1));
    m_edit->setFont(editFont);
    m_edit->installEventFilter(this);
    searchLayout->addWidget(m_edit, 1);
    layout->addWidget(searchRow);

    // Inline new-folder bar, shown on F7 / Ctrl+Shift+N or the toolbar button.
    m_mkdirBar = new QWidget(side);
    m_mkdirBar->setObjectName(QStringLiteral("pickMkdir"));
    m_mkdirBar->setAttribute(Qt::WA_StyledBackground);
    auto* mkdirLayout = new QHBoxLayout(m_mkdirBar);
    mkdirLayout->setContentsMargins(8, 6, 8, 6);
    mkdirLayout->setSpacing(6);
    auto* mkdirLabel = new QLabel(tr("New folder"), m_mkdirBar);
    mkdirLabel->setObjectName(QStringLiteral("pickCaps"));
    QFont capsFont = sized(font(), TextSize::Badge);
    capsFont.setWeight(QFont::Bold);
    capsFont.setCapitalization(QFont::AllUppercase);
    capsFont.setLetterSpacing(QFont::PercentageSpacing, 106);
    mkdirLabel->setFont(capsFont);
    mkdirLayout->addWidget(mkdirLabel);
    m_mkdirEdit = new QLineEdit(m_mkdirBar);
    m_mkdirEdit->setPlaceholderText(tr("New folder name (use / for nested)"));
    m_mkdirEdit->installEventFilter(this);
    mkdirLayout->addWidget(m_mkdirEdit, 1);
    QFont btnCaps = font();
    btnCaps.setWeight(QFont::Bold);
    btnCaps.setCapitalization(QFont::AllUppercase);
    btnCaps.setLetterSpacing(QFont::PercentageSpacing, 104);
    m_mkdirCreateBtn = new QPushButton(tr("Create"), m_mkdirBar);
    m_mkdirCreateBtn->setObjectName(QStringLiteral("pickSmallBtn"));
    m_mkdirCreateBtn->setFont(btnCaps);
    m_mkdirCreateBtn->setFocusPolicy(Qt::NoFocus);
    m_mkdirCreateBtn->setCursor(Qt::PointingHandCursor);
    connect(m_mkdirCreateBtn, &QPushButton::clicked, this, [this] { submitNewFolder(); });
    mkdirLayout->addWidget(m_mkdirCreateBtn);
    m_mkdirCancelBtn = new QToolButton(m_mkdirBar);
    m_mkdirCancelBtn->setObjectName(QStringLiteral("pickCancelTool"));
    m_mkdirCancelBtn->setFocusPolicy(Qt::NoFocus);
    m_mkdirCancelBtn->setCursor(Qt::PointingHandCursor);
    m_mkdirCancelBtn->setText(QStringLiteral("×"));
    m_mkdirCancelBtn->setToolTip(tr("Cancel (Esc)"));
    connect(m_mkdirCancelBtn, &QToolButton::clicked, this, [this] { cancelNewFolder(); });
    mkdirLayout->addWidget(m_mkdirCancelBtn);
    m_mkdirBar->hide();
    layout->addWidget(m_mkdirBar);

    m_message = new QLabel(side);
    m_message->setObjectName(QStringLiteral("pickMessage"));
    m_message->setAttribute(Qt::WA_StyledBackground);
    m_message->setTextFormat(Qt::PlainText);
    m_message->setWordWrap(true);
    layout->addWidget(m_message);
    m_model = new PopupModel(this);
    m_list = new PickList(side);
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

    if (chooser()) {  // the name to save as, filter, cancel and accept
        auto* actionBar = new QWidget(side);
        actionBar->setObjectName(QStringLiteral("pickActions"));
        actionBar->setAttribute(Qt::WA_StyledBackground);
        auto* row = new QHBoxLayout(actionBar);
        row->setContentsMargins(10, 8, 10, 8);
        row->setSpacing(8);
        if (m_request.kind == Kind::Save) {
            auto* nameLabel = new QLabel(tr("Name"), actionBar);
            nameLabel->setObjectName(QStringLiteral("pickCaps"));
            nameLabel->setFont(capsFont);
            row->addWidget(nameLabel);
            m_name = new QLineEdit(actionBar);
            m_name->setPlaceholderText(tr("Name"));
            m_name->installEventFilter(this);
            connect(m_name, &QLineEdit::textChanged, this, [this] { m_confirm.clear(); });
            row->addWidget(m_name, 1);
        }
        if (!m_request.filters.isEmpty()) {
            m_filterBtn = new QToolButton(actionBar);
            m_filterBtn->setObjectName(QStringLiteral("pickFilter"));
            m_filterBtn->setFocusPolicy(Qt::NoFocus);
            m_filterBtn->setMaximumWidth(qRound((m_name ? 150 : 240) * scale));
            if (m_request.filters.size() > 1) {
                m_filterBtn->setCursor(Qt::PointingHandCursor);
                m_filterBtn->setPopupMode(QToolButton::InstantPopup);
                m_filterBtn->setToolTip(
                    tr("File type (%1)").arg(QKeySequence(Qt::CTRL | Qt::Key_T).toString(QKeySequence::NativeText)));
                m_filterMenu = new QMenu(m_filterBtn);
                m_filterBtn->setMenu(m_filterMenu);
            }
            row->addWidget(m_filterBtn);
        }
        if (m_request.kind != Kind::Save)
            row->addStretch(1);
        m_cancelBtn = new QPushButton(tr("Cancel"), actionBar);
        m_cancelBtn->setObjectName(QStringLiteral("pickCancel"));
        m_cancelBtn->setFont(btnCaps);
        m_cancelBtn->setFocusPolicy(Qt::NoFocus);
        m_cancelBtn->setCursor(Qt::PointingHandCursor);
        connect(m_cancelBtn, &QPushButton::clicked, this, [this] { close(); });
        row->addWidget(m_cancelBtn);
        m_acceptBtn = new QPushButton(accept, actionBar);
        m_acceptBtn->setObjectName(QStringLiteral("pickAccept"));
        m_acceptBtn->setFont(btnCaps);
        m_acceptBtn->setFocusPolicy(Qt::NoFocus);
        m_acceptBtn->setCursor(Qt::PointingHandCursor);
        connect(m_acceptBtn, &QPushButton::clicked, this, [this] { acceptButtonClicked(); });
        row->addWidget(m_acceptBtn);
        layout->addWidget(actionBar);
    }

    // Bottom bar: clickable framed KeyButtons matching the main window's bottom bar.
    auto* footerRow = new QWidget(side);
    footerRow->setObjectName(QStringLiteral("pickFooterRow"));
    footerRow->setAttribute(Qt::WA_StyledBackground);
    auto* fl = new PickFlowLayout(footerRow, 5);
    fl->setContentsMargins(8, 5, 8, 5);
    m_markBadge = new QLabel(footerRow);
    m_markBadge->setObjectName(QStringLiteral("pickMarkBadge"));
    m_markBadge->setFont(capsFont);
    m_markBadge->setAlignment(Qt::AlignCenter);
    m_markBadge->hide();
    fl->addWidget(m_markBadge);
    auto addKeyBtn = [&](const QString& key, const QString& label, const QString& tip, auto fn, bool checkable = false) {
        auto* b = new KeyButton(key, label, footerRow);
        b->setCompact(true);
        b->setCheckable(checkable);
        if (!tip.isEmpty())
            b->setToolTip(tip);
        connect(b, &QAbstractButton::clicked, this, fn);
        fl->addWidget(b);
        return b;
    };
    if (!chooser()) {
        m_copyBtn = addKeyBtn(QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText), tr("Copy"),
                              tr("Copy marked files or current file to clipboard"), [this] { copy(); });
    }
    if (!chooser() || m_request.multiple) {
        m_markBtn = addKeyBtn(QKeySequence(Qt::Key_Space).toString(QKeySequence::NativeText), tr("Mark"),
                              tr("Mark or unmark the current item (Insert while searching)"),
                              [this] { toggleMark(m_list->currentIndex().row()); });
    }
    if (m_request.kind == Kind::Drag || m_request.kind == Kind::Open) {  // the kinds that show shelves
        m_clearShelfBtn = addKeyBtn(clearShelfKey().toString(QKeySequence::NativeText), tr("Clear shelf"),
                                    tr("Take everything off the shelf (the files stay)"), [this] { clearShelf(); });
    }
    if (m_request.filters.size() > 1) {
        addKeyBtn(QKeySequence(Qt::CTRL | Qt::Key_T).toString(QKeySequence::NativeText), tr("File type"),
                  tr("Switch file type filter"), [this] { nextFilter(); });
    }
    m_mkdirKeyBtn = addKeyBtn(firstKeyText(m_mkdirKeys), tr("New folder"), tr("Create a new folder here"),
                              [this] { startNewFolder(); });
    addKeyBtn(firstKeyText(m_bookmarkKeys), tr("Bookmarks"), tr("Jump to a bookmarked folder"),
              [this] { openBookmarks(); });
    addKeyBtn(firstKeyText(m_jumpKeys), tr("Jump"), tr("Search every folder you visited"),
              [this] { jumpToFolder(); });
    m_previewBtn = addKeyBtn(firstKeyText(m_previewKeys), tr("Preview"), tr("Show or hide the preview pane"),
                             [this] { setPreview(!m_preview); }, true);
    layout->addWidget(footerRow);

    m_popup = new FuzzyPopup(this);
    // The picker's own sort, the newest first until another is chosen.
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

    m_watchTimer = new QTimer(this);
    m_watchTimer->setSingleShot(true);
    m_watchTimer->setInterval(150);
    connect(m_watchTimer, &QTimer::timeout, this, [this] { reload(); });
    auto* watcher = DirWatcher::instance();
    connect(watcher, &DirWatcher::changed, this, [this](int wd, const QStringList&) {
        if (wd == m_watch)
            m_watchTimer->start();
    });
    connect(watcher, &DirWatcher::gone, this, [this](int wd) {
        if (wd == m_watch)
            goUp();
    });
    connect(watcher, &DirWatcher::overflow, this, [this] {
        if (m_watch >= 0)
            m_watchTimer->start();
    });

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
    Shelves::instance().followFile();
    connect(&Shelves::instance(), &Shelves::changed, this, [this] {
        updateClearShelf();
        if (m_folder.isEmpty() && m_typed.isEmpty())
            fillPlaces();
    });
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] {
        applyStyle();
        updateIcons();
    });
    applyStyle();
    updateIcons();
    updateFilterButton();
    updateClearShelf();
    showMarks();
    if (m_request.kind == Kind::Save && m_request.folder.isEmpty())
        m_request.folder = QDir::homePath();
    if (!m_request.folder.isEmpty())
        navigateTo(m_request.folder, Nav::None);
    else
        navigatePlaces(Nav::None);
    setPreview(settings.value(QStringLiteral("pick/preview"), false).toBool());
    if (m_name)
        takeName(m_request.name);
    else
        m_edit->setFocus();
}

PickWindow::~PickWindow()
{
    setWatch(-1);
}

void PickWindow::applyStyle()
{
    const QString headerStyle = m_litHeader
        ? QStringLiteral(
              "#pickHeader { background: @accent; border: none; }"
              "#pickHeader QLabel#pickPlacesTitle { color: @accentText; font-weight: 700; padding: 1px 4px; }"
              "#pickHeader QLabel#crumbSep { color: @accentText; }"
              "#pickHeader QToolButton#crumb { color: @accentText; border: 1px solid transparent; padding: 1px 3px;"
              "  border-radius: 0; font-weight: 700; }"
              "#pickHeader QToolButton#crumb:hover { border-color: @accentText; }"
              "#pickHeader QToolButton#crumb::menu-indicator { image: none; }"
              "#pickHeader QToolButton#pickTool { color: @accentText; background: transparent;"
              "  border: 1px solid transparent; border-radius: 0; padding: 3px 5px; min-width: 18px; min-height: 18px; }"
              "#pickHeader QToolButton#pickTool:hover { border-color: @accentText; }"
              "#pickHeader QToolButton#pickTool:checked { color: @accent; background: @accentText; border-color: @accentText; }"
              "#pickHeader QToolButton#pickTool:disabled { color: @accentText; }"
              "#pickHeader QToolButton#pickDrop { color: @accentText; background: transparent;"
              "  border: 1px solid transparent; border-radius: 0; padding: 3px 7px; }"
              "#pickHeader QToolButton#pickDrop:hover { border-color: @accentText; }"
              "#pickHeader QToolButton#pickDrop::menu-indicator { image: none; }")
        : QStringLiteral(
              "#pickHeader { background: @header; border-bottom: 1px solid @border; }"
              "#pickHeader QLabel#pickPlacesTitle { color: @text; font-weight: 700; padding: 1px 4px; }"
              "#pickHeader QLabel#crumbSep { color: @dimText; }"
              "#pickHeader QToolButton#crumb { color: @text; border: 1px solid transparent; padding: 1px 3px;"
              "  border-radius: 0; font-weight: 700; }"
              "#pickHeader QToolButton#crumb:hover { border-color: @control; }"
              "#pickHeader QToolButton#crumb::menu-indicator { image: none; }"
              "#pickHeader QToolButton#pickTool { color: @text; background: transparent;"
              "  border: 1px solid transparent; border-radius: 0; padding: 3px 5px; min-width: 18px; min-height: 18px; }"
              "#pickHeader QToolButton#pickTool:hover { border-color: @text; }"
              "#pickHeader QToolButton#pickTool:checked { color: @accentText; background: @accent; border-color: @accent; }"
              "#pickHeader QToolButton#pickTool:disabled { color: @border; }"
              "#pickHeader QToolButton#pickDrop { color: @text; background: transparent;"
              "  border: 1px solid transparent; border-radius: 0; padding: 3px 7px; }"
              "#pickHeader QToolButton#pickDrop:hover { border-color: @text; }"
              "#pickHeader QToolButton#pickDrop::menu-indicator { image: none; }");

    // Only the list's side: the preview has its own look.
    setThemeStyle(this, QStringLiteral(
        "#pickWindow { background: @window; border: 2px solid @accent; }"
        "#pickSep { background: @border; }"
        "#pickSearchRow { background: @header; border-bottom: 1px solid @border; }"
        "#pickMkdir { background: @header; border-bottom: 1px solid @border; }"
        "#pickMessage { background: @header; color: @text; border-bottom: 1px solid @border; padding: 6px 12px; }"
        "#pickActions { background: @header; border-top: 1px solid @border; }"
        "#pickFooterRow { background: @window; border-top: 1px solid @border; }"
        "#pickList QLineEdit { background: @base; color: @text; border: 2px solid @control; border-radius: 0;"
        "  padding: 5px 9px; }"
        "#pickList QLineEdit:focus { border-color: @accent; }"
        "#pickList #pickPathBar QLineEdit { padding: 2px 6px; border: 2px solid @text; border-radius: 0; }"
        "#pickList #pickMkdir QLineEdit { padding: 4px 8px; border: 2px solid @accent; border-radius: 0; }"
        "#pickList QListView { background: @base; border: none; outline: none; }"
        "#pickList QLabel#pickCaps { color: @dimText; }"
        "#pickList QLabel#pickFooter { color: @dimText; }"
        "#pickList QLabel#pickMarkBadge { background: @mark; color: @accentText; padding: 2px 7px; }"
        "#pickList QToolButton#pickCancelTool { color: @text; background: transparent; border: 2px solid @control;"
        "  border-radius: 0; padding: 3px 8px; font-weight: 700; }"
        "#pickList QToolButton#pickCancelTool:hover { border-color: @text; }"
        "#pickList QToolButton#pickFilter { color: @text; background: @base; border: 2px solid @control;"
        "  border-radius: 0; padding: 5px 10px; font-weight: 600; }"
        "#pickList QToolButton#pickFilter:hover { border-color: @text; }"
        "#pickList QToolButton#pickFilter::menu-indicator { image: none; }"
        "#pickList QPushButton#pickAccept { background: @accent; color: @accentText; border: 2px solid @accent;"
        "  border-radius: 0; padding: 5px 18px; font-weight: 700; }"
        "#pickList QPushButton#pickAccept:hover { border-color: @text; }"
        "#pickList QPushButton#pickCancel { background: transparent; color: @text; border: 2px solid @control;"
        "  border-radius: 0; padding: 5px 14px; font-weight: 700; }"
        "#pickList QPushButton#pickCancel:hover { border-color: @text; }"
        "#pickList QPushButton#pickSmallBtn { background: @accent; color: @accentText; border: 2px solid @accent;"
        "  border-radius: 0; padding: 4px 12px; font-weight: 700; }"
        "#pickList QPushButton#pickSmallBtn:hover { border-color: @text; }") + headerStyle);
}

void PickWindow::updateIcons()
{
    const Theme& t = theme();
    const QColor c = m_litHeader ? t.accentText : t.text;
    QColor off = m_litHeader ? t.accentText : t.dimText;
    off.setAlphaF(0.35);
    const QColor on = m_litHeader ? t.accent : t.accentText;
    setToolGlyph(m_backBtn, "go-previous", nullptr, QStringLiteral("←"), c, off);
    setToolGlyph(m_forwardBtn, "go-next", nullptr, QStringLiteral("→"), c, off);
    setToolGlyph(m_upBtn, "go-up", nullptr, QStringLiteral("↑"), c, off);
    setToolGlyph(m_placesBtn, "user-bookmarks", "user-home", QStringLiteral("★"), c, off, on);
}

QAbstractButton* PickWindow::previewButton() const
{
    return m_previewBtn;
}

QAbstractButton* PickWindow::clearShelfButton() const
{
    return m_clearShelfBtn;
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

void PickWindow::acceptButtonClicked()
{
    if (m_request.kind == PickRequest::Kind::Folder) {
        if (!m_marked.isEmpty())
            finish(m_marked);
        else if (!m_folder.isEmpty())
            finish({m_folder});
        else if (const PopupItem* it = m_model->item(m_list->currentIndex().row()))
            finish({it->key});
        return;
    }
    accept();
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
                say(tr("There is no folder “%1”").arg(tildePath(parentPath(target))));
            } else if (exists && self->m_confirm != target) {
                say(tr("“%1” already exists. Enter again replaces it.").arg(baseName(target)));
                self->m_confirm = target;  // typing in the name clears it
            } else {
                self->finish({target});
            }
        });
    });
}

void PickWindow::setFilter(int index)
{
    if (m_request.filters.isEmpty())
        return;
    m_filter = std::clamp(index, 0, int(m_request.filters.size()) - 1);
    updateFilterButton();
    reload();
}

void PickWindow::nextFilter()
{
    if (m_request.filters.size() <= 1)
        return;
    setFilter((m_filter + 1) % int(m_request.filters.size()));
}

void PickWindow::updateFilterButton()
{
    if (!m_filterBtn || m_request.filters.isEmpty())
        return;
    const QString name = m_request.filters[m_filter].name;
    const QString label = m_request.filters.size() > 1 ? name + QStringLiteral(" ▾") : name;
    m_filterBtn->setText(m_filterBtn->fontMetrics().elidedText(label, Qt::ElideRight, m_filterBtn->maximumWidth() - 20));
    if (!m_filterMenu)
        return;
    m_filterMenu->clear();
    for (int i = 0; i < m_request.filters.size(); ++i) {
        QAction* a = m_filterMenu->addAction(m_request.filters[i].name);
        a->setCheckable(true);
        a->setChecked(i == m_filter);
        connect(a, &QAction::triggered, this, [this, i] { setFilter(i); });
    }
}

// A preview beside the list, as in Tandem's preview column; remembered.
void PickWindow::setPreview(bool on)
{
    m_previewBtn->setChecked(on);
    if (on == (m_preview != nullptr))
        return;
    const double scale = interfaceScale();
    if (on) {
        m_previewSep = new QWidget(this);
        m_previewSep->setObjectName(QStringLiteral("pickSep"));
        m_previewSep->setAttribute(Qt::WA_StyledBackground);
        m_previewSep->setFixedWidth(2);
        layout()->addWidget(m_previewSep);
        m_preview = new ViewerWindow({}, -1, this, true);
        m_preview->setObjectName(QStringLiteral("pickPreview"));
        m_preview->setFocusPolicy(Qt::NoFocus);
        layout()->addWidget(m_preview);
        setFixedSize(qRound((kWidth + kPreviewWidth) * scale), qRound(kHeight * scale));
        updatePreview();
    } else {
        delete m_preview;
        m_preview = nullptr;
        delete m_previewSep;
        m_previewSep = nullptr;
        setFixedSize(qRound(kWidth * scale), qRound(kHeight * scale));
    }
    QSettings().setValue(QStringLiteral("pick/preview"), on);
    showMarks();
    if (!m_name || !m_name->hasFocus())
        m_edit->setFocus();
}

void PickWindow::updatePreview()
{
    if (!m_preview)
        return;
    QPointer<QWidget> focused = focusWidget();
    const PopupItem* it = m_model->item(m_list->currentIndex().row());
    if (!it)
        m_preview->showNote(tr("Nothing to preview"));
    else if (m_preview->currentPath() != it->key)
        m_preview->showFile(it->key);
    if (!focusWidget() || m_preview->isAncestorOf(focusWidget()))
        (focused ? focused.data() : m_edit)->setFocus();
}

QListView* PickWindow::list() const
{
    return m_list;
}

void PickWindow::setWatch(int wd)
{
    if (m_watch == wd)
        return;
    DirWatcher::instance()->removeWatch(m_watch);
    m_watch = wd;
}

void PickWindow::recordHistory(const QString& prev, const QString& next, Nav nav)
{
    if (prev == next || nav == Nav::None)
        return;
    switch (nav) {
    case Nav::Push:
        m_back.append(prev);
        m_forward.clear();
        if (m_back.size() > 100)
            m_back.removeFirst();
        break;
    case Nav::Back:
        if (!m_back.isEmpty())
            m_back.removeLast();
        m_forward.append(prev);
        break;
    case Nav::Forward:
        if (!m_forward.isEmpty())
            m_forward.removeLast();
        m_back.append(prev);
        break;
    case Nav::None:
        break;
    }
}

void PickWindow::navigatePlaces(Nav nav)
{
    recordHistory(m_folder, QString(), nav);
    m_folder.clear();
    m_typed.clear();
    {
        QSignalBlocker block(m_edit);
        m_edit->clear();
    }
    m_edit->setPlaceholderText(tr("Search shelves and folders, or type a path"));
    if (m_mkdirBar->isVisible())
        m_mkdirBar->hide();
    fillPlaces();
}

void PickWindow::showPlaces()
{
    navigatePlaces(Nav::Push);
}

void PickWindow::fillPlaces()
{
    const quint64 gen = ++m_gen;
    setWatch(-1);
    QList<PopupItem> items;
    QSet<QString> seen;
    m_files.clear();
    updateNav();
    QStringList shelved;
    const bool files = m_request.kind == PickRequest::Kind::Drag || m_request.kind == PickRequest::Kind::Open;
    QList<int> shelves = files ? Shelves::instance().used() : QList<int>();
    if (m_request.shelf > 0 && shelves.removeOne(m_request.shelf))
        shelves.prepend(m_request.shelf);
    for (int shelf : std::as_const(shelves))
        for (const QString& path : Shelves::instance().items(shelf)) {
            if (isRemoteLocation(path))
                continue;
            PopupItem it;
            it.title = nameOf(path);
            it.subtitle = tildePath(parentPath(path));
            it.key = path;
            it.section = tr("Shelf %1").arg(shelf);
            it.bonus = shelf == m_request.shelf ? 30 : 20;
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
        it.subtitle = it.title == f.path ? QString() : tildePath(parentPath(f.path));
        it.key = f.path;
        it.icon = folder;
        it.section = f.pinned ? chosen : visited;
        it.bonus = f.pinned ? 10 : int(std::min(f.frecency, 10.0));
        items << it;
        seen.insert(f.path);
    }
    const QString home = QDir::homePath();
    if (!seen.contains(home)) {
        PopupItem it;
        it.title = tr("Home");
        it.subtitle = home;
        it.key = home;
        it.icon = IconCache::themed("user-home", "folder");
        it.section = tr("Places");
        items << it;
        seen.insert(home);
    }
    setItems(std::move(items), m_keep);
    m_keep.clear();
    // Which of the shelved ones are folders, which are gone, and mounted drives.
    QPointer<PickWindow> self(this);
    ioPool()->start([self, gen, shelved] {
        QHash<QString, std::optional<FileEntry>> found;
        for (const QString& path : shelved)
            for (const EntryUpdate& u : statNames(parentPath(path), {baseName(path)}, true))
                found.insert(path, u.second);
        QList<MountPoint> mounts;
        for (const MountPoint& m : listMounts())
            if (m.path != QLatin1String("/") && !isSystemMount(m))
                mounts << m;
        postToUi([self, gen, found, mounts] {
            if (!self || gen != self->m_gen)
                return;
            QList<PopupItem> items;
            QSet<QString> present;
            for (PopupItem it : std::as_const(self->m_items)) {
                if (const auto f = found.constFind(it.key); f != found.cend()) {
                    if (!*f)
                        continue;
                    it.icon = IconCache::forEntry(**f);
                    if ((*f)->isDir)
                        self->m_files.remove(it.key);
                }
                present.insert(it.key);
                items << it;
            }
            const QString drives = tr("Drives"), network = tr("Network");
            for (const MountPoint& m : mounts) {
                if (present.contains(m.path))
                    continue;
                const char* icon =
                    m.isNetwork ? "network-server" : (m.isRemovable ? "drive-removable-media" : "drive-harddisk");
                PopupItem it;
                it.title = nameOf(m.path);
                it.subtitle = m.path;
                it.key = m.path;
                it.icon = IconCache::themed(icon, "drive-harddisk");
                it.section = m.isNetwork ? network : drives;
                items << it;
                present.insert(m.path);
            }
            const int row = self->m_list->currentIndex().row();
            const PopupItem* cur = self->m_model->item(row);
            self->setItems(items, cur ? cur->key : QString());
        });
    });
}

void PickWindow::navigateTo(const QString& path, Nav nav)
{
    recordHistory(m_folder, path, nav);
    m_folder = path;
    m_typed.clear();
    {
        QSignalBlocker block(m_edit);
        m_edit->clear();
    }
    m_edit->setPlaceholderText(tr("Search in %1").arg(nameOf(path)));
    if (m_mkdirBar->isVisible())
        m_mkdirBar->hide();
    load(path, m_hidden);
}

void PickWindow::openFolder(const QString& path)
{
    navigateTo(path, Nav::Push);
}

void PickWindow::updateNav()
{
    const QString cur = currentFolder();
    const bool inFolder = !cur.isEmpty();
    m_backBtn->setEnabled(!m_back.isEmpty());
    m_forwardBtn->setEnabled(!m_forward.isEmpty());
    m_upBtn->setEnabled(!m_folder.isEmpty());
    m_placesBtn->setChecked(!inFolder);
    if (m_mkdirKeyBtn)
        m_mkdirKeyBtn->setEnabled(inFolder);
    m_hiddenBtn->setChecked(m_hidden);
    m_sortBtn->setVisible(inFolder);
    const bool editingPath = m_pathBar->isEditing();
    m_pathBar->setVisible(inFolder || editingPath);
    m_placesTitle->setVisible(!inFolder && !editingPath);
    if (inFolder && !editingPath)
        m_pathBar->setPath(cur);
    if (m_acceptBtn && m_request.kind == PickRequest::Kind::Folder)
        m_acceptBtn->setToolTip(!m_folder.isEmpty() && m_marked.isEmpty() ? tr("Choose %1").arg(tildePath(m_folder))
                                                                          : QString());
}

void PickWindow::showSort()
{
    QString shortText, fullText;
    const QString arrow = m_sort.descending ? QStringLiteral("↓") : QStringLiteral("↑");
    switch (m_sort.column) {
    case SortColumn::Time:
        shortText = m_sort.descending ? tr("Newest") : tr("Oldest");
        fullText = m_sort.descending ? tr("Newest first") : tr("Oldest first");
        break;
    case SortColumn::Size:
        shortText = tr("Size") + QLatin1Char(' ') + arrow;
        fullText = m_sort.descending ? tr("Largest first") : tr("Smallest first");
        break;
    case SortColumn::Ext:
        shortText = tr("Type") + QLatin1Char(' ') + arrow;
        fullText = m_sort.descending ? tr("By type, Z–A") : tr("By type, A–Z");
        break;
    default:
        shortText = tr("Name") + QLatin1Char(' ') + arrow;
        fullText = m_sort.descending ? tr("By name, Z–A") : tr("By name, A–Z");
        break;
    }
    m_sortBtn->setText(shortText + QStringLiteral(" ▾"));
    m_sortBtn->setToolTip(fullText);

    m_sortMenu->clear();
    const std::pair<QString, SortColumn> cols[] = {
        {tr("Name"), SortColumn::Name},
        {tr("Type"), SortColumn::Ext},
        {tr("Date"), SortColumn::Time},
        {tr("Size"), SortColumn::Size},
    };
    for (const auto& [label, col] : cols) {
        QAction* a = m_sortMenu->addAction(label);
        a->setCheckable(true);
        a->setChecked(m_sort.column == col);
        connect(a, &QAction::triggered, this, [this, col] { sortBy(col); });
    }
    m_sortMenu->addSeparator();
    QAction* rev = m_sortMenu->addAction(tr("Reverse order"));
    connect(rev, &QAction::triggered, this, [this] { toggleSortOrder(); });
    updateNav();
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

void PickWindow::toggleSortOrder()
{
    if (m_folder.isEmpty() && m_typed.isEmpty())
        return;
    m_sort.descending = !m_sort.descending;
    QSettings().setValue(QStringLiteral("pick/descending"), m_sort.descending);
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
    if (m_folder.isEmpty() && m_typed.isEmpty()) {
        fillPlaces();
        return;
    }
    const PopupItem* cur = m_model->item(m_list->currentIndex().row());
    m_keep = cur ? cur->key : QString();
    if (!m_typed.isEmpty())
        load(m_typed, m_typedHidden || m_hidden, false);
    else
        load(m_folder, m_hidden, false);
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

void PickWindow::completeTypedPath()
{
    const QString text = m_edit->text();
    if (text == QLatin1String("~")) {
        m_edit->setText(QStringLiteral("~/"));
        return;
    }
    int row = m_list->currentIndex().row();
    if (row < 0 && m_model->rowCount() == 1)
        row = 0;
    const PopupItem* it = m_model->item(row);
    if (!it)
        return;
    const QString prefix = text.chopped(typedName().size());
    const bool isDir = !m_files.contains(it->key);
    m_edit->setText(prefix + it->title + (isDir ? QStringLiteral("/") : QString()));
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

void PickWindow::load(const QString& path, bool hidden, bool clearFirst)
{
    const quint64 gen = ++m_gen;
    if (clearFirst) {
        m_files.clear();
        setItems({});
        m_message->hide();  // not "empty" before we know
    }
    showSort();
    ListOptions opt;
    opt.showHidden = hidden;
    opt.watch = true;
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
            if (!self || gen != self->m_gen) {
                DirWatcher::instance()->removeWatch(result->watch);
                return;
            }
            if (result->error) {
                DirWatcher::instance()->removeWatch(result->watch);
                self->setWatch(-1);
            } else {
                self->setWatch(result->watch);
            }
            // A file to start in: its folder, on the file.
            if (result->error == ENOTDIR && result->path == self->m_folder) {
                self->m_keep = self->m_folder;
                self->navigateTo(parentPath(self->m_folder), Nav::None);
                return;
            }
            QList<PopupItem> items;
            self->m_files.clear();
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
                it.rightSubtitle = true;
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
    // A file dialog takes files, or folders: one kind.
    if (m_request.kind == PickRequest::Kind::Open && !m_files.contains(it->key))
        return;
    if (!m_marked.removeOne(it->key))
        m_marked << it->key;
    showMarks();
    updateNav();
}

void PickWindow::showMarks()
{
    m_list->viewport()->update();
    if (!m_marked.isEmpty()) {
        m_markBadge->setText(tr("%n marked", nullptr, int(m_marked.size())));
        m_markBadge->show();
    } else {
        m_markBadge->hide();
    }
    if (m_copyBtn)
        m_copyBtn->setText(m_marked.isEmpty() ? tr("Copy") : tr("Copy %1").arg(m_marked.size()));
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

void PickWindow::goBack()
{
    if (m_back.isEmpty())
        return;
    const QString from = m_folder;
    const QString target = m_back.last();
    if (!target.isEmpty() && parentPath(from) == target)
        m_keep = from;
    if (target.isEmpty())
        navigatePlaces(Nav::Back);
    else
        navigateTo(target, Nav::Back);
}

void PickWindow::goForward()
{
    if (m_forward.isEmpty())
        return;
    const QString target = m_forward.last();
    if (target.isEmpty())
        navigatePlaces(Nav::Forward);
    else
        navigateTo(target, Nav::Forward);
}

void PickWindow::restoreInputFocus()
{
    QWidget* target = m_returnFocus ? m_returnFocus.data() : (m_name ? m_name : m_edit);
    if (!target || !target->isVisible())
        target = m_edit;
    target->setFocus();
}

void PickWindow::editPath()
{
    m_returnFocus = (m_name && m_name->hasFocus()) ? m_name : m_edit;
    if (m_mkdirBar->isVisible())
        m_mkdirBar->hide();
    const QString cur = currentFolder();
    m_pathBar->setPath(cur.isEmpty() ? QDir::homePath() : cur);
    m_placesTitle->hide();
    m_pathBar->show();
    m_pathBar->startEditing();
}

void PickWindow::startNewFolder()
{
    if (currentFolder().isEmpty()) {
        m_message->setText(tr("Open a folder to create a subfolder"));
        m_message->show();
        return;
    }
    m_returnFocus = (m_name && m_name->hasFocus()) ? m_name : m_edit;
    m_mkdirEdit->clear();
    m_message->hide();
    m_mkdirBar->show();
    m_mkdirEdit->setFocus();
}

void PickWindow::cancelNewFolder()
{
    if (!m_mkdirBar->isVisible())
        return;
    m_mkdirBar->hide();
    m_mkdirEdit->clear();
    m_message->hide();
    restoreInputFocus();
}

void PickWindow::submitNewFolder()
{
    if (m_mkdirBusy)
        return;
    const QString base = currentFolder();
    if (base.isEmpty())
        return cancelNewFolder();
    const QString name = m_mkdirEdit->text().trimmed();
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) {
        m_message->setText(tr("Type a folder name"));
        m_message->show();
        m_mkdirEdit->setFocus();
        return;
    }
    QString target;
    if (name.startsWith(QLatin1Char('/')) || name == QLatin1String("~") || name.startsWith(QLatin1String("~/")))
        target = expandUserPath(name);
    else
        target = QDir::cleanPath(base + QLatin1Char('/') + name);
    while (target.size() > 1 && target.endsWith(QLatin1Char('/')))
        target.chop(1);
    if (target.isEmpty() || target == base) {
        m_message->setText(tr("Type a folder name"));
        m_message->show();
        m_mkdirEdit->setFocus();
        return;
    }
    m_mkdirBusy = true;
    m_mkdirEdit->setEnabled(false);
    m_mkdirCreateBtn->setEnabled(false);
    QPointer<PickWindow> self(this);
    ioPool()->start([self, target] {
        const int err = QFileInfo::exists(target) ? EEXIST : makeDirectoriesAt(target);
        postToUi([self, target, err] {
            if (!self)
                return;
            self->m_mkdirBusy = false;
            self->m_mkdirEdit->setEnabled(true);
            self->m_mkdirCreateBtn->setEnabled(true);
            if (self->m_done)
                return;
            if (err == EEXIST) {
                self->m_message->setText(tr("“%1” already exists").arg(baseName(target)));
                self->m_message->show();
                self->m_mkdirEdit->setFocus();
                self->m_mkdirEdit->selectAll();
            } else if (err) {
                self->m_message->setText(tr("Cannot create folder: %1").arg(errnoString(err)));
                self->m_message->show();
                self->m_mkdirEdit->setFocus();
            } else {
                self->m_mkdirBar->hide();
                self->m_mkdirEdit->clear();
                self->m_message->hide();
                self->openFolder(target);
                self->restoreInputFocus();
            }
        });
    });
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
        it.subtitle = tildePath(f.path);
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
        QFont f = p.font();
        f.setWeight(QFont::Bold);
        p.setFont(f);
        const QString count = QString::number(paths.size());
        const qreal w = std::max(16, p.fontMetrics().horizontalAdvance(count) + 8);
        const QRectF badge(32 - w, 16, w, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(theme().accent);
        p.drawRect(badge);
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

// The shelf of the row the cursor is on; else the one asked for
// (--pick --shelf N), or the only one with something on it.
int PickWindow::shelfToClear() const
{
    const Shelves& shelves = Shelves::instance();
    const QList<int> used = shelves.used();
    const bool asked = m_request.shelf > 0 && used.contains(m_request.shelf);
    if (m_folder.isEmpty() && m_typed.isEmpty())
        if (const PopupItem* it = m_model->item(m_list->currentIndex().row())) {
            if (asked && shelves.items(m_request.shelf).contains(it->key))
                return m_request.shelf;
            for (int shelf : used)
                if (shelves.items(shelf).contains(it->key))
                    return shelf;
        }
    if (asked)
        return m_request.shelf;
    return used.size() == 1 ? used.first() : 0;
}

void PickWindow::clearShelf()
{
    if (!m_clearShelfBtn || Shelves::instance().used().isEmpty())
        return;
    const int shelf = shelfToClear();
    if (!shelf) {
        m_message->setText(tr("Go to a row on the shelf to clear"));
        m_message->show();
        return;
    }
    m_message->hide();
    Shelves::instance().clear(shelf);
}

void PickWindow::updateClearShelf()
{
    if (m_clearShelfBtn)
        m_clearShelfBtn->setEnabled(!Shelves::instance().used().isEmpty());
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

void PickWindow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::BackButton) {
        goBack();
        return;
    }
    if (e->button() == Qt::ForwardButton) {
        goForward();
        return;
    }
    QWidget::mousePressEvent(e);
}

void PickWindow::closeEvent(QCloseEvent* e)
{
    QWidget::closeEvent(e);
    if (e->isAccepted() && !m_done)
        emit closed();
}

bool PickWindow::isCommonKey(const QKeyEvent* ke) const
{
    const QKeySequence pressed(QKeyCombination(ke->modifiers() & ~Qt::KeypadModifier, Qt::Key(ke->key())));
    if (m_bookmarkKeys.contains(pressed) || m_jumpKeys.contains(pressed) || m_mkdirKeys.contains(pressed)
        || m_backKeys.contains(pressed) || m_forwardKeys.contains(pressed)
        || pressed == QKeySequence(Qt::ALT | Qt::Key_Up) || m_homeKeys.contains(pressed)
        || m_rootKeys.contains(pressed) || m_pathKeys.contains(pressed) || m_refreshKeys.contains(pressed)
        || m_previewKeys.contains(pressed) || m_detailsKeys.contains(pressed) || m_hiddenKeys.contains(pressed)
        || (m_clearShelfBtn && pressed == clearShelfKey()) || ke->key() == Qt::Key_Escape)
        return true;
    if (m_preview && (ke->modifiers() & Qt::ShiftModifier)
        && (ke->key() == Qt::Key_PageDown || ke->key() == Qt::Key_PageUp))
        return true;
    for (const auto& [key, _] : m_sortKeys)
        if (key == pressed)
            return true;
    return m_request.filters.size() > 1 && pressed == QKeySequence(Qt::CTRL | Qt::Key_T);
}

bool PickWindow::commonKey(QKeyEvent* ke)
{
    const QKeySequence pressed(QKeyCombination(ke->modifiers() & ~Qt::KeypadModifier, Qt::Key(ke->key())));
    if (m_bookmarkKeys.contains(pressed)) {
        openBookmarks();
        return true;
    }
    if (m_jumpKeys.contains(pressed)) {  // before Ctrl+J as "down"
        jumpToFolder();
        return true;
    }
    if (m_mkdirKeys.contains(pressed)) {
        startNewFolder();
        return true;
    }
    if (m_backKeys.contains(pressed)) {
        goBack();
        return true;
    }
    if (m_forwardKeys.contains(pressed)) {
        goForward();
        return true;
    }
    if (pressed == QKeySequence(Qt::ALT | Qt::Key_Up)) {
        goUp();
        return true;
    }
    if (m_homeKeys.contains(pressed)) {
        openFolder(QDir::homePath());
        return true;
    }
    if (m_rootKeys.contains(pressed)) {
        openFolder(QStringLiteral("/"));
        return true;
    }
    if (m_pathKeys.contains(pressed)) {
        editPath();
        return true;
    }
    if (m_refreshKeys.contains(pressed)) {
        reload();
        return true;
    }
    if (m_previewKeys.contains(pressed)) {
        setPreview(!m_preview);
        return true;
    }
    if (m_detailsKeys.contains(pressed)) {  // as in Tandem: opens the preview too
        const bool on = !ViewerWindow::showsInfo();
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
    if (m_clearShelfBtn && pressed == clearShelfKey()) {
        clearShelf();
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
    if (obj == m_placesTitle && e->type() == QEvent::MouseButtonPress
        && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) {
        editPath();
        return true;
    }
    if (obj == m_pathEdit) {
        if (e->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
            e->accept();
            return true;
        }
        if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
            restoreInputFocus();
            updateNav();
            return true;
        }
        if (e->type() == QEvent::FocusOut)
            QTimer::singleShot(0, this, [this] { updateNav(); });
        return false;
    }
    if (obj == m_mkdirEdit) {
        if (e->type() == QEvent::ShortcutOverride) {
            const int k = static_cast<QKeyEvent*>(e)->key();
            if (k == Qt::Key_Escape || k == Qt::Key_Return || k == Qt::Key_Enter) {
                e->accept();
                return true;
            }
            return false;
        }
        if (e->type() != QEvent::KeyPress)
            return false;
        auto* ke = static_cast<QKeyEvent*>(e);
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            submitNewFolder();
            return true;
        }
        if (ke->key() == Qt::Key_Escape) {
            cancelNewFolder();
            return true;
        }
        return false;
    }
    if (obj != m_edit && obj != m_name)
        return QWidget::eventFilter(obj, e);
    if (e->type() == QEvent::ShortcutOverride) {
        auto* ke = static_cast<QKeyEvent*>(e);
        if (isCommonKey(ke)) {
            ke->accept();
            return true;
        }
        return false;
    }
    if (e->type() != QEvent::KeyPress)
        return QWidget::eventFilter(obj, e);
    auto* ke = static_cast<QKeyEvent*>(e);
    if (commonKey(ke))
        return true;
    const int row = m_list->currentIndex().row();
    const int rows = m_model->rowCount();
    auto move = [&](int delta) {
        if (rows > 0)
            m_list->setCurrentIndex(m_model->index(std::clamp(row + delta, 0, rows - 1)));
    };
    const bool plain = !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier));
    if (obj == m_name) {  // saving: Enter saves, Tab or arrows go to the list
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            save();
            return true;
        }
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            m_edit->setFocus();
            return true;
        }
        if (plain && (ke->key() == Qt::Key_Down || ke->key() == Qt::Key_Up
                      || ke->key() == Qt::Key_PageDown || ke->key() == Qt::Key_PageUp)) {
            const int delta = ke->key() == Qt::Key_Down      ? 1
                              : ke->key() == Qt::Key_Up      ? -1
                              : ke->key() == Qt::Key_PageDown ? 8
                                                              : -8;
            if (row < 0 && rows > 0)
                m_list->setCurrentIndex(m_model->index(0));
            else
                move(delta);
            m_edit->setFocus();
            return true;
        }
        return false;
    }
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
        if (m_name) {
            m_name->setFocus();
            return true;
        }
        if (ke->key() == Qt::Key_Tab && typingPath()) {
            completeTypedPath();
            return true;
        }
        return false;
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
        if (ke->key() == Qt::Key_Space && !m_edit->text().isEmpty())
            return false;  // while searching, names have spaces too; Insert marks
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
