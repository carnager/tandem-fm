#include "ui/FuzzyPopup.h"

#include "core/Fuzzy.h"
#include "ui/KeyButton.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QPainter>
#include <QTextLayout>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <numeric>

namespace tandem {

namespace {
constexpr int kMaxRows = 400;
constexpr int kVisibleRows = 11;
}  // namespace

// ------------------------------------------------------------- PopupModel

void PopupModel::set(const QList<PopupItem>* items, QList<Row> rows)
{
    beginResetModel();
    m_items = items;
    m_rows = std::move(rows);
    endResetModel();
}

int PopupModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant PopupModel::data(const QModelIndex& index, int role) const
{
    const PopupItem* it = item(index.row());
    if (!it)
        return {};
    if (role == Qt::DisplayRole)
        return it->title;
    if (role == Qt::DecorationRole)
        return it->icon;
    return {};
}

const PopupItem* PopupModel::item(int row) const
{
    if (!m_items || row < 0 || row >= m_rows.size())
        return nullptr;
    return &(*m_items)[m_rows[row].item];
}

const QList<int>& PopupModel::positions(int row) const
{
    return m_rows[row].positions;
}

// ---------------------------------------------------------- PopupDelegate

QSize PopupDelegate::sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& idx) const
{
    const auto* model = static_cast<const PopupModel*>(idx.model());
    const int row = rowHeight(opt.fontMetrics);
    const int header = model->header(idx.row()).isEmpty() ? 0 : row;
    return {200, row + header};  // one line each: the subtitle sits beside the title
}

static void drawHighlighted(QPainter* p, const QRect& r, const QString& text, const QList<int>& positions,
                            const QFont& font, const QColor& color, const QColor& hl, bool underlineMatch = false)
{
    if (r.width() <= 0)
        return;
    const QString shown = QFontMetrics(font).elidedText(text, Qt::ElideMiddle, r.width());
    QTextLayout layout(shown, font);
    QTextOption one;
    one.setWrapMode(QTextOption::NoWrap);  // a second line would not be drawn
    layout.setTextOption(one);
    if (shown == text && !positions.isEmpty()) {
        QList<QTextLayout::FormatRange> ranges;
        QTextCharFormat f;
        f.setForeground(hl);
        f.setFontWeight(QFont::Bold);
        if (underlineMatch)
            f.setFontUnderline(true);
        for (int pos : positions)
            if (pos < shown.size())
                ranges.append({pos, 1, f});
        layout.setFormats(ranges);
    }
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(r.width());
    layout.endLayout();
    p->setPen(color);
    layout.draw(p, QPointF(r.left(), r.top() + (r.height() - line.height()) / 2));
}

namespace {
int badgeHue(const QString& badge)
{
    static const QHash<QString, int> known = {
        {QStringLiteral("SSH"), 210}, {QStringLiteral("SMB"), 28},   {QStringLiteral("DAV"), 280},
        {QStringLiteral("FTP"), 130}, {QStringLiteral("NFS"), 175},  {QStringLiteral("MTP"), 330},
    };
    if (auto h = known.find(badge.toUpper()); h != known.end())
        return *h;
    return int(qHash(badge.toUpper()) % 360);
}
}  // namespace

void PopupDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const
{
    const auto* model = static_cast<const PopupModel*>(idx.model());
    const PopupItem* it = model->item(idx.row());
    if (!it)
        return;
    const Theme& t = theme();
    p->save();
    QStyleOptionViewItem o = opt;
    if (const QString header = model->header(idx.row()); !header.isEmpty()) {
        const int h = rowHeight(opt.fontMetrics);
        const QRect hr(opt.rect.left(), opt.rect.top(), opt.rect.width(), h);
        p->fillRect(hr, t.header);
        p->setPen(QPen(t.border, 1));
        if (idx.row() > 0)
            p->drawLine(hr.left(), hr.top(), hr.right(), hr.top());
        p->drawLine(hr.left(), hr.bottom(), hr.right(), hr.bottom());
        QFont f = sized(opt.font, TextSize::Badge);
        f.setBold(true);
        f.setLetterSpacing(QFont::PercentageSpacing, 108);
        p->setFont(f);
        p->setPen(t.dimText);
        p->drawText(hr.adjusted(12, 0, -12, 0), Qt::AlignLeft | Qt::AlignVCenter, header.toUpper());
        o.rect.setTop(o.rect.top() + h);
        p->setFont(opt.font);
    }
    const QStyleOptionViewItem& opt2 = o;
    const bool selected = opt.state & QStyle::State_Selected;
    const bool hovered = opt.state & QStyle::State_MouseOver;
    if (selected) {
        p->fillRect(opt2.rect, t.accent);
    } else if (hovered) {
        p->fillRect(opt2.rect, t.hover());
    }
    if (!selected) {
        p->setPen(t.border);
        p->drawLine(opt2.rect.left(), opt2.rect.bottom(), opt2.rect.right(), opt2.rect.bottom());
    }
    QRect r = opt2.rect.adjusted(12, 4, -12, -4);
    if (!it->icon.isNull()) {
        const int s = qRound(18 * interfaceScale());
        it->icon.paint(p, QRect(r.left(), r.top() + (r.height() - s) / 2, s, s));
        r.setLeft(r.left() + s + 10);
    }
    // Badge (kind of place) as a square framed tag at the right edge; its hue
    // follows the text, so the same kind always looks the same.
    if (!it->badge.isEmpty()) {
        QFont bf = sized(opt.font, TextSize::Badge);
        bf.setBold(true);
        bf.setLetterSpacing(QFont::PercentageSpacing, 106);
        const QFontMetrics bfm(bf);
        const int w = qMax(bfm.horizontalAdvance(it->badge) + 12, bfm.height() * 3);
        const QRect tag(r.right() - w + 1, r.top() + (r.height() - bfm.height() - 4) / 2, w, bfm.height() + 4);
        if (selected) {
            QColor bg = t.accentText;
            bg.setAlpha(32);
            p->setPen(QPen(t.accentText, 1));
            p->setBrush(bg);
            p->drawRect(QRectF(tag).adjusted(0.5, 0.5, -0.5, -0.5));
            p->setFont(bf);
            p->setPen(t.accentText);
        } else {
            const int hue = badgeHue(it->badge);
            QColor bg = QColor::fromHsl(hue, 150, t.dark ? 120 : 150);
            bg.setAlpha(t.dark ? 60 : 48);
            const QColor ink = QColor::fromHsl(hue, 120, t.dark ? 195 : 60);
            QColor edge = ink;
            edge.setAlpha(t.dark ? 130 : 110);
            p->setPen(QPen(edge, 1));
            p->setBrush(bg);
            p->drawRect(QRectF(tag).adjusted(0.5, 0.5, -0.5, -0.5));
            p->setFont(bf);
            p->setPen(ink);
        }
        p->drawText(tag, Qt::AlignCenter, it->badge);
        p->setFont(opt.font);
        r.setRight(tag.left() - 10);
    }
    // Hint (shortcut) as a square key cap on the right.
    if (!it->hint.isEmpty() && (!it->hintWhenCurrent || selected)) {
        QFont hf = sized(opt.font, TextSize::Badge);
        hf.setWeight(QFont::Bold);
        const QFontMetrics hfm(hf);
        const int w = hfm.horizontalAdvance(it->hint) + 14;
        const int h = hfm.height() + 6;
        const QRect cap(r.right() - w + 1, r.top() + (r.height() - h) / 2, w, h);
        p->setFont(hf);
        paintKeyCap(p, cap, it->hint, selected);
        p->setFont(opt.font);
        r.setRight(cap.left() - 10);
    }
    const QList<int>& pos = model->positions(idx.row());
    const QColor titleColor = selected ? t.accentText : t.text;
    QColor subColor = selected ? t.accentText : t.dimText;
    if (selected)
        subColor.setAlphaF(0.78);
    const QColor hlColor = selected ? t.accentText : t.accent;
    if (it->subtitle.isEmpty()) {
        drawHighlighted(p, r, it->title, pos, opt.font, titleColor, hlColor, selected);
    } else if (it->rightSubtitle) {
        QFont sub = sized(opt.font, TextSize::Small);
        sub.setFeature("tnum", 1);
        const QFontMetrics sfm(sub);
        const int subW = qMin(sfm.horizontalAdvance(it->subtitle) + 4, r.width() * 2 / 5);
        const QRect right(r.right() - subW + 1, r.top(), subW, r.height());
        const QRect left(r.left(), r.top(), qMax(0, r.width() - subW - 14), r.height());
        drawHighlighted(p, left, it->title, it->matchSubtitle ? QList<int>{} : pos, opt.font, titleColor, hlColor, selected);
        p->setFont(sub);
        p->setPen(subColor);
        p->drawText(right, Qt::AlignRight | Qt::AlignVCenter, sfm.elidedText(it->subtitle, Qt::ElideLeft, right.width()));
    } else {
        // Title, then the subtitle (category or path) dimmed beside it.
        QFont sub = sized(opt.font, TextSize::Small);
        // Matched letters are drawn bold: room for them all being bold.
        QFont bold = opt.font;
        bold.setBold(true);
        const QFontMetrics& fm = it->matchSubtitle || pos.isEmpty() ? opt.fontMetrics : QFontMetrics(bold);
        const int titleWidth = qMin(fm.horizontalAdvance(it->title) + 2, r.width() * 4 / 5);
        const QRect first(r.left(), r.top(), titleWidth, r.height());
        const QRect second(r.left() + titleWidth + 12, r.top(), qMax(0, r.width() - titleWidth - 12), r.height());
        drawHighlighted(p, first, it->title, it->matchSubtitle ? QList<int>{} : pos, opt.font, titleColor, hlColor, selected);
        drawHighlighted(p, second, it->subtitle, it->matchSubtitle ? pos : QList<int>{}, sub, subColor, hlColor, selected);
    }
    p->restore();
}

