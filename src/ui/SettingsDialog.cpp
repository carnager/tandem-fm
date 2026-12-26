#include "ui/SettingsDialog.h"

#include "core/DesktopApps.h"
#include "core/TomlSettings.h"
#include "core/Util.h"
#include "core/Workspaces.h"
#include "ui/CardList.h"
#include "ui/DialogSize.h"
#include "ui/FileColors.h"
#include "ui/FileModel.h"
#include "ui/FileView.h"
#include "ui/FontPicker.h"
#include "ui/IconCache.h"
#include "ui/Keymap.h"
#include "ui/MainWindow.h"
#include "ui/OpenUrl.h"
#include "ui/Panel.h"
#include "ui/Portal.h"
#include "ui/Theme.h"
#include "ui/viewer/MediaControls.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace tandem {

// ------------------------------------------------------------ key bindings

namespace {

constexpr int kKeyModifiedRole = Qt::UserRole + 2;

QList<QKeySequence> defaultKeys(QAction* a)
{
    return a->property("defaultKeys").value<QList<QKeySequence>>();
}

QString keysText(const QList<QKeySequence>& keys)
{
    QStringList out;
    for (const QKeySequence& k : keys)
        if (!k.isEmpty())
            out << k.toString(QKeySequence::NativeText);
    return out.join(QStringLiteral(", "));
}

}  // namespace

QStringList applyKeyBindings(const QList<QAction*>& actions)
{
    QStringList problems;
    for (QAction* a : actions) {
        const QString id = a->property("commandId").toString();
        if (id.isEmpty())
            continue;
        const std::optional<QStringList> set = Keymap::instance().commandKeys(id);
        if (!set) {  // not in keys.toml (any more): the default
            a->setShortcuts(defaultKeys(a));
            continue;
        }
        QList<QKeySequence> keys;
        for (const QString& k : *set) {
            const QKeySequence seq = QKeySequence::fromString(k, QKeySequence::PortableText);
            if (seq.isEmpty() || seq[0].key() == Qt::Key_unknown)
                problems << QStringLiteral("%1 = \"%2\"").arg(id, k);
            else
                keys << seq;
        }
        a->setShortcuts(keys);
    }
    return problems;
}

void saveKeyBinding(QAction* a)
{
    const QString id = a->property("commandId").toString();
    if (id.isEmpty())
        return;
    if (a->shortcuts() == defaultKeys(a)) {
        Keymap::instance().setCommandKeys(id, std::nullopt);
        return;
    }
    QStringList keys;
    for (const QKeySequence& k : a->shortcuts())
        keys << k.toString(QKeySequence::PortableText);
    Keymap::instance().setCommandKeys(id, keys);
}

// ------------------------------------------------------------------ dialog

namespace {

// Keeps a widget's relative font in sync when the user changes font or
// interface size live inside Settings.
void trackSizedFont(QWidget* w, TextSize size, QFont::Weight weight = QFont::Normal, int letterSpacing = 0)
{
    auto apply = [w, size, weight, letterSpacing] {
        QFont f = sized(QApplication::font(), size);
        f.setWeight(weight);
        if (letterSpacing > 0)
            f.setLetterSpacing(QFont::PercentageSpacing, letterSpacing);
        w->setFont(f);
    };
    apply();
    QObject::connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, w, apply);
}

QLabel* pageHeading(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    trackSizedFont(l, TextSize::Heading, QFont::DemiBold);
    return l;
}

QLabel* groupHeading(const QString& text, QWidget* parent)
{
    QLabel* l = sectionLabel(text, parent);
    trackSizedFont(l, TextSize::Small, QFont::Bold, 108);
    return l;
}

QLabel* hint(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    trackSizedFont(l, TextSize::Small);
    setThemeStyle(l, QStringLiteral("color: @dimText;"));
    return l;
}

QLabel* fieldTitle(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    auto apply = [l] {
        QFont f = QApplication::font();
        f.setWeight(QFont::DemiBold);
        l->setFont(f);
    };
    apply();
    QObject::connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, l, apply);
    return l;
}

QFrame* hDivider(QWidget* parent)
{
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("divider"));
    line->setFixedHeight(1);
    return line;
}

// A miniature 3-colour palette badge for the Theme dropdown.
QIcon themeSwatch(const QColor& window, const QColor& base, const QColor& accent)
{
    constexpr qreal dpr = 2.0;
    constexpr int w = 22, h = 14;
    QPixmap pm(int(w * dpr), int(h * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(0.5, 0.5, w - 1.0, h - 1.0);
    QPainterPath clip;
    clip.addRoundedRect(r, 3.5, 3.5);
    p.setClipPath(clip);
    p.fillRect(QRectF(0, 0, w * 0.45, h), window);
    p.fillRect(QRectF(w * 0.45, 0, w * 0.55, h), base);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(QPointF(w - 5.5, h / 2.0), 3.0, 3.0);
    p.setClipping(false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(128, 128, 128, 110), 1.0));
    p.drawRoundedRect(r, 3.5, 3.5);
    return QIcon(pm);
}

// Clean rows for the Workspaces list (only column 0 can be edited).
class WorkspaceDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        return idx.column() == 0 ? QStyledItemDelegate::createEditor(parent, opt, idx) : nullptr;
    }

    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const override
    {
        return {opt.rect.width(), qMax(30, opt.fontMetrics.height() + 12)};
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        const Theme& t = theme();
        p->save();
        QColor bg = (idx.row() % 2 == 1) ? t.altBase : t.base;
        if (opt.state & QStyle::State_Selected)
            bg = t.headerActive;
        else if (opt.state & QStyle::State_MouseOver)
            bg = t.hover();
        p->fillRect(opt.rect, bg);
        const QRect r = opt.rect.adjusted(10, 0, -10, 0);
        p->setFont(opt.font);
        p->setPen(idx.column() == 0 ? t.text : t.dimText);
        p->drawText(r, Qt::AlignLeft | Qt::AlignVCenter,
                    opt.fontMetrics.elidedText(idx.data(Qt::DisplayRole).toString(),
                                               idx.column() == 0 ? Qt::ElideRight : Qt::ElideMiddle, r.width()));
        p->restore();
    }
};

// Keys table: dimmed category prefix and Tandem key caps in the shortcut columns.
class KeyListDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const override
    {
        return {opt.rect.width(), qMax(30, opt.fontMetrics.height() + 12)};
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        const Theme& t = theme();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        QColor bg = (idx.row() % 2 == 1) ? t.altBase : t.base;
        if (opt.state & QStyle::State_Selected)
            bg = t.headerActive;
        else if (opt.state & QStyle::State_MouseOver)
            bg = t.hover();
        p->fillRect(opt.rect, bg);

        const QString text = idx.data(Qt::DisplayRole).toString();
        if (idx.column() == 0) {
            const QRect r = opt.rect.adjusted(10, 0, -8, 0);
            p->setFont(opt.font);
            const QString sep = QStringLiteral(" › ");
            const int at = text.indexOf(sep);
            if (at >= 0) {
                const QString cat = text.left(at + sep.size());
                const QString cmd = text.mid(at + sep.size());
                const int catW = opt.fontMetrics.horizontalAdvance(cat);
                if (catW < r.width() - 40) {
                    p->setPen(t.dimText);
                    p->drawText(QRect(r.left(), r.top(), catW, r.height()), Qt::AlignLeft | Qt::AlignVCenter, cat);
                    p->setPen(t.text);
                    const QRect cmdR(r.left() + catW, r.top(), r.width() - catW, r.height());
                    p->drawText(cmdR, Qt::AlignLeft | Qt::AlignVCenter,
                                opt.fontMetrics.elidedText(cmd, Qt::ElideRight, cmdR.width()));
                } else {
                    p->setPen(t.text);
                    p->drawText(r, Qt::AlignLeft | Qt::AlignVCenter,
                                opt.fontMetrics.elidedText(text, Qt::ElideRight, r.width()));
                }
            } else {
                p->setPen(t.text);
                p->drawText(r, Qt::AlignLeft | Qt::AlignVCenter,
                            opt.fontMetrics.elidedText(text, Qt::ElideRight, r.width()));
            }
            p->restore();
            return;
        }

        if (!text.isEmpty()) {
            const bool changed = idx.data(kKeyModifiedRole).toBool();
            QFont kf = sized(opt.font, TextSize::Badge);
            kf.setWeight(QFont::DemiBold);
            const QFontMetrics kfm(kf);
            const QRect r = opt.rect.adjusted(8, 0, -8, 0);
            const int capH = kfm.height() + 6;
            const int capY = r.top() + (r.height() - capH) / 2;
            int x = r.left();
            p->setFont(kf);
            const QStringList parts = text.split(QStringLiteral(", "), Qt::SkipEmptyParts);
            for (const QString& part : parts) {
                const int w = qMax(capH, kfm.horizontalAdvance(part) + 12);
                const int avail = r.right() - x;
                if (avail < 18)
                    break;
                const int drawW = qMin(w, avail);
                const QString label = drawW < w ? kfm.elidedText(part, Qt::ElideRight, drawW - 8) : part;
                const QRectF cap(x, capY, drawW, capH);
                if (changed) {
                    QColor fill = t.accent;
                    fill.setAlphaF(t.dark ? 0.22 : 0.14);
                    p->setPen(QPen(t.accent, 1));
                    p->setBrush(fill);
                    p->drawRoundedRect(cap.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
                    p->setPen(t.accent);
                    p->drawText(cap, Qt::AlignCenter, label);
                } else {
                    paintKeyCap(p, cap, label);
                }
                x += drawW + 5;
            }
        }
        p->restore();
    }
};

// A scrollable settings page with a page heading, uppercase sections and rows.
struct Page {
    QScrollArea* scroll;
    QVBoxLayout* rows;
    bool hasSection = false;

