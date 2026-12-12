#include "ui/KeyChordPopup.h"

#include "core/FolderHistory.h"
#include "core/Util.h"
#include "ui/IconCache.h"
#include "ui/KeyButton.h"
#include "ui/Keymap.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QDir>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QMouseEvent>
#include <QVBoxLayout>

namespace tandem {

KeyChordPopup::KeyChordPopup(QWidget* window) : QFrame(window)
{
    setFocusPolicy(Qt::StrongFocus);
    makeFloating(this, QStringLiteral("chordPopup"), QStringLiteral(
        "#chordHead { background: @header; border-bottom: 1px solid @border; }"
        "#chordBody { background: @base; }"
        "QLabel { color: @text; }"
        "QLabel#dim { color: @dimText; }"
        "#chordFooter { background: @window; border-top: 1px solid @border; }"
        "QLabel#cap { color: @text; background: @header; border: 2px solid @control; border-radius: 0;"
        "  padding: 2px 8px; font-weight: 700; }"
        "QLabel#capTyped { color: @accentText; background: @accent; border: 2px solid @accent; border-radius: 0;"
        "  padding: 2px 8px; font-weight: 700; }"
        "QLabel#keyField { background: @base; border: 2px solid @accent; border-radius: 0; padding: 6px 10px; }"
        "QListView { background: @base; border: none; border-top: 1px solid @border; outline: none; }"),
                 true, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* head = new QWidget(this);
    head->setObjectName(QStringLiteral("chordHead"));
    head->setAttribute(Qt::WA_StyledBackground);
    auto* hl = new QVBoxLayout(head);
    hl->setContentsMargins(14, 10, 14, 9);
    hl->setSpacing(8);
    m_title = new QLabel(head);
    QFont f = sized(m_title->font(), TextSize::Small);
    f.setWeight(QFont::Bold);
    f.setCapitalization(QFont::AllUppercase);
    f.setLetterSpacing(QFont::PercentageSpacing, 106);
    m_title->setFont(f);
    hl->addWidget(m_title);
    m_field = new QLabel(head);
    m_field->setObjectName(QStringLiteral("keyField"));
    m_field->setTextFormat(Qt::RichText);
    QFont ff = m_field->font();  // a little larger, like the palette's input
    if (ff.pointSizeF() > 0)
        ff = sized(ff, TextSize::Larger);
    m_field->setFont(ff);
    hl->addWidget(m_field);
    layout->addWidget(head);

    m_model = new PopupModel(this);
    m_list = new QListView(this);
    m_list->setModel(m_model);
    m_list->setItemDelegate(new PopupDelegate(m_list));
    m_list->setMouseTracking(true);
    m_list->viewport()->setAttribute(Qt::WA_Hover);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(m_list);

    m_grid = new QWidget(this);
    m_grid->setObjectName(QStringLiteral("chordBody"));
    m_grid->setAttribute(Qt::WA_StyledBackground);
    m_gridLayout = new QGridLayout(m_grid);
    m_gridLayout->setContentsMargins(14, 10, 14, 10);
    m_gridLayout->setHorizontalSpacing(10);
    m_gridLayout->setVerticalSpacing(7);
    for (int c = 0; c < 6; ++c)
        m_gridLayout->setColumnStretch(c, c % 2 ? 1 : 0);  // key caps tight, paths take the room
    layout->addWidget(m_grid);

    m_hint = new KeyHintBar(this);
    m_hint->setObjectName(QStringLiteral("chordFooter"));
    layout->addWidget(m_hint);
    hide();
    if (window)
        window->installEventFilter(this);
}

void KeyChordPopup::close()
{
    if (m_returnFocus)
        m_returnFocus->setFocus();
    hide();
}

void KeyChordPopup::openAssign(const QString& path, QWidget* anchor)
{
    m_anchor = anchor && anchor->isVisible() ? anchor : nullptr;
    if (!isVisible())
        m_returnFocus = QApplication::focusWidget();
    m_mode = Mode::Assign;
    m_assignPath = path;
    m_typed = FolderHistory::instance().bookmarkKey(path);
    show();
    raise();
    setFocus();
    refresh();
}

void KeyChordPopup::openChoices(const Choices& choices)
{
    if (!isVisible())
        m_returnFocus = QApplication::focusWidget();
    m_mode = Mode::Choices;
    m_choices = choices;
    m_typed.clear();
    show();
    raise();
    setFocus();
    refresh();
}

int KeyChordPopup::digitOf(const QKeyEvent* e)
{
    if (e->key() >= Qt::Key_1 && e->key() <= Qt::Key_9)
        return e->key() - Qt::Key_0;
#ifdef Q_OS_MACOS
    static constexpr quint32 kMac[] = {0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19};  // kVK_ANSI_1…9
    for (int i = 0; i < 9; ++i)
        if (e->nativeVirtualKey() == kMac[i])
            return i + 1;
#else
    const quint32 code = e->nativeScanCode();  // evdev code + 8, on X11 and Wayland
    if (code >= 10 && code <= 18)
        return int(code) - 9;
#endif
    return 0;
}

void KeyChordPopup::pickChoice(int number, bool shift)
{
    for (const Choice& c : std::as_const(m_choices.items)) {
        if (c.number != number)
            continue;
        if (!c.unavailable.isEmpty()) {
            emit message(c.unavailable, true);
            return;
        }
        const auto pick = m_choices.pick;
        close();
        if (pick)
            pick(number, shift);
        return;
    }
}

bool KeyChordPopup::event(QEvent* e)
{
    // While open, every key belongs to the popup (no window shortcuts).
    if (e->type() == QEvent::ShortcutOverride) {
        e->accept();
        return true;
    }
    // Tab takes the first free key the hint offers (instead of moving the focus).
    if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Tab && m_mode == Mode::Assign) {
        if (!m_free.isEmpty()) {
            m_typed = m_free.first();
            refresh();
        }
        return true;
    }
    return QFrame::event(e);
}

void KeyChordPopup::focusOutEvent(QFocusEvent* e)
{
    QFrame::focusOutEvent(e);
    hide();
}

void KeyChordPopup::type(const QString& keys)
{
    m_typed += keys;
    refresh();
}

void KeyChordPopup::keyPressEvent(QKeyEvent* e)
{
    const QString text = e->text();
    if (m_mode == Mode::Choices) {
        const Qt::KeyboardModifiers mods = e->modifiers() & ~(Qt::KeypadModifier | Qt::ShiftModifier);
        const bool shift = e->modifiers() & Qt::ShiftModifier;
        if (e->key() == Qt::Key_Escape) {
            close();
        } else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && m_choices.enterPicks) {
            pickChoice(m_choices.enterPicks, shift);
        } else if (e->key() == Qt::Key_Space && m_choices.space && !mods) {
            const auto space = m_choices.space;
            close();
            space();
        } else if (const int n = digitOf(e); n && !mods) {
            pickChoice(n, shift);
        }
        return;
    }
    switch (e->key()) {
    case Qt::Key_Escape:
        close();
        return;
    case Qt::Key_Backspace:
        m_typed.chop(1);
        refresh();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        FolderHistory::instance().setBookmark(m_assignPath, m_typed);
        emit message(m_typed.isEmpty() ? tr("Bookmarked %1").arg(m_assignPath)
                                       : tr("Bookmarked %1 as “%2”").arg(m_assignPath, m_typed),
                     false);
        close();
        return;
    case Qt::Key_Delete:
        FolderHistory::instance().setPinned(m_assignPath, false);
        emit message(tr("Removed bookmark for %1").arg(m_assignPath), false);
        close();
        return;
    default:
        break;
    }
    if (!text.isEmpty() && text.at(0).isPrint() && text != QLatin1String(" "))
        type(text);
}