// ------------------------------------------------------------- FuzzyPopup

FuzzyPopup::FuzzyPopup(QWidget* window) : QFrame(window)
{
    makeFloating(this, QStringLiteral("fuzzyPopup"), QStringLiteral(
        "#fuzzyTop { background: @header; border-bottom: 1px solid @border; }"
        "QLineEdit { background: @base; color: @text; border: 2px solid @control; border-radius: 0;"
        "  padding: 6px 10px; }"
        "QLineEdit:focus { border-color: @accent; }"
        "QToolButton#mode { color: @accent; background: @base; border: 2px solid @control; border-radius: 0;"
        "  padding: 5px 10px; font-weight: 700; }"
        "QToolButton#mode:hover { border-color: @text; }"
        "QListView { background: @base; border: none; outline: none; }"
        "#fuzzyFooter { background: @window; border-top: 1px solid @border; }"
        "QLabel { color: @dimText; }"),
                 true, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_top = new QWidget(this);
    m_top->setObjectName(QStringLiteral("fuzzyTop"));
    m_top->setAttribute(Qt::WA_StyledBackground);
    auto* editRow = new QHBoxLayout(m_top);
    editRow->setContentsMargins(10, 8, 10, 8);
    editRow->setSpacing(6);
    m_edit = new QLineEdit(m_top);
    m_edit->installEventFilter(this);
    // A little larger than the list. Relative, not "11pt" in the style:
    // macOS counts 72 points to the inch, where 11pt is smaller than its 13pt.
    QFont editFont = font();
    if (editFont.pointSizeF() > 0)
        editFont = sized(editFont, TextSize::Larger);
    else
        editFont.setPixelSize(qRound(editFont.pixelSize() * 1.1));
    m_edit->setFont(editFont);
    m_mode = new QToolButton(m_top);
    m_mode->setObjectName(QStringLiteral("mode"));
    m_mode->setFocusPolicy(Qt::NoFocus);
    m_mode->setCursor(Qt::PointingHandCursor);
    m_mode->setToolTip(tr("Tab switches between keys and searching by name"));
    QFont mf = m_mode->font();
    mf.setWeight(QFont::Bold);
    mf.setCapitalization(QFont::AllUppercase);
    m_mode->setFont(mf);
    m_mode->hide();
    // As wide as its wider word, so the field doesn't move when it switches.
    const QFontMetrics mfm(m_mode->font());
    m_mode->setMinimumWidth(qMax(mfm.horizontalAdvance(tr("Key").toUpper()), mfm.horizontalAdvance(tr("Search").toUpper())) + 24);
    connect(m_mode, &QToolButton::clicked, this, [this] { setSearching(m_mode->text() != tr("Search")); });
    editRow->addWidget(m_mode);
    editRow->addWidget(m_edit, 1);
    layout->addWidget(m_top);
    m_model = new PopupModel(this);
    m_list = new QListView(this);
    m_list->setModel(m_model);
    m_list->setItemDelegate(new PopupDelegate(m_list));
    m_list->setMouseTracking(true);
    m_list->viewport()->setAttribute(Qt::WA_Hover);  // rows light up under the mouse
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setUniformItemSizes(false);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* emptyLayout = new QVBoxLayout(m_list->viewport());
    emptyLayout->setContentsMargins(12, 8, 12, 8);
    m_empty = new QLabel(tr("No matches"), m_list->viewport());
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    setThemeStyle(m_empty, QStringLiteral("color: @dimText;"));
    m_empty->hide();
    emptyLayout->addWidget(m_empty, 1, Qt::AlignCenter);
    layout->addWidget(m_list, 1);
    m_footer = new KeyHintBar(this);
    m_footer->setObjectName(QStringLiteral("fuzzyFooter"));
    m_footer->hide();
    layout->addWidget(m_footer);

    connect(m_edit, &QLineEdit::textChanged, this, &FuzzyPopup::refilter);
    connect(m_list, &QListView::clicked, this, [this](const QModelIndex& i) {
        m_list->setCurrentIndex(i);
        activate();
    });
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QListView::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex i = m_list->indexAt(pos);
        const PopupItem* it = m_model->item(i.row());
        if (!it || it->menu.isEmpty())
            return;
        m_list->setCurrentIndex(i);
        QMenu menu(this);
        for (const auto& [text, run] : it->menu)
            connect(menu.addAction(text), &QAction::triggered, this, [this, run] {
                close();
                run();
            });
        menu.exec(m_list->viewport()->mapToGlobal(pos));
        if (isVisible())
            m_edit->setFocus();
    });
    hide();
    window->installEventFilter(this);
}