    Page(const QString& heading, QWidget* parent)
    {
        scroll = new QScrollArea(parent);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* inner = new QWidget(scroll);
        rows = new QVBoxLayout(inner);
        rows->setContentsMargins(4, 0, 14, 14);
        rows->setSpacing(6);
        rows->addWidget(pageHeading(heading, inner));
        scroll->setWidget(inner);
    }

    void section(const QString& name)
    {
        rows->addSpacing(hasSection ? 14 : 6);
        rows->addWidget(groupHeading(name, rows->parentWidget()));
        hasSection = true;
    }

    void add(const QString& name, QWidget* control, const QString& help = {}, bool indentHelp = false)
    {
        QWidget* parent = rows->parentWidget();
        if (!name.isEmpty()) {
            rows->addSpacing(6);
            rows->addWidget(fieldTitle(name, parent));
        } else {
            rows->addSpacing(4);
        }
        rows->addWidget(control);
        if (!help.isEmpty()) {
            QLabel* h = hint(help, parent);
            if (indentHelp)
                h->setContentsMargins(qRound(24 * interfaceScale()), 0, 0, 0);
            rows->addWidget(h);
        }
    }

    QWidget* finish()
    {
        rows->addStretch(1);
        return scroll;
    }
};

// One choice out of a few, as a connected row of rounded toggles.
QWidget* segments(QWidget* parent, const QList<QPair<QString, QString>>& choices, const QString& current,
                  std::function<void(const QString&)> chosen)
{
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(0);
    auto* group = new QButtonGroup(w);
    for (int i = 0; i < choices.size(); ++i) {
        const auto& [code, label] = choices[i];
        auto* b = new QToolButton(w);
        b->setObjectName(QStringLiteral("segment"));
        if (choices.size() == 1)
            b->setProperty("edge", QStringLiteral("only"));
        else if (i == 0)
            b->setProperty("edge", QStringLiteral("first"));
        else if (i == choices.size() - 1)
            b->setProperty("edge", QStringLiteral("last"));
        else
            b->setProperty("edge", QStringLiteral("middle"));
        b->setText(label);
        b->setCheckable(true);
        b->setChecked(code == current);
        b->setCursor(Qt::PointingHandCursor);
        group->addButton(b);
        h->addWidget(b);
        QObject::connect(b, &QToolButton::clicked, w, [chosen, code] { chosen(code); });
    }
    h->addStretch(1);
    return w;
}

// F4's editor for a group of file types: the default app, an installed app
// that handles the type (saved as its .desktop id) or a command typed in.
QComboBox* editorBox(QWidget* parent, const QString& group)
{
    const QString key = DesktopApps::editorKey(group);
    const QString automatic = QObject::tr("The default app for the type");
    auto* box = new QComboBox(parent);
    box->setObjectName(QStringLiteral("editor-") + group);
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->addItem(automatic, QString());
    if (group == QLatin1String("text"))
        box->addItem(QObject::tr("Tandem (built-in)"), QStringLiteral("tandem"));
    for (const DesktopApp& app : DesktopApps::instance().appsFor({DesktopApps::groupMime(group)}))
        box->addItem(QIcon::fromTheme(app.icon), app.name, app.id);
    const QString current = QSettings().value(key).toString();
    const int at = current.isEmpty() ? 0 : box->findData(current);
    if (at >= 0)
        box->setCurrentIndex(at);
    else
        box->setEditText(current);
    auto save = [box, key] {
        const QString text = box->currentText().trimmed();
        const int i = box->findText(text);
        QSettings().setValue(key, i >= 0 ? box->itemData(i).toString() : text);  // an app by its id, else the command
    };
    QObject::connect(box, &QComboBox::activated, box, save);  // also the same entry again, after typing
    QObject::connect(box->lineEdit(), &QLineEdit::editingFinished, box, save);
    return box;
}

// An editable choice of installed programs ("" = automatic).
QComboBox* programBox(QWidget* parent, const QString& key, const QStringList& candidates, const QString& automatic)
{
    auto* box = new QComboBox(parent);
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->addItem(automatic, QString());
    for (const QString& c : candidates) {
        const QString program = c.section(QLatin1Char(' '), 0, 0);
        if (!QStandardPaths::findExecutable(program).isEmpty())
            box->addItem(c, c);
    }
    const QString current = QSettings().value(key).toString();
    if (current.isEmpty()) {
        box->setCurrentIndex(0);
    } else {
        const int at = box->findData(current);
        if (at >= 0)
            box->setCurrentIndex(at);
        else
            box->setEditText(current);
    }
    auto save = [box, key, automatic] {
        QString v = box->currentText().trimmed();
        if (v == automatic)
            v.clear();
        QSettings().setValue(key, v);
    };
    QObject::connect(box, &QComboBox::currentIndexChanged, box, save);
    QObject::connect(box->lineEdit(), &QLineEdit::editingFinished, box, save);
    return box;
}

void styleTable(QTreeWidget* tree)
{
    tree->setObjectName(QStringLiteral("settingsTable"));
    tree->setRootIsDecorated(false);
    tree->setUniformRowHeights(true);
    tree->setMouseTracking(true);
    tree->viewport()->setAttribute(Qt::WA_Hover);
    tree->setFrameShape(QFrame::StyledPanel);
    tree->header()->setHighlightSections(false);
    tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    trackSizedFont(tree->header(), TextSize::Small, QFont::DemiBold);
}

}  // namespace

SettingsDialog::SettingsDialog(MainWindow* window) : QDialog(window), m_window(window)
{
    setWindowTitle(tr("Settings"));
    resize(880, 620);
    rememberSize(this, QStringLiteral("settings"));
    setThemeStyle(this, QStringLiteral(
        "QListWidget#nav { background: transparent; border: none; outline: none; }"
        "QListWidget#nav::item { padding: 8px 12px; margin: 1px 0; border-radius: 6px; color: @text; }"
        "QListWidget#nav::item:hover:!selected { background: @hover; }"
        "QListWidget#nav::item:selected { background: @headerActive; color: @text; }"
        "QFrame#divider { background: @border; }"
        "QFrame#card { background: @base; border: 1px solid @border; border-radius: 8px; }"
        "QPushButton:focus { border-color: @accent; }"
        "QPushButton#fontBtn { background: @base; color: @text; border: 1px solid @control; border-radius: 6px;"
        "  padding: 5px 10px; text-align: left; }"
        "QPushButton#fontBtn:hover { border-color: @dimText; }"
        "QPushButton#fontBtn:focus { border-color: @accent; }"
        "QPushButton#fontBtn:pressed { background: @header; }"
        "QToolButton#segment { padding: 5px 15px; border: 1px solid @control; background: @base; color: @text; }"
        "QToolButton#segment:hover:!checked { background: @altBase; border-color: @dimText; }"
        "QToolButton#segment:focus { border-color: @accent; }"
        "QToolButton#segment:checked { background: @accent; color: @accentText; border-color: @accent; }"
        "QToolButton#segment[edge=\"only\"] { border-radius: 6px; }"
        "QToolButton#segment[edge=\"first\"] { border-top-left-radius: 6px; border-bottom-left-radius: 6px; }"
        "QToolButton#segment[edge=\"middle\"] { border-left: none; }"
        "QToolButton#segment[edge=\"last\"] { border-top-right-radius: 6px; border-bottom-right-radius: 6px;"
        "  border-left: none; }"
        "QToolButton#keyChip { background: @header; color: @text; border: 1px solid @control; border-radius: 5px;"
        "  padding: 3px 9px; font-weight: 600; }"
        "QToolButton#keyChip:hover, QToolButton#keyChip:focus { border-color: @error; color: @error; background: @base; }"
        "QTreeWidget#settingsTable { background: @base; border: 1px solid @border; border-radius: 8px; outline: none; }"
        "QTreeWidget#settingsTable QHeaderView { background: @header; border: none;"
        "  border-top-left-radius: 7px; border-top-right-radius: 7px; }"
        "QTreeWidget#settingsTable QHeaderView::section { background: transparent; color: @dimText; border: none;"
        "  border-bottom: 1px solid @border; padding: 6px 10px; }"
        "QLabel#statusError { color: @error; font-weight: 600; }"
        "QLabel#statusWarn { color: @mark; font-weight: 600; }"));

    auto* outer = dialogLayout(this);
    outer->setSpacing(12);
    auto* body = new QHBoxLayout;
    body->setSpacing(16);
    m_nav = new QListWidget(this);
    m_nav->setObjectName(QStringLiteral("nav"));
    m_nav->setMouseTracking(true);
    m_nav->viewport()->setAttribute(Qt::WA_Hover);
    m_nav->viewport()->setCursor(Qt::PointingHandCursor);
    const QList<QPair<QString, QString>> pages = {
        {tr("Appearance"), QStringLiteral("preferences-desktop-theme")},
        {tr("Behaviour"), QStringLiteral("preferences-system")},
        {tr("Startup"), QStringLiteral("go-home")},
        {tr("Tools"), QStringLiteral("applications-utilities")},
        {tr("Keys"), QStringLiteral("preferences-desktop-keyboard")},
        {tr("Plugins"), QStringLiteral("preferences-plugin")},
    };
    for (const auto& [name, icon] : pages)
        new QListWidgetItem(IconCache::themed(icon.toUtf8().constData(), "preferences-system"), name, m_nav);
    body->addWidget(m_nav);

    auto* divider = new QFrame(this);
    divider->setObjectName(QStringLiteral("divider"));
    divider->setFixedWidth(1);
    body->addWidget(divider);

    m_pages = new QStackedWidget(this);
    m_pages->addWidget(appearancePage());
    m_pages->addWidget(behaviourPage());
    m_pages->addWidget(startupPage());
    m_pages->addWidget(toolsPage());
    m_pages->addWidget(keysPage());
    m_pages->addWidget(pluginsPage());
    body->addWidget(m_pages, 1);
    outer->addLayout(body, 1);
    connect(m_nav, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);

    outer->addWidget(hDivider(this));
    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 2, 0, 0);
    buttons->addWidget(hint(tr("Changes apply right away."), this), 1);
    auto* close = new QPushButton(tr("Close"), this);
    close->setAutoDefault(false);
    close->setDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    outer->addLayout(buttons);

    updateMetrics();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &SettingsDialog::updateMetrics);
    m_nav->setCurrentRow(0);
}