void KeyChordPopup::refresh()
{
    while (QLayoutItem* item = m_gridLayout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    const bool assign = m_mode == Mode::Assign;
    m_field->setVisible(assign);
    m_list->setVisible(assign);
    m_grid->setVisible(!assign);
    if (!assign) {
        refreshChoices();
        return;
    }
    const auto all = FolderHistory::instance().bookmarks();
    {
        const QString owner = m_typed.isEmpty() ? QString() : FolderHistory::instance().pathForKey(m_typed);
        m_title->setText(tr("Bookmark key for %1").arg(m_assignPath));
        const Theme& t = theme();
        m_field->setText(m_typed.isEmpty()
                             ? QStringLiteral("<span style='color:%1'>%2</span>").arg(t.dimText.name(), tr("Type a key").toHtmlEscaped())
                             : QStringLiteral("<span style='color:%1'>%2</span><span style='color:%3'>▏</span>")
                                   .arg(t.text.name(), m_typed.toHtmlEscaped(), t.accent.name()));
        QStringList used;
        for (const auto& b : all)
            if (b.path != m_assignPath)
                used << b.key;
        m_free = FolderHistory::suggestKeys(m_assignPath, used + Keymap::instance().keysAfterBookmarkPrefix());
        const QString free = m_free.isEmpty() ? QString()
                                              : tr("free: %1   ·   Tab: %2   ·   ").arg(m_free.join(QStringLiteral(", ")), m_free.first());
        m_hint->setText(!owner.isEmpty() && owner != m_assignPath
                            ? tr("“%1” moves here from %2   ·   %3Enter: save   ·   Esc: cancel")
                                  .arg(m_typed, baseName(owner).isEmpty() ? owner : baseName(owner), free)
                            : tr("Type a key or chain (e.g. cp)   ·   %1Enter: save   ·   Del: remove   ·   Esc: cancel").arg(free));
    }
    // The other bookmarks, as Ctrl+D lists them: all of them, or those whose
    // keys clash with what's typed (the same, or one the start of the other).
    m_rows.clear();
    QList<PopupModel::Row> rows;
    for (const auto& b : all) {
        if (b.path == m_assignPath || !(b.key.startsWith(m_typed) || m_typed.startsWith(b.key)))
            continue;
        PopupItem it;
        it.icon = IconCache::themed(b.path.contains(QLatin1String("://")) ? "folder-remote" : "folder", "folder");
        it.title = baseName(b.path).isEmpty() ? b.path : baseName(b.path);
        it.subtitle = it.title == b.path ? QString() : b.path;
        it.hint = b.key;
        rows.append(PopupModel::Row{int(m_rows.size()), {}, {}});
        m_rows << it;
    }
    m_model->set(&m_rows, rows);
    m_list->setVisible(!rows.isEmpty());
    place();
}

void KeyChordPopup::refreshChoices()
{
    m_title->setText(m_choices.title);
    m_hint->setText(m_choices.hint);
    int row = 0;
    for (const Choice& c : std::as_const(m_choices.items)) {
        auto* cap = new QLabel(QString::number(c.number), m_grid);
        cap->setObjectName(c.number == m_choices.enterPicks ? QStringLiteral("capTyped") : QStringLiteral("cap"));
        auto* text = new QLabel(c.text, m_grid);
        text->setTextFormat(Qt::PlainText);
        text->setObjectName(c.unavailable.isEmpty() ? QString() : QStringLiteral("dim"));
        for (QLabel* w : {cap, text}) {
            w->setProperty("choiceNumber", c.number);
            w->setCursor(Qt::PointingHandCursor);
            w->installEventFilter(this);
            w->show();
        }
        m_gridLayout->addWidget(cap, row, 0, Qt::AlignLeft);
        m_gridLayout->addWidget(text, row, 1, 1, 5);
        ++row;
    }
    place();
}

bool KeyChordPopup::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == parentWidget()) {
        if (e->type() == QEvent::Resize && isVisible())
            place();
        return false;
    }
    if (m_mode == Mode::Choices && e->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(e);
        if (me->button() == Qt::LeftButton) {
            const int n = obj->property("choiceNumber").toInt();
            if (n > 0) {
                pickChoice(n, me->modifiers() & Qt::ShiftModifier);
                return true;
            }
        }
    }
    return QFrame::eventFilter(obj, e);
}