void FuzzyPopup::close()
{
    if (m_returnFocus)
        m_returnFocus->setFocus();
    hide();
    m_anchor = nullptr;
    m_over = false;
}

void FuzzyPopup::open(const QString& placeholder, const QList<PopupItem>& items, const QString& footer)
{
    if (!isVisible())
        m_returnFocus = QApplication::focusWidget();
    m_items = items;
    m_searchChosen = false;
    m_mode->setVisible(std::any_of(m_items.cbegin(), m_items.cend(), [](const PopupItem& it) { return !it.chord.isEmpty(); }));
    m_placeholder = placeholder;
    m_edit->setPlaceholderText(placeholder);
    m_footer->setText(footer);
    m_footer->setVisible(!footer.isEmpty());
    m_edit->clear();
    refilter();
    place();
    show();
    raise();
    m_edit->setFocus();
}

void FuzzyPopup::setQuery(const QString& text)
{
    m_edit->setText(text);  // refilters
}

void FuzzyPopup::selectRow(int row)
{
    if (row >= 0 && row < m_model->rowCount())
        m_list->setCurrentIndex(m_model->index(row));
}

void FuzzyPopup::openUnder(QWidget* anchor, const QString& placeholder, const QList<PopupItem>& items,
                           const QString& footer)
{
    m_anchor = anchor;
    m_over = false;
    open(placeholder, items, footer);
}

void FuzzyPopup::openOver(QWidget* field, const QString& placeholder, const QList<PopupItem>& items,
                          const QString& footer)
{
    m_anchor = field;
    m_over = true;
    open(placeholder, items, footer);
}

void FuzzyPopup::setItems(const QList<PopupItem>& items)
{
    const int row = m_list->currentIndex().row();
    m_items = items;
    refilter();
    if (row >= 0 && m_model->rowCount() > 0)
        m_list->setCurrentIndex(m_model->index(qMin(row, m_model->rowCount() - 1)));
}

const PopupItem* FuzzyPopup::currentItem() const
{
    return m_model->item(m_list->currentIndex().row());
}

QString FuzzyPopup::query() const
{
    return m_edit->text();
}