void SettingsDialog::updateMetrics()
{
    const double s = interfaceScale();
    m_nav->setFixedWidth(qRound(184 * s));
    const int icon = qRound(18 * s);
    m_nav->setIconSize(QSize(icon, icon));
    if (m_keys) {
        m_keys->header()->resizeSection(1, qRound(205 * s));
        m_keys->header()->resizeSection(2, qRound(120 * s));
        m_keys->viewport()->update();
    }
    if (m_workspaces)
        m_workspaces->viewport()->update();
}

bool SettingsDialog::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == m_keyFilter && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        switch (ke->key()) {
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
            QApplication::sendEvent(m_keys, event);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (m_keys->currentItem() && m_keyEdit->isEnabled())
                m_keyEdit->setFocus();
            return true;
        default:
            break;
        }
    }
    return QDialog::eventFilter(obj, event);
}

QString SettingsDialog::withKey(const QString& text, const char* commandId) const
{
    const QString key = m_window->keyHint(QLatin1String(commandId), false);
    return key.isEmpty() ? text : QStringLiteral("%1 (%2)").arg(text, key);
}

void SettingsDialog::showPage(int index)
{
    m_nav->setCurrentRow(index);
}

// Theme: one for always, or one for light and one for dark following the
// desktop. Applied at once; own themes are JSON files in the themes folder.
QWidget* SettingsDialog::themeChooser()
{
    auto* box = new QWidget(this);
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(8);

    auto* topRow = new QHBoxLayout;
    topRow->setContentsMargins(0, 0, 0, 0);
    topRow->setSpacing(8);
    auto* main = new QComboBox(box);
    main->setObjectName(QStringLiteral("theme"));
    auto* copy = new QPushButton(tr("Copy to edit"), box);
    copy->setAutoDefault(false);
    copy->setToolTip(tr("Saves the current theme with all its colours as your own theme, to change in a text editor"));
    auto* folder = new QPushButton(tr("Open themes folder"), box);
    folder->setAutoDefault(false);
    topRow->addWidget(main, 1);
    topRow->addWidget(copy);
    topRow->addWidget(folder);
    v->addLayout(topRow);

    auto* pair = new QWidget(box);
    auto* ph = new QHBoxLayout(pair);
    ph->setContentsMargins(0, 0, 0, 0);
    ph->setSpacing(8);
    auto* light = new QComboBox(pair);
    auto* dark = new QComboBox(pair);
    ph->addWidget(new QLabel(tr("Light:"), pair));
    ph->addWidget(light, 1);
    ph->addSpacing(8);
    ph->addWidget(new QLabel(tr("Dark:"), pair));
    ph->addWidget(dark, 1);
    for (QComboBox* c : {main, light, dark}) {
        c->setIconSize(QSize(22, 14));
        c->setMaximumWidth(280);
    }
    pair->setMaximumWidth(560);

    auto fill = [main, light, dark] {
        const QSettings s;
        const QSignalBlocker b1(main), b2(light), b3(dark);
        main->clear();
        light->clear();
        dark->clear();
        main->addItem(themeSwatch(QColor(0x1f, 0x21, 0x26), QColor(0xff, 0xff, 0xff), QColor(0x6c, 0x9c, 0xff)),
                      tr("Like the desktop"), QStringLiteral("system"));
        for (const ThemeInfo& t : availableThemes()) {
            const QIcon sw = themeSwatch(t.window, t.base, t.accent);
            main->addItem(sw, t.name, t.id);
            (t.dark ? dark : light)->addItem(sw, t.name, t.id);
        }
        QString chosen = s.value(QStringLiteral("view/theme"), QStringLiteral("system")).toString();
        if (chosen == QLatin1String("dark") || chosen == QLatin1String("light"))
            chosen = QStringLiteral("tandem-") + chosen;
        main->setCurrentIndex(qMax(0, main->findData(chosen)));
        light->setCurrentIndex(qMax(0, light->findData(s.value(QStringLiteral("view/themeLight"), QStringLiteral("tandem-light")))));
        dark->setCurrentIndex(qMax(0, dark->findData(s.value(QStringLiteral("view/themeDark"), QStringLiteral("tandem-dark")))));
    };
    fill();
    pair->setVisible(main->currentIndex() == 0);
    auto apply = [] { applyTheme(*qApp); };
    connect(main, &QComboBox::currentIndexChanged, this, [main, pair, apply] {
        QSettings().setValue(QStringLiteral("view/theme"), main->currentData());
        pair->setVisible(main->currentIndex() == 0);
        apply();
    });
    connect(light, &QComboBox::currentIndexChanged, this, [light, apply] {
        QSettings().setValue(QStringLiteral("view/themeLight"), light->currentData());
        apply();
    });
    connect(dark, &QComboBox::currentIndexChanged, this, [dark, apply] {
        QSettings().setValue(QStringLiteral("view/themeDark"), dark->currentData());
        apply();
    });
    auto* themeError = new QLabel(box);
    themeError->setWordWrap(true);
    trackSizedFont(themeError, TextSize::Small);
    setThemeStyle(themeError, QStringLiteral("color: @error;"));
    themeError->hide();

    connect(folder, &QPushButton::clicked, this, [] {
        QDir().mkpath(themesFolder());
        openExternally(QUrl::fromLocalFile(themesFolder()));
    });
    connect(copy, &QPushButton::clicked, this, [this, main, fill, themeError] {
        Theme t = theme();
        t.name = tr("%1 (copy)").arg(t.name);
        QString id = theme().id + QStringLiteral("-copy");
        for (int i = 2; QFileInfo::exists(themesFolder() + QLatin1Char('/') + id + QStringLiteral(".json")); ++i)
            id = theme().id + QStringLiteral("-copy-%1").arg(i);
        QDir().mkpath(themesFolder());
        QFile f(themesFolder() + QLatin1Char('/') + id + QStringLiteral(".json"));
        if (!f.open(QIODevice::WriteOnly) || f.write(themeJson(t)) < 0) {
            themeError->setText(tr("Cannot write %1: %2").arg(f.fileName(), f.errorString()));
            themeError->show();
            return;
        }
        themeError->hide();
        f.close();
        fill();
        main->setCurrentIndex(main->findData(id));  // applies it
        openExternally(QUrl::fromLocalFile(f.fileName()));
    });

    v->addWidget(pair);
    v->addWidget(themeError);
    v->addWidget(hint(tr("Changes apply at once. Your own themes are JSON files in the themes folder; they are "
                         "reloaded as soon as you save them."),
                      box));
    return box;
}