void KeyChordPopup::place()
{
    QWidget* w = parentWidget();
    const double s = interfaceScale();
    if (m_mode == Mode::Assign) {  // where and as wide as Ctrl+D's list; a dozen rows, the rest scroll
        QStyleOptionViewItem opt;
        opt.initFrom(m_list);
        int listHeight = 0;
        for (int r = 0; r < qMin(11, m_model->rowCount()); ++r)
            listHeight += m_list->itemDelegate()->sizeHint(opt, m_model->index(r)).height();
        m_list->setFixedHeight(listHeight + 4);
        if (m_anchor) {  // under the star, its right edge at the star's
            const int width = qMin(qRound(520 * s), w->width() - 20);
            setFixedWidth(width);
            layout()->activate();
            adjustSize();
            const QPoint at = m_anchor->mapTo(w, QPoint(m_anchor->width(), m_anchor->height() + 4));
            move(qBound(10, at.x() - width, w->width() - width - 10), at.y());
            return;
        }
        const int width = qMin(qRound(680 * s), w->width() - 40);
        setFixedWidth(width);
        layout()->activate();
        adjustSize();
        move((w->width() - width) / 2, qMin(72, w->height() / 8));
        return;
    }
    const int width = qMin(qRound(860 * s), w->width() - 40);
    setFixedWidth(width);
    // The grid was just refilled: let it measure the new rows before the
    // popup takes its height, or the rows are squeezed and cut off.
    m_gridLayout->activate();
    layout()->activate();
    adjustSize();
    const int bottomGap = qRound(64 * s);
    move((w->width() - width) / 2, qMax(10, w->height() - height() - bottomGap));
}

}  // namespace tandem