void FuzzyPopup::refilter()
{
    const QString q = m_edit->text().trimmed();
    m_shown = m_items;
    // Typing keys: the rows whose keys start with it, the exact one first
    // (Enter takes it); a complete key no other one continues runs at once.
    const QString typedKeys = m_edit->text();
    bool searching = m_searchChosen;
    if (!typedKeys.isEmpty() && !m_searchChosen) {
        QList<PopupModel::Row> keyed;
        int exact = -1;
        for (int i = 0; i < m_shown.size(); ++i) {
            if (m_shown[i].chord.isEmpty() || !m_shown[i].chord.startsWith(typedKeys))
                continue;
            if (m_shown[i].chord == typedKeys)
                exact = int(keyed.size());
            keyed.append(PopupModel::Row{i, {}, {}});
        }
        if (!keyed.isEmpty()) {
            if (exact > 0)
                keyed.move(exact, 0);
            m_model->set(&m_shown, keyed);
            m_empty->hide();
            m_list->setCurrentIndex(m_model->index(0));
            place();
            if (keyed.size() == 1 && exact >= 0)
                QTimer::singleShot(0, this, [this] {
                    if (isVisible())
                        activate();
                });
            m_mode->setText(tr("Key"));
            m_edit->setPlaceholderText(m_placeholder);
            return;
        }
        searching = true;  // no key starts like this: a name, then
    }
    m_mode->setText(searching ? tr("Search") : tr("Key"));
    if (m_mode->isVisible())
        m_edit->setPlaceholderText(searching ? tr("Search by name or path") : m_placeholder);
    std::optional<PopupItem> typed = queryItem && !q.isEmpty() ? queryItem(q) : std::nullopt;
    QList<PopupModel::Row> rows;
    QList<int> scores;
    if (typed)
        m_shown.prepend(*typed);
    for (int i = typed ? 1 : 0; i < m_shown.size(); ++i) {
        const PopupItem& it = m_shown[i];
        QList<int> pos;
        int s = 0;
        if (!q.isEmpty()) {
            s = fuzzyScore(q, it.matchSubtitle ? it.subtitle : it.title, &pos);
            if (s < 0)
                continue;
        }
        rows.append({i, pos, {}});
        scores.append(s + it.bonus);
    }
    if (!q.isEmpty()) {
        QList<int> order(rows.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return scores[a] > scores[b]; });
        QList<PopupModel::Row> sorted;
        for (int i : order)
            sorted.append(rows[i]);
        rows = sorted;
    }
    if (typed && typed->bonus < 0)
        rows.append(PopupModel::Row{0, {}, {}});  // a fallback: after the matches
    else if (typed)
        rows.prepend({0, {}, {}});
    if (rows.size() > kMaxRows)
        rows.resize(kMaxRows);
    if (q.isEmpty()) {  // section headers only make sense in the unsorted list
        QString last;
        for (PopupModel::Row& r : rows) {
            const QString& sec = m_shown[r.item].section;
            if (!sec.isEmpty() && sec != last)
                r.header = sec;
            last = sec;
        }
    }
    m_model->set(&m_shown, rows);
    m_empty->setVisible(m_model->rowCount() == 0);
    if (m_model->rowCount() > 0)
        m_list->setCurrentIndex(m_model->index(0));
    place();
}

void FuzzyPopup::setSearching(bool on)
{
    m_searchChosen = on;
    m_edit->setFocus();
    refilter();
}