QWidget* SettingsDialog::appearancePage()
{
    Page page(tr("Appearance"), this);
    QSettings s;

    page.section(tr("Theme & language"));
    page.add(tr("Theme"), themeChooser());

    auto* langAndIcons = new QWidget(this);
    auto* liForm = new QFormLayout(langAndIcons);
    liForm->setContentsMargins(0, 4, 0, 0);
    liForm->setHorizontalSpacing(14);
    liForm->setVerticalSpacing(8);
    liForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    auto* language = new QComboBox(langAndIcons);
    language->addItem(tr("Like the system"), QString());
    language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    language->addItem(QStringLiteral("Deutsch"), QStringLiteral("de"));
    language->setCurrentIndex(qMax(0, language->findData(s.value(QStringLiteral("view/language")).toString())));
    connect(language, &QComboBox::currentIndexChanged, this,
            [language] { QSettings().setValue(QStringLiteral("view/language"), language->currentData()); });
    language->setMaximumWidth(320);

    auto* icons = new QComboBox(langAndIcons);
    icons->addItem(tr("Like the desktop (%1)").arg(IconCache::systemTheme()), QString());
    for (const IconTheme& it : std::as_const(m_window->m_iconThemes))
        icons->addItem(it.name == it.id ? it.name : QStringLiteral("%1  (%2)").arg(it.name, it.id), it.id);
    icons->setCurrentIndex(qMax(0, icons->findData(s.value(QStringLiteral("view/iconTheme")).toString())));
    connect(icons, &QComboBox::currentIndexChanged, this,
            [this, icons] { m_window->setIconTheme(icons->currentData().toString()); });
    icons->setMaximumWidth(320);

    auto* langCol = new QWidget(langAndIcons);
    auto* langV = new QVBoxLayout(langCol);
    langV->setContentsMargins(0, 0, 0, 0);
    langV->setSpacing(3);
    langV->addWidget(language);
    langV->addWidget(hint(tr("Takes effect the next time Tandem starts."), langCol));
    auto* langLabel = new QLabel(tr("Language"), langAndIcons);
    auto* iconsLabel = new QLabel(tr("Icons"), langAndIcons);
    liForm->addRow(langLabel, langCol);
    liForm->addRow(iconsLabel, icons);
    page.add(QString(), langAndIcons);

    // Fonts & interface scale in a compact aligned form.
    page.section(tr("Fonts & size"));
    auto* fontFormBox = new QWidget(this);
    auto* fontForm = new QFormLayout(fontFormBox);
    fontForm->setContentsMargins(0, 4, 0, 0);
    fontForm->setHorizontalSpacing(14);
    fontForm->setVerticalSpacing(8);
    fontForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    auto fontRow = [this](const char* familyKey, const char* sizeKey, const QString& inherit, bool fixed) {
        auto* button = new QPushButton(this);
        button->setObjectName(QStringLiteral("fontBtn"));
        button->setProperty("fontKey", QLatin1String(familyKey));
        button->setAutoDefault(false);
        button->setCursor(Qt::PointingHandCursor);
        button->setMaximumWidth(320);
        auto show = [button, familyKey, sizeKey, inherit] {
            const QSettings st;
            const QString family = st.value(QLatin1String(familyKey)).toString();
            const int size = st.value(QLatin1String(sizeKey)).toInt();
            const QString sizeText = size ? tr("%1 pt").arg(size) : tr("default size");
            button->setText(QStringLiteral("%1  ·  %2").arg(family.isEmpty() ? inherit : family, sizeText));
            QFont f = family.isEmpty() ? QApplication::font() : QFont(family);
            f.setPointSizeF(QApplication::font().pointSizeF());
            button->setFont(f);
        };
        show();
        connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, button, show);
        connect(button, &QPushButton::clicked, this, [=, this] {
            const QSettings st;
            auto* picker = new FontPicker(st.value(QLatin1String(familyKey)).toString(),
                                          st.value(QLatin1String(sizeKey)).toInt(), fixed, inherit, this);
            connect(picker, &FontPicker::changed, this, [=](const QString& family, int size) {
                QSettings out;
                out.setValue(QLatin1String(familyKey), family);
                out.setValue(QLatin1String(sizeKey), size);
                applyTheme(*qApp);  // tried out at once
                show();
            });
            picker->popupBelow(button);
        });
        return button;
    };

    auto* scale = new QComboBox(fontFormBox);
    scale->setObjectName(QStringLiteral("interfaceScale"));
    for (int pct : {90, 100, 110, 125, 150, 175, 200})
        scale->addItem(QStringLiteral("%1 %").arg(pct), pct);
    scale->setCurrentIndex(qMax(0, scale->findData(s.value(QStringLiteral("view/interfaceScale"), 100).toInt())));
    connect(scale, &QComboBox::currentIndexChanged, this, [scale] {
        QSettings().setValue(QStringLiteral("view/interfaceScale"), scale->currentData());
        applyTheme(*qApp);
    });
    scale->setMaximumWidth(320);

    auto withHint = [](QWidget* control, const QString& help, QWidget* parent) {
        auto* wrap = new QWidget(parent);
        auto* vl = new QVBoxLayout(wrap);
        vl->setContentsMargins(0, 0, 0, 0);
        vl->setSpacing(3);
        vl->addWidget(control);
        vl->addWidget(hint(help, wrap));
        return wrap;
    };

    auto* scaleLabel = new QLabel(tr("Interface size"), fontFormBox);
    auto* uiFontLabel = new QLabel(tr("Font"), fontFormBox);
    auto* listFontLabel = new QLabel(tr("File list font"), fontFormBox);
    auto* monoFontLabel = new QLabel(tr("Fixed-width font"), fontFormBox);
    fontForm->addRow(scaleLabel,
                     withHint(scale, tr("Text and icons everywhere. Only the file lists: Ctrl+= and Ctrl+−."), fontFormBox));
    fontForm->addRow(uiFontLabel,
                     withHint(fontRow("view/fontFamily", "view/fontSize", tr("Like the desktop"), false),
                              tr("Menus, dialogs and everything else."), fontFormBox));
    fontForm->addRow(listFontLabel, fontRow("view/listFontFamily", "view/listFontSize", tr("Like the interface"), false));
    fontForm->addRow(monoFontLabel,
                     withHint(fontRow("view/monoFontFamily", "view/monoFontSize", tr("Like the desktop"), true),
                              tr("The viewer, hex view and rename templates. Only fonts with letters of equal width are listed."),
                              fontFormBox));
    // Align controls across both Appearance forms on one vertical column.
    const QList<QLabel*> formLabels = {langLabel, iconsLabel, scaleLabel, uiFontLabel, listFontLabel, monoFontLabel};
    auto alignLabels = [formLabels] {
        int w = 0;
        for (QLabel* l : formLabels) {
            l->setMinimumWidth(0);
            w = qMax(w, l->sizeHint().width());
        }
        for (QLabel* l : formLabels)
            l->setMinimumWidth(w);
    };
    alignLabels();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, fontFormBox, alignLabels);
    page.add(QString(), fontFormBox);

    auto toggle = [this](const QString& text, QAction* action) {
        auto* box = new QCheckBox(text, this);
        box->setChecked(action->isChecked());
        connect(box, &QCheckBox::toggled, this, [action](bool on) {
            if (action->isChecked() != on)
                action->trigger();
        });
        return box;
    };

    page.section(tr("File lists"));
    page.add(QString(), toggle(withKey(tr("Show hidden files"), "show-hidden-files"), m_window->m_hiddenAction));
    page.add(QString(), toggle(tr("Show Git status (changed, new, ignored files)"), m_window->m_actions.value(QStringLiteral("git"))));
    page.add(QString(),
             toggle(tr("Remember sort and view per folder"), m_window->m_actions.value(QStringLiteral("perFolder"))),
             tr("Each folder keeps its own sort order and list or thumbnail view. Unconfigured folders use the "
                "panel's default."),
             true);
    auto* colors = new QCheckBox(tr("Color files by type"), this);
    colors->setObjectName(QStringLiteral("fileColors"));
    colors->setChecked(fileColorsEnabled());
    connect(colors, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/fileColors"), on);
        setFileColorsEnabled(on);
        m_window->repaintFileViews();
    });
    page.add(QString(), colors,
             tr("Programs, pictures, videos, music, archives and documents, in colours that suit the theme: the type "
                "column, or the names when it is hidden. Own rules go in a theme's \"files\" section."),
             true);
    page.add(tr("Dates"),
             segments(this, {{QStringLiteral("relative"), tr("Relative (2 h ago, Yesterday)")},
                             {QStringLiteral("exact"), tr("Exact (2026-11-03 21:50)")}},
                      FileModel::relativeDates() ? QStringLiteral("relative") : QStringLiteral("exact"),
                      [this](const QString& code) {
                          const bool relative = code == QLatin1String("relative");
                          QSettings().setValue(QStringLiteral("view/relativeDates"), relative);
                          FileModel::setRelativeDates(relative);
                          m_window->repaintFileViews();
                      }),
             tr("The exact time is always in the tooltip."));
    page.add(tr("Inactive panel"),
             segments(this, {{QStringLiteral("0"), tr("As bright")}, {QStringLiteral("30"), tr("Slightly faded")},
                             {QStringLiteral("55"), tr("Clearly faded")}},
                      QString::number(qRound(FileView::inactiveDim() * 100)),
                      [this](const QString& code) {
                          QSettings().setValue(QStringLiteral("view/inactiveDim"), code.toInt());
                          FileView::setInactiveDim(code.toInt() / 100.0);
                          m_window->repaintFileViews();
                      }),
             tr("Makes it easier to see which panel the keys go to."));
    auto* activeHeader = new QCheckBox(tr("Highlight the active panel's header"), this);
    activeHeader->setObjectName(QStringLiteral("activeHeader"));
    activeHeader->setChecked(FileView::highlightActiveHeader());
    connect(activeHeader, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/highlightActiveHeader"), on);
        FileView::setHighlightActiveHeader(on);
        m_window->updatePanelHeaders();
    });
    page.add(QString(), activeHeader,
             tr("When off, both panels use the quiet path and column headers; only the border shows which panel is active."),
             true);

    page.section(tr("Window & preview"));
    page.add(withKey(tr("Preview"), "preview"),
             segments(this, {{QStringLiteral("each"), tr("Below each panel")}, {QStringLiteral("bottom"), tr("Below both")},
                             {QStringLiteral("right"), tr("On the right")}},
                      m_window->previewMode(), [this](const QString& code) { m_window->setPreviewPosition(code); }));
    if (MediaControls::available()) {
        auto* autoplay = new QCheckBox(tr("Play videos and music right away"), this);
        autoplay->setObjectName(QStringLiteral("autoplay"));
        autoplay->setChecked(MediaControls::autoplay());
        connect(autoplay, &QCheckBox::toggled, this,
                [](bool on) { QSettings().setValue(QStringLiteral("viewer/autoplay"), on); });
        page.add(QString(), autoplay,
                 tr("Otherwise they start with Space or the play button, in the viewer and the preview."), true);
    }
    auto* menu = new QCheckBox(withKey(tr("Show the menu bar"), "toggle-menu-bar"), this);
    menu->setChecked(m_window->menuBar()->isVisible());
    connect(menu, &QCheckBox::toggled, this, [this](bool on) {
        m_window->showMenuBar(on);
        QSettings().setValue(QStringLiteral("window/menuBar3"), on);
    });
    page.add(QString(), menu);
    return page.finish();
}

QWidget* SettingsDialog::behaviourPage()
{
    Page page(tr("Behaviour"), this);
    auto toggle = [this](const QString& text, QAction* action) {
        auto* box = new QCheckBox(text, this);
        box->setChecked(action->isChecked());
        connect(box, &QCheckBox::toggled, this, [action](bool on) {
            if (action->isChecked() != on)
                action->trigger();
        });
        return box;
    };

    page.section(tr("Keyboard"));
    const QString filterKey = m_window->keyHint(QStringLiteral("filter-as-you-type"), false);
    page.add(tr("Typing in the list"),
             segments(this,
                      {{QStringLiteral("filter"), tr("Filter the list")},
                       {QStringLiteral("search"), tr("Jump to match")}},
                      Panel::typeToFilter() ? QStringLiteral("filter") : QStringLiteral("search"),
                      [](const QString& code) {
                          const bool filter = code == QLatin1String("filter");
                          QSettings().setValue(QStringLiteral("input/typeToFilter"), filter);
                          Panel::setTypeToFilter(filter);
                      }),
             filterKey.isEmpty()
                 ? tr("Filter hides non-matching items; jump moves the cursor to the match.")
                 : tr("Filter hides non-matching items like %1; jump moves the cursor to the match.").arg(filterKey));
    page.add(QString(), toggle(tr("Arrow keys walk folders"), m_window->m_actions.value(QStringLiteral("arrowFolders"))),
             tr("→ enters the folder or archive under the cursor, ← goes up, like lynx or mc. → never opens a "
                "file."),
             true);
    page.add(QString(), toggle(tr("Modal keys (vim, yazi)"), m_window->m_actions.value(QStringLiteral("vim"))),
             tr("Letters are commands, as in vim and yazi: j k h l to move, v for visual mode, y x p to copy, cut "
                "and paste, d to trash, r to rename, a to create, t q for tabs, / to search, : for the palette. "
                "F1 lists them all. Typing no longer filters or searches."),
             true);

    page.section(tr("Drag and drop"));
    auto* sameDrive = new QCheckBox(tr("Only on the same drive"), this);
    sameDrive->setObjectName(QStringLiteral("dropSameDrive"));
    sameDrive->setChecked(FileView::dropMovesSameDriveOnly());
    sameDrive->setEnabled(FileView::dropMoves());
    page.add(tr("Dropping files"),
             segments(this, {{QStringLiteral("copy"), tr("Copies")}, {QStringLiteral("move"), tr("Moves")}},
                      FileView::dropMoves() ? QStringLiteral("move") : QStringLiteral("copy"),
                      [sameDrive](const QString& code) {
                          const bool moves = code == QLatin1String("move");
                          QSettings().setValue(QStringLiteral("input/dropMoves"), moves);
                          FileView::setDropMoves(moves, FileView::dropMovesSameDriveOnly());
                          sameDrive->setEnabled(moves);
                      }));
    connect(sameDrive, &QCheckBox::toggled, this, [](bool on) {
        QSettings().setValue(QStringLiteral("input/dropMovesSameDrive"), on);
        FileView::setDropMoves(FileView::dropMoves(), on);
    });
    page.add(QString(), sameDrive,
             tr("Across drives it then copies, like most file managers. Shift always moves and Ctrl always copies; "
                "into archives and to or from servers it always copies."),
             true);

    page.section(tr("Notifications"));
    page.add(QString(),
             toggle(tr("Notify when long operations finish"), m_window->m_actions.value(QStringLiteral("notifications"))),
             tr("A desktop notification when a copy or move that took a while is done and Tandem isn't in front."),
             true);

    if (portalConfigSupported()) {
        page.section(tr("Other apps"));
        auto* portal = new QCheckBox(tr("Use Tandem as the open and save dialog"), this);
        portal->setObjectName(QStringLiteral("portalFileChooser"));
        portal->setEnabled(false);
        QLabel* portalHelp = hint(tr("Checking desktop portal…"), this);
        portalHelp->setObjectName(QStringLiteral("portalHelp"));
        portalHelp->setContentsMargins(qRound(24 * interfaceScale()), 0, 0, 0);
        page.add(QString(), portal);
        page.rows->addWidget(portalHelp);

        auto describe = [](const PortalStatus& st) -> QString {
            if (!st.installed && !st.enabled)
                return SettingsDialog::tr("Install Tandem first so the desktop portal can find it.");
            if (st.enabled) {
                return SettingsDialog::tr(
                           "Active in %1. Works in apps that use the desktop portal (GTK 4, Chromium; Firefox with "
                           "widget.use-xdg-desktop-portal.file-picker set to 1).")
                    .arg(tildePath(st.activeFile));
            }
            if (!st.templateFile.isEmpty() && st.activeFile != st.targetFile) {
                return SettingsDialog::tr(
                           "Copies your desktop's %1 to %2 so other apps open Tandem for file dialogs, keeping your "
                           "other portals.")
                    .arg(baseName(st.templateFile), tildePath(st.targetFile));
            }
            return SettingsDialog::tr("Updates %1 so other apps open Tandem for file dialogs, keeping your other portals.")
                .arg(tildePath(st.targetFile));
        };

        auto setHelp = [](QLabel* label, const QString& text, bool error) {
            label->setText(text);
            setThemeStyle(label, error ? QStringLiteral("color: @error;") : QStringLiteral("color: @dimText;"));
        };

        QPointer<QCheckBox> portalPtr(portal);
        QPointer<QLabel> helpPtr(portalHelp);
        ioPool()->start([portalPtr, helpPtr, describe, setHelp] {
            const PortalStatus st = readPortalStatus();
            postToUi([portalPtr, helpPtr, describe, setHelp, st] {
                if (!portalPtr || !helpPtr)
                    return;
                portalPtr->setChecked(st.enabled);
                portalPtr->setEnabled(st.installed || st.enabled);
                setHelp(helpPtr, describe(st), false);
            });
        });

        connect(portal, &QCheckBox::clicked, this, [portalPtr, helpPtr, describe, setHelp](bool on) {
            if (!portalPtr || !helpPtr)
                return;
            portalPtr->setEnabled(false);
            setHelp(helpPtr, SettingsDialog::tr("Updating desktop portal…"), false);
            ioPool()->start([portalPtr, helpPtr, describe, setHelp, on] {
                const PortalApplyResult r = setPortalEnabled(on);
                const PortalStatus st = readPortalStatus();
                postToUi([portalPtr, helpPtr, describe, setHelp, r, st] {
                    if (!portalPtr || !helpPtr)
                        return;
                    portalPtr->setChecked(st.enabled);
                    portalPtr->setEnabled(st.installed || st.enabled);
                    if (!r.ok) {
                        setHelp(helpPtr,
                                SettingsDialog::tr("Could not update %1: %2").arg(tildePath(r.targetFile), r.error),
                                true);
                    } else if (!r.restarted) {
                        setHelp(helpPtr,
                                SettingsDialog::tr(
                                    "Restart xdg-desktop-portal or log out and back in for other apps to pick up the "
                                    "change."),
                                false);
                    } else {
                        setHelp(helpPtr, describe(st), false);
                    }
                });
            });
        });
    }
    return page.finish();
}

// What opens at start, and the workspaces: named sets of both panels' tabs.
QWidget* SettingsDialog::startupPage()
{
    Page page(tr("Startup"), this);
    page.section(tr("When Tandem starts"));
    m_startup = new QComboBox(this);
    m_startup->setMaximumWidth(360);
    connect(m_startup, &QComboBox::activated, this, [this] {
        const QString choice = m_startup->currentData().toString();
        if (choice == QLatin1String("home"))
            Workspaces::setStartup(StartupMode::Home);
        else if (choice.startsWith(QLatin1String("workspace:")))
            Workspaces::setStartup(StartupMode::Workspace, choice.section(QLatin1Char(':'), 1).toInt());
        else
            Workspaces::setStartup(StartupMode::Session);
    });
    page.add(QString(), m_startup,
             tr("The window's size and place are always kept. Folders given on the command line open instead."));

    page.section(tr("Workspaces"));
    m_workspaces = new QTreeWidget(this);
    m_workspaces->setHeaderLabels({tr("Name"), tr("Folders (left  │  right)")});
    styleTable(m_workspaces);
    m_workspaces->setItemDelegate(new WorkspaceDelegate(m_workspaces));
    m_workspaces->setMinimumHeight(200);
    m_workspaces->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_workspaces->header()->setMinimumSectionSize(110);
    m_workspaces->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);

    auto* emptyLayout = new QVBoxLayout(m_workspaces->viewport());
    emptyLayout->setContentsMargins(24, 24, 24, 24);
    m_workspaceEmpty = hint(tr("No workspaces saved yet. Save the open tabs below to create one."), m_workspaces->viewport());
    m_workspaceEmpty->setAlignment(Qt::AlignCenter);
    m_workspaceEmpty->setAttribute(Qt::WA_TransparentForMouseEvents);
    emptyLayout->addWidget(m_workspaceEmpty, 1, Qt::AlignCenter);

    connect(m_workspaces, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (m_fillingWorkspaces || column != 0)
            return;
        const int id = item->data(0, Qt::UserRole).toInt();
        const bool ok = Workspaces::rename(id, item->text(0));
        m_workspaceNote->setText(ok ? QString() : tr("Each workspace needs a name of its own."));
        m_workspaceNote->setVisible(!ok);
        m_window->installWorkspaceCommands();
        // Not from inside the item's own signal: refilling deletes it.
        QTimer::singleShot(0, this, [this, id] { fillWorkspaces(id); });
    });

    auto* buttons = new QWidget(this);
    auto* bh = new QHBoxLayout(buttons);
    bh->setContentsMargins(0, 4, 0, 0);
    bh->setSpacing(8);
    auto* add = new QPushButton(tr("Save the open tabs"), buttons);
    auto* update = new QPushButton(tr("Update from the open tabs"), buttons);
    auto* rename = new QPushButton(tr("Rename"), buttons);
    auto* remove = new QPushButton(tr("Delete"), buttons);
    for (QPushButton* b : {add, update, rename, remove}) {
        b->setAutoDefault(false);
        bh->addWidget(b);
    }
    bh->addStretch(1);
    m_workspaceEdits = {update, rename, remove};
    auto picked = [this] {
        QTreeWidgetItem* item = m_workspaces->currentItem();
        return item ? item->data(0, Qt::UserRole).toInt() : 0;
    };
    connect(m_workspaces, &QTreeWidget::currentItemChanged, this, [this] {
        for (QPushButton* b : std::as_const(m_workspaceEdits))
            b->setEnabled(m_workspaces->currentItem());
    });
    connect(add, &QPushButton::clicked, this, [this] {
        QString name;
        for (int n = 1; name.isEmpty() || Workspaces::byName(name); ++n)
            name = tr("Workspace %1").arg(n);
        Workspace w = m_window->currentWorkspace();
        w.id = 0;
        w.name = name;
        const int id = Workspaces::save(w);
        m_window->installWorkspaceCommands();
        fillWorkspaces(id);
        if (QTreeWidgetItem* item = m_workspaces->currentItem())
            m_workspaces->editItem(item, 0);  // name it right away
    });
    connect(update, &QPushButton::clicked, this, [this, picked] {
        const std::optional<Workspace> old = Workspaces::byId(picked());
        if (!old)
            return;
        Workspace w = m_window->currentWorkspace();
        w.id = old->id;
        w.name = old->name;
        Workspaces::save(w);
        fillWorkspaces(w.id);
    });
    connect(rename, &QPushButton::clicked, this, [this] {
        if (QTreeWidgetItem* item = m_workspaces->currentItem())
            m_workspaces->editItem(item, 0);
    });
    connect(remove, &QPushButton::clicked, this, [this, picked] {
        const int id = picked();
        if (!id)
            return;
        Workspaces::remove(id);
        const QString command = QStringLiteral("workspace-%1").arg(id);
        if (Keymap::instance().commandKeys(command))  // a later workspace may get this id
            Keymap::instance().setCommandKeys(command, std::nullopt);
        m_window->installWorkspaceCommands();
        fillWorkspaces();
    });

    page.add(QString(), m_workspaces);
    page.add(QString(), buttons,
             tr("A workspace is the tabs of both panels. Alt+W opens one, or saves the open tabs under a new name. "
                "Each workspace is also a command, so it can have a key on the Keys page."));
    m_workspaceNote = new QLabel(this);
    m_workspaceNote->setWordWrap(true);
    trackSizedFont(m_workspaceNote, TextSize::Small);
    setThemeStyle(m_workspaceNote, QStringLiteral("color: @error;"));
    m_workspaceNote->hide();
    page.add(QString(), m_workspaceNote);
    fillWorkspaces();
    return page.finish();
}