void FuzzyPopup::place()
{
    QWidget* w = parentWidget();
    const int width = qMin(680, w->width() - 40);
    int listHeight = 0;
    QStyleOptionViewItem opt;
    opt.initFrom(m_list);
    for (int r = 0; r < qMin(kVisibleRows, m_model->rowCount()); ++r)
        listHeight += m_list->itemDelegate()->sizeHint(opt, m_model->index(r)).height();
    m_edit->setMinimumHeight(0);
    m_edit->setMaximumHeight(QWIDGETSIZE_MAX);
    if (m_anchor && m_over) {  // the field opens up: ours exactly where it is, as tall and as wide
        const QRect field(m_anchor->mapTo(w, QPoint(0, 0)), m_anchor->size());
        m_edit->setFixedHeight(field.height());
        m_list->setFixedHeight(qBound(40, listHeight, qMax(120, w->height() - field.bottom() - 110)));
        // Room above the field may be less than the usual margin.
        m_top->layout()->setContentsMargins(10, qBound(0, field.y() - 2, 8), 10, 8);
        // Measured, not assumed: borders and margins put our field where it lands.
        resize(field.width() + 24, height());
        layout()->activate();
        const QRect ours(m_edit->mapTo(this, QPoint(0, 0)), m_edit->size());
        const int wide = QWidget::width() + field.width() - ours.width();
        setGeometry(field.x() - ours.x(), field.y() - ours.y(), wide, sizeHint().height());
        return;
    }
    m_top->layout()->setContentsMargins(10, 8, 10, 8);
    if (m_anchor) {  // a drop-down under the field: a handful of rows, the rest scroll
        QPoint at = m_anchor->mapTo(w, QPoint(0, m_anchor->height() + 4));
        const int top = m_anchor->mapTo(w, QPoint(0, 0)).y() - 4;
        const bool above = w->height() - at.y() < top;  // near the bottom (the selection bar): open upwards
        const int maxList = (above ? top : w->height() - at.y()) - 110;
        m_list->setFixedHeight(qBound(40, listHeight, qMax(120, maxList)));
        adjustSize();
        const int dw = qMin(480, w->width() - 20);
        const int h = sizeHint().height();
        if (above)
            at.setY(qMax(4, top - h));
        setGeometry(qBound(10, at.x() - 6, w->width() - dw - 10), at.y(), dw, h);
        return;
    }
    const int topY = qMin(72, w->height() / 8);
    m_list->setFixedHeight(qBound(40, listHeight, qMax(120, w->height() - topY - 110)));
    adjustSize();
    setGeometry((w->width() - width) / 2, topY, width, sizeHint().height());
}

void FuzzyPopup::activate()
{
    const PopupItem* it = currentItem();
    auto run = it ? it->run : std::function<void()>{};
    close();
    if (run)
        run();
}

bool FuzzyPopup::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == parentWidget()) {
        if (e->type() == QEvent::Resize && isVisible())
            place();
        return false;
    }
    if (obj != m_edit)
        return false;
    if (e->type() == QEvent::FocusOut) {
        if (!m_list->underMouse()) {
            hide();
            m_anchor = nullptr;
            m_over = false;
        }
        return false;
    }
    if (e->type() == QEvent::ShortcutOverride) {
        // Ctrl+keys belong to the popup while it's open, not to window shortcuts.
        // So do Enter and Tab with any modifier (Shift+Enter: start right away).
        const auto* ke = static_cast<QKeyEvent*>(e);
        if ((ke->modifiers() & Qt::ControlModifier) || ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter
            || ke->key() == Qt::Key_Tab) {
            e->accept();
            return true;
        }
        return false;
    }
    if (e->type() != QEvent::KeyPress)
        return false;
    auto* ke = static_cast<QKeyEvent*>(e);
    if (keyHandler && keyHandler(ke, currentItem()))
        return true;
    const int rows = m_model->rowCount();
    auto move = [&](int delta) {
        if (rows == 0)
            return;
        const int r = std::clamp(m_list->currentIndex().row() + delta, 0, rows - 1);
        m_list->setCurrentIndex(m_model->index(r));
    };
    const bool ctrl = ke->modifiers() & Qt::ControlModifier;
    switch (ke->key()) {
    case Qt::Key_Escape:
        close();
        return true;
    case Qt::Key_Tab:
        if (m_mode->isVisible()) {
            setSearching(m_mode->text() != tr("Search"));
            return true;
        }
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        activate();
        return true;
    case Qt::Key_Down:
        move(1);
        return true;
    case Qt::Key_Up:
        move(-1);
        return true;
    case Qt::Key_PageDown:
        move(kVisibleRows - 1);
        return true;
    case Qt::Key_PageUp:
        move(-(kVisibleRows - 1));
        return true;
    case Qt::Key_N:
    case Qt::Key_J:
        if (ctrl) {
            move(1);
            return true;
        }
        break;
    case Qt::Key_K:
        if (ctrl) {
            move(-1);
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

}  // namespace tandem