void SettingsDialog::fillWorkspaces(int select)
{
    const QList<Workspace> list = Workspaces::all();
    m_fillingWorkspaces = true;
    m_workspaces->clear();
    for (const Workspace& w : list) {
        auto* item = new QTreeWidgetItem(m_workspaces, {w.name, Workspaces::describe(w)});
        item->setData(0, Qt::UserRole, w.id);
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        item->setToolTip(1, item->text(1));
        if (w.id == select)
            m_workspaces->setCurrentItem(item);
    }
    m_fillingWorkspaces = false;
    if (m_workspaceEmpty)
        m_workspaceEmpty->setVisible(list.isEmpty());
    for (QPushButton* b : std::as_const(m_workspaceEdits))
        b->setEnabled(m_workspaces->currentItem());

    QSignalBlocker block(m_startup);
    m_startup->clear();
    m_startup->addItem(tr("The tabs from last time"), QStringLiteral("session"));
    m_startup->addItem(tr("Home folder in both panels"), QStringLiteral("home"));
    for (const Workspace& w : list)
        m_startup->addItem(tr("Workspace “%1”").arg(w.name), QStringLiteral("workspace:%1").arg(w.id));
    switch (Workspaces::startupMode()) {
    case StartupMode::Session:
        m_startup->setCurrentIndex(0);
        break;
    case StartupMode::Home:
        m_startup->setCurrentIndex(1);
        break;
    case StartupMode::Workspace:
        m_startup->setCurrentIndex(
            std::max(0, m_startup->findData(QStringLiteral("workspace:%1").arg(Workspaces::startupWorkspace()))));
        break;
    }
}

// Plugins run with the user's rights: each one is switched on by hand, and
// again after its plugin.json changed.
QWidget* SettingsDialog::pluginsPage()
{
    Page page(tr("Plugins"), this);
    page.add(QString(),
             hint(tr("Plugins are programs that run with your rights: switch on only those you trust. One that changes "
                     "is switched off until you switch it on again. Their commands appear in the context menu, under "
                     "Tools › Plugins, in the command palette and on the Keys page."),
                  this));

    page.section(tr("Installed"));
    m_pluginList = new QWidget(this);
    auto* v = new QVBoxLayout(m_pluginList);
    v->setContentsMargins(0, 4, 0, 0);
    v->setSpacing(8);
    fillPlugins();
    page.add(QString(), m_pluginList);

    auto* tools = new QWidget(this);
    auto* th = new QHBoxLayout(tools);
    th->setContentsMargins(0, 6, 0, 0);
    th->setSpacing(8);
    auto* folder = new QPushButton(tr("Open plugins folder"), tools);
    auto* reload = new QPushButton(tr("Reload"), tools);
    folder->setAutoDefault(false);
    reload->setAutoDefault(false);
    th->addWidget(folder);
    th->addWidget(reload);
    th->addStretch(1);
    connect(folder, &QPushButton::clicked, this, [] {
        QDir().mkpath(pluginsFolder());
        openExternally(QUrl::fromLocalFile(pluginsFolder()));
    });
    connect(reload, &QPushButton::clicked, this, [this] {
        QPointer<SettingsDialog> self(this);
        m_window->loadPlugins([self] {
            if (self)
                self->fillPlugins();
        });
    });
    page.add(QString(), tools, tr("Own plugins go in %1, each in a folder with a plugin.json.").arg(tildePath(pluginsFolder())));
    return page.finish();
}

void SettingsDialog::fillPlugins()
{
    auto* v = static_cast<QVBoxLayout*>(m_pluginList->layout());
    while (QLayoutItem* item = v->takeAt(0)) {
        if (QWidget* w = item->widget()) {  // later: one of them may be the box just clicked
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    if (m_window->m_plugins.isEmpty()) {
        auto* card = new QFrame(m_pluginList);
        card->setObjectName(QStringLiteral("card"));
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(16, 20, 16, 20);
        QLabel* empty = hint(tr("No plugins installed."), card);
        empty->setAlignment(Qt::AlignCenter);
        cl->addWidget(empty);
        v->addWidget(card);
        return;
    }
    for (const Plugin& plugin : std::as_const(m_window->m_plugins)) {
        const PluginTrust trust = pluginTrust(plugin);
        auto* card = new QFrame(m_pluginList);
        card->setObjectName(QStringLiteral("card"));
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(12, 10, 12, 10);
        cl->setSpacing(4);

        auto* header = new QHBoxLayout;
        header->setContentsMargins(0, 0, 0, 0);
        header->setSpacing(8);
        auto* box = new QCheckBox(plugin.name, card);
        box->setChecked(trust == PluginTrust::On);
        box->setEnabled(plugin.error.isEmpty());
        QFont bf = box->font();
        bf.setWeight(QFont::DemiBold);
        box->setFont(bf);
        header->addWidget(box);
        header->addStretch(1);

        // Its own settings, when it has some and is switched on.
        auto findSettings = [&plugin] {
            for (const PluginAction& a : plugin.actions)
                if (a.id == plugin.settings)
                    return &a;
            return static_cast<const PluginAction*>(nullptr);
        };
        if (const PluginAction* action = findSettings(); action && trust == PluginTrust::On) {
            auto* open = new QPushButton(tr("Settings…"), card);
            open->setAutoDefault(false);
            open->setToolTip(action->title);
            header->addWidget(open);
            connect(open, &QPushButton::clicked, this, [this, plugin, a = *action] {
                m_window->runPluginAction(plugin, a, m_window->active());
            });
        }
        cl->addLayout(header);

        const int indent = qRound(24 * interfaceScale());
        if (!plugin.error.isEmpty()) {
            auto* status = new QLabel(tr("Can't be used: %1").arg(plugin.error), card);
            status->setObjectName(QStringLiteral("statusError"));
            status->setWordWrap(true);
            status->setContentsMargins(indent, 0, 0, 0);
            trackSizedFont(status, TextSize::Small, QFont::DemiBold);
            cl->addWidget(status);
        } else if (trust == PluginTrust::Changed) {
            auto* status = new QLabel(tr("Changed since you switched it on: check it, then switch it on again."), card);
            status->setObjectName(QStringLiteral("statusWarn"));
            status->setWordWrap(true);
            status->setContentsMargins(indent, 0, 0, 0);
            trackSizedFont(status, TextSize::Small, QFont::DemiBold);
            cl->addWidget(status);
        }
        if (!plugin.description.isEmpty()) {
            auto* desc = new QLabel(plugin.description, card);
            desc->setWordWrap(true);
            desc->setContentsMargins(indent, 0, 0, 0);
            setThemeStyle(desc, QStringLiteral("color: @dimText;"));
            cl->addWidget(desc);
        }
        QLabel* path = hint(tildePath(plugin.dir), card);
        path->setContentsMargins(indent, 0, 0, 0);
        path->setTextInteractionFlags(Qt::TextSelectableByMouse);
        cl->addWidget(path);
        v->addWidget(card);

        connect(box, &QCheckBox::toggled, this, [this, plugin](bool on) {
            setPluginEnabled(plugin, on);
            m_window->installPluginCommands();
            fillPlugins();
        });
    }
}

QWidget* SettingsDialog::toolsPage()
{
    Page page(tr("Tools"), this);
    // Default apps are mostly viewers: F4 gets an editor per kind of file.
    page.section(withKey(tr("Editors"), "edit"));
    const std::pair<const char*, const char*> groups[] = {
        {"text", QT_TR_NOOP("Text and code")}, {"image", QT_TR_NOOP("Pictures")},
        {"video", QT_TR_NOOP("Videos")},       {"audio", QT_TR_NOOP("Music and sound")}};
    auto* editors = new QWidget(this);
    auto* form = new QFormLayout(editors);
    form->setContentsMargins(0, 4, 0, 0);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(8);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (const auto& [group, label] : groups) {
        QComboBox* box = editorBox(editors, QLatin1String(group));
        box->setMaximumWidth(380);
        form->addRow(tr(label), box);
    }
    page.add(QString(), editors,
             tr("An app from the list (terminal apps open in the terminal below), or a command the file is "
                "added to. Other files open in their default app."));

    page.section(tr("External programs"));
    auto* extBox = new QWidget(this);
    auto* extForm = new QFormLayout(extBox);
    extForm->setContentsMargins(0, 4, 0, 0);
    extForm->setHorizontalSpacing(14);
    extForm->setVerticalSpacing(10);
    extForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto wrapHint = [](QWidget* control, const QString& help, QWidget* parent) {
        auto* wrap = new QWidget(parent);
        auto* vl = new QVBoxLayout(wrap);
        vl->setContentsMargins(0, 0, 0, 0);
        vl->setSpacing(3);
        vl->addWidget(control);
        vl->addWidget(hint(help, wrap));
        return wrap;
    };

    QComboBox* terminal = programBox(
        extBox, QStringLiteral("tools/terminal"),
        {QStringLiteral("kitty"), QStringLiteral("alacritty"), QStringLiteral("foot"), QStringLiteral("wezterm"),
         QStringLiteral("ghostty"), QStringLiteral("konsole"), QStringLiteral("gnome-terminal"),
         QStringLiteral("xfce4-terminal"), QStringLiteral("tilix"), QStringLiteral("xterm")},
        tr("Found automatically"));
    terminal->setMaximumWidth(380);
    auto* termLabel = new QLabel(withKey(tr("Terminal"), "open-terminal-here"), extBox);
    extForm->addRow(termLabel,
                    wrapHint(terminal, tr("Also used for commands run with Ctrl+Enter and for $EDITOR."), extBox));

    QComboBox* diff = programBox(
        extBox, QStringLiteral("tools/diff"),
        {QStringLiteral("meld"), QStringLiteral("kdiff3"), QStringLiteral("kompare"), QStringLiteral("diffuse")},
        tr("Found automatically (else diff -u)"));
    diff->setMaximumWidth(380);
    auto* diffLabel = new QLabel(tr("Comparing two files"), extBox);
    extForm->addRow(diffLabel, wrapHint(diff, tr("Used by the sync dialog's Enter."), extBox));

    auto* names = new QLineEdit(extBox);
    names->setMaximumWidth(380);
    names->setPlaceholderText(tr("$EDITOR in your terminal"));
    names->setText(QSettings().value(QStringLiteral("tools/nameEditor")).toString());
    connect(names, &QLineEdit::editingFinished, this,
            [names] { QSettings().setValue(QStringLiteral("tools/nameEditor"), names->text().trimmed()); });
    auto* namesLabel = new QLabel(withKey(tr("Renaming in an editor"), "rename-in-text-editor"), extBox);
    extForm->addRow(namesLabel,
                    wrapHint(names,
                             tr("A command that waits until you close the file; %f is the file with the names. Empty: $EDITOR "
                                "in your terminal."),
                             extBox));

    QList<QLabel*> toolLabels = {termLabel, diffLabel, namesLabel};
    for (int i = 0; i < form->rowCount(); ++i)
        if (auto* l = qobject_cast<QLabel*>(form->itemAt(i, QFormLayout::LabelRole)->widget()))
            toolLabels << l;
    auto alignTools = [toolLabels] {
        int w = 0;
        for (QLabel* l : toolLabels) {
            l->setMinimumWidth(0);
            w = qMax(w, l->sizeHint().width());
        }
        for (QLabel* l : toolLabels)
            l->setMinimumWidth(w);
    };
    alignTools();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, extBox, alignTools);
    page.add(QString(), extBox);
    return page.finish();
}

QWidget* SettingsDialog::keysPage()
{
    auto* w = new QWidget(this);
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(4, 0, 4, 0);
    v->setSpacing(10);

    v->addWidget(pageHeading(tr("Keys"), w));

    m_keyFilter = new QLineEdit(w);
    m_keyFilter->setPlaceholderText(tr("Find a command or a key"));
    m_keyFilter->setClearButtonEnabled(true);
    m_keyFilter->installEventFilter(this);
    v->addWidget(m_keyFilter);

    auto* findShortcut = new QShortcut(QKeySequence::Find, w);
    connect(findShortcut, &QShortcut::activated, this, [this] {
        m_keyFilter->setFocus();
        m_keyFilter->selectAll();
    });

    m_keys = new QTreeWidget(w);
    m_keys->setColumnCount(3);
    m_keys->setHeaderLabels({tr("Command"), tr("Keys"), tr("Modal keys")});
    styleTable(m_keys);
    m_keys->setItemDelegate(new KeyListDelegate(m_keys));
    m_keys->header()->setStretchLastSection(false);
    m_keys->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_keys->header()->resizeSection(1, qRound(205 * interfaceScale()));
    m_keys->header()->resizeSection(2, qRound(120 * interfaceScale()));
    v->addWidget(m_keys, 1);

    // Selected command's shortcut inspector.
    auto* inspector = new QFrame(w);
    inspector->setObjectName(QStringLiteral("card"));
    auto* il = new QVBoxLayout(inspector);
    il->setContentsMargins(12, 10, 12, 10);
    il->setSpacing(8);

    auto* keyRow = new QHBoxLayout;
    keyRow->setSpacing(8);
    keyRow->addWidget(new QLabel(tr("Keys:"), inspector));
    m_keyChips = new QWidget(inspector);
    auto* chips = new QHBoxLayout(m_keyChips);
    chips->setContentsMargins(0, 0, 0, 0);
    chips->setSpacing(5);
    keyRow->addWidget(m_keyChips);
    m_keyEdit = new QKeySequenceEdit(inspector);
    m_keyEdit->setMaximumSequenceLength(1);
    m_keyEdit->setClearButtonEnabled(false);
    m_keyEdit->setToolTip(tr("Press a key to add it"));
    keyRow->addWidget(m_keyEdit, 1);
    m_keyReset = new QPushButton(tr("Default"), inspector);
    m_keyReset->setAutoDefault(false);
    keyRow->addWidget(m_keyReset);
    il->addLayout(keyRow);

    // Modal keys are typed: single keys or chains, several split by commas.
    m_modalRow = new QWidget(inspector);
    auto* modalRow = new QHBoxLayout(m_modalRow);
    modalRow->setContentsMargins(0, 0, 0, 0);
    modalRow->setSpacing(8);
    modalRow->addWidget(new QLabel(tr("Modal keys:"), m_modalRow));
    m_modalEdit = new QLineEdit(m_modalRow);
    m_modalEdit->setPlaceholderText(tr("For example: g g, Home (Enter saves)"));
    modalRow->addWidget(m_modalEdit, 1);
    il->addWidget(m_modalRow);

    m_keyNote = hint(tr("Pick a command, then press a key to add it."), inspector);
    il->addWidget(m_keyNote);
    v->addWidget(inspector);

    // Saved as text: anything this page does not cover can be written there.
    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(0, 0, 0, 0);
    auto* file = hint(tr("Saved in %1").arg(tildePath(keysFilePath())), w);
    file->setObjectName(QStringLiteral("keysFile"));
    file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* resetAll = new QPushButton(tr("Reset all keys"), w);
    resetAll->setAutoDefault(false);
    bottom->addWidget(file, 1);
    bottom->addWidget(resetAll);
    v->addLayout(bottom);

    fillKeys();
    connect(m_keyFilter, &QLineEdit::textChanged, this, &SettingsDialog::fillKeys);
    connect(m_keys, &QTreeWidget::currentItemChanged, this, &SettingsDialog::keySelected);
    connect(m_keyEdit, &QKeySequenceEdit::keySequenceChanged, this, [this](const QKeySequence& seq) {
        if (!m_loadingKey && !seq.isEmpty())
            addKey(seq);
    });
    connect(m_modalEdit, &QLineEdit::returnPressed, this, &SettingsDialog::assignModalKeys);
    if (QAction* vim = m_window->m_actions.value(QStringLiteral("vim")))
        connect(vim, &QAction::toggled, this, &SettingsDialog::fillKeys);
    connect(m_keyReset, &QPushButton::clicked, this, [this] {
        QTreeWidgetItem* it = m_keys->currentItem();
        if (!it)
            return;
        if (auto* a = it->data(0, Qt::UserRole).value<QAction*>()) {
            a->setShortcuts(defaultKeys(a));
            saveKeyBinding(a);
        }
        const QString id = it->data(0, Qt::UserRole + 1).toString();
        if (Keymap::instance().modalKeys(id))
            Keymap::instance().setModalKeys(id, std::nullopt);
        fillKeys();
    });
    connect(resetAll, &QPushButton::clicked, this, [this] {
        QStringList ids = Keymap::builtinActions();
        for (QAction* a : m_window->actions()) {
            const QString id = a->property("commandId").toString();
            if (id.isEmpty())
                continue;
            ids << id;
            a->setShortcuts(defaultKeys(a));
            saveKeyBinding(a);
        }
        for (const QString& id : std::as_const(ids))
            if (Keymap::instance().modalKeys(id))
                Keymap::instance().setModalKeys(id, std::nullopt);
        m_keyNote->setText(tr("All keys are back to their defaults."));
        fillKeys();
    });
    return w;
}

namespace {

// An action's modal keys as shown and typed: "g g, Home".
QString modalText(const QString& id)
{
    QStringList out;
    for (const Keymap::Binding& b : Keymap::instance().modalBindings())
        if (b.action == id)
            out << b.sequence.join(QLatin1Char(' '));
    return out.join(QStringLiteral(", "));
}

QString modalDefaultText(const QString& id)
{
    QStringList out;
    for (const auto& [action, keys] : Keymap::modalDefaults())
        if (action == id)
            out << keys;
    return out.join(QStringLiteral(", "));
}

// Modal actions that aren't commands of the window.
const std::pair<const char*, const char*> kModalOnly[] = {
    {"down", QT_TRANSLATE_NOOP("SettingsDialog", "Move down")},
    {"up", QT_TRANSLATE_NOOP("SettingsDialog", "Move up")},
    {"parent", QT_TRANSLATE_NOOP("SettingsDialog", "Out of the folder")},
    {"open", QT_TRANSLATE_NOOP("SettingsDialog", "Into the folder, or open")},
    {"top", QT_TRANSLATE_NOOP("SettingsDialog", "To the top")},
    {"bottom", QT_TRANSLATE_NOOP("SettingsDialog", "To the bottom")},
    {"half-page-down", QT_TRANSLATE_NOOP("SettingsDialog", "Half a page down")},
    {"half-page-up", QT_TRANSLATE_NOOP("SettingsDialog", "Half a page up")},
    {"visual", QT_TRANSLATE_NOOP("SettingsDialog", "Visual mode")},
    {"visual-unmark", QT_TRANSLATE_NOOP("SettingsDialog", "Visual mode, unmarking")},
    {"find", QT_TRANSLATE_NOOP("SettingsDialog", "Search in the list")},
    {"find-next", QT_TRANSLATE_NOOP("SettingsDialog", "Next match")},
    {"find-previous", QT_TRANSLATE_NOOP("SettingsDialog", "Previous match")},
    {"palette", QT_TRANSLATE_NOOP("SettingsDialog", "Command palette")},
    {"command-line", QT_TRANSLATE_NOOP("SettingsDialog", "Command line")},
    {"bookmark-jump", QT_TRANSLATE_NOOP("SettingsDialog", "Go to a bookmark")},
    {"bookmark-set", QT_TRANSLATE_NOOP("SettingsDialog", "Set a bookmark")},
    {"bookmark-prefix", QT_TRANSLATE_NOOP("SettingsDialog", "Bookmark prefix (then the bookmark's key)")},
};

}  // namespace

bool SettingsDialog::modalOn() const
{
    QAction* vim = m_window->m_actions.value(QStringLiteral("vim"));
    return vim && vim->isChecked();
}

void SettingsDialog::fillKeys()
{
    const QString selected = m_keys->currentItem() ? m_keys->currentItem()->data(0, Qt::UserRole + 1).toString() : QString();
    // Words in any order: "folder copy" finds "Copy folder path". Only single
    // letters are a key sequence like "g g", which has to match as typed.
    QStringList words = m_keyFilter->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (std::all_of(words.cbegin(), words.cend(), [](const QString& w) { return w.size() == 1; }))
        words = {words.join(QLatin1Char(' '))};
    const bool modal = modalOn();
    m_keys->setColumnHidden(2, !modal);
    m_modalRow->setVisible(modal);
    m_keys->clear();
    QTreeWidgetItem* reselect = nullptr;
    auto add = [&](const QString& id, const QString& name, QAction* a) {
        const QString keys = a ? keysText(a->shortcuts()) : QString();
        const QString chains = modal ? modalText(id) : QString();
        const QString all = name + QLatin1Char('\n') + keys + QLatin1Char('\n') + chains;
        if (!std::all_of(words.cbegin(), words.cend(), [&](const QString& w) { return all.contains(w, Qt::CaseInsensitive); }))
            return;
        auto* it = new QTreeWidgetItem(m_keys, {name, keys, chains});
        it->setData(0, Qt::UserRole, QVariant::fromValue(a));
        it->setData(0, Qt::UserRole + 1, id);
        // Changed ones in the accent colour, the default in the tooltip.
        if (a && a->shortcuts() != defaultKeys(a)) {
            it->setData(1, kKeyModifiedRole, true);
            it->setForeground(1, theme().accent);
            it->setToolTip(1, tr("Default: %1").arg(keysText(defaultKeys(a)).isEmpty() ? tr("none") : keysText(defaultKeys(a))));
        }
        if (modal && Keymap::instance().modalKeys(id)) {
            it->setData(2, kKeyModifiedRole, true);
            it->setForeground(2, theme().accent);
            it->setToolTip(2, tr("Default: %1").arg(modalDefaultText(id).isEmpty() ? tr("none") : modalDefaultText(id)));
        }
        if (id == selected)
            reselect = it;
    };
    for (QAction* a : m_window->actions()) {
        const QString id = a->property("commandId").toString();
        if (!id.isEmpty())
            add(id, QStringLiteral("%1 › %2").arg(a->property("category").toString(), a->text().remove(QLatin1Char('&'))), a);
    }
    if (modal)
        for (const auto& [id, title] : kModalOnly)
            add(QLatin1String(id), tr("Modal › %1").arg(tr(title)), nullptr);
    if (reselect)
        m_keys->setCurrentItem(reselect);
    else if (m_keys->topLevelItemCount() > 0)
        m_keys->setCurrentItem(m_keys->topLevelItem(0));
    keySelected();
}

void SettingsDialog::keySelected()
{
    QTreeWidgetItem* it = m_keys->currentItem();
    auto* a = it ? it->data(0, Qt::UserRole).value<QAction*>() : nullptr;
    const QString id = it ? it->data(0, Qt::UserRole + 1).toString() : QString();
    m_loadingKey = true;
    m_keyEdit->clear();
    m_modalEdit->setText(modalText(id));
    m_loadingKey = false;
    for (QToolButton* old : m_keyChips->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
        old->hide();
        old->deleteLater();  // may be the one being clicked
    }
    if (a)
        for (const QKeySequence& k : a->shortcuts()) {
            auto* chip = new QToolButton(m_keyChips);
            chip->setObjectName(QStringLiteral("keyChip"));
            chip->setText(k.toString(QKeySequence::NativeText) + QStringLiteral("  ✕"));
            chip->setToolTip(tr("Remove %1").arg(k.toString(QKeySequence::NativeText)));
            chip->setCursor(Qt::PointingHandCursor);
            m_keyChips->layout()->addWidget(chip);
            chip->show();
            connect(chip, &QToolButton::clicked, this, [this, k] { removeKey(k); });
        }
    m_keyChips->setVisible(a && !a->shortcuts().isEmpty());
    m_keyEdit->setEnabled(a != nullptr);
    m_modalEdit->setEnabled(!id.isEmpty());
    const bool keyModified = a && a->shortcuts() != defaultKeys(a);
    const bool modalModified = modalOn() && Keymap::instance().modalKeys(id).has_value();
    m_keyReset->setEnabled(!id.isEmpty() && (keyModified || modalModified));
}

void SettingsDialog::addKey(const QKeySequence& seq)
{
    QTreeWidgetItem* it = m_keys->currentItem();
    auto* a = it ? it->data(0, Qt::UserRole).value<QAction*>() : nullptr;
    if (!a)
        return;
    const QString name = a->text().remove(QLatin1Char('&'));
    QString note;
    // A key does one thing: whoever had it gives it up.
    for (QAction* other : m_window->actions()) {
        if (other == a || !other->shortcuts().contains(seq))
            continue;
        QList<QKeySequence> keys = other->shortcuts();
        keys.removeAll(seq);
        other->setShortcuts(keys);
        saveKeyBinding(other);
        note = tr("%1 was used by “%2”, which now has %3.")
                   .arg(seq.toString(QKeySequence::NativeText), other->text().remove(QLatin1Char('&')),
                        keys.isEmpty() ? tr("no key") : keysText(keys));
    }
    QList<QKeySequence> keys = a->shortcuts();
    if (!keys.contains(seq))
        keys << seq;
    a->setShortcuts(keys);
    saveKeyBinding(a);
    m_keyNote->setText(note.isEmpty() ? tr("“%1”: %2").arg(name, keysText(keys)) : note);
    fillKeys();
}

void SettingsDialog::removeKey(const QKeySequence& seq)
{
    QTreeWidgetItem* it = m_keys->currentItem();
    auto* a = it ? it->data(0, Qt::UserRole).value<QAction*>() : nullptr;
    if (!a)
        return;
    QList<QKeySequence> keys = a->shortcuts();
    keys.removeAll(seq);
    a->setShortcuts(keys);
    saveKeyBinding(a);
    m_keyNote->setText(tr("“%1”: %2").arg(a->text().remove(QLatin1Char('&')), keys.isEmpty() ? tr("no key") : keysText(keys)));
    fillKeys();
}

void SettingsDialog::assignModalKeys()
{
    QTreeWidgetItem* it = m_keys->currentItem();
    const QString id = it ? it->data(0, Qt::UserRole + 1).toString() : QString();
    if (id.isEmpty() || m_loadingKey)
        return;
    QStringList chains;  // "g g", normalized
    for (const QString& entry : m_modalEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        QStringList tokens;
        for (const QString& t : entry.split(QLatin1Char(' '), Qt::SkipEmptyParts))
            tokens << Keymap::normalizeToken(t);
        if (!tokens.isEmpty() && !chains.contains(tokens.join(QLatin1Char(' '))))
            chains << tokens.join(QLatin1Char(' '));
    }
    if (chains.join(QStringLiteral(", ")) == modalText(id))
        return;  // unchanged: focus just left the field
    // A chain does one thing: whoever had it gives it up. Defaults give way
    // on their own (Keymap), what the file set is changed here.
    QString note;
    const QList<Keymap::Binding> bindings = Keymap::instance().modalBindings();  // changes below
    for (const Keymap::Binding& b : bindings) {
        const QString chain = b.sequence.join(QLatin1Char(' '));
        if (b.action == id || !chains.contains(chain))
            continue;
        if (auto keys = Keymap::instance().modalKeys(b.action)) {
            keys->removeAll(chain);
            Keymap::instance().setModalKeys(b.action, *keys);
        }
        note = tr("%1 was used by “%2”.").arg(chain, Keymap::actionTitle ? Keymap::actionTitle(b.action) : b.action);
    }
    if (chains.join(QStringLiteral(", ")) == modalDefaultText(id))
        Keymap::instance().setModalKeys(id, std::nullopt);
    else
        Keymap::instance().setModalKeys(id, chains);
    m_keyNote->setText(note.isEmpty() ? tr("Modal keys: %1").arg(chains.isEmpty() ? tr("none") : chains.join(QStringLiteral(", ")))
                                      : note);
    fillKeys();
}

}  // namespace tandem
