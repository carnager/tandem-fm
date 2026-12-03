#include "ui/SettingsDialog.h"

#include "core/DesktopApps.h"
#include "ui/OpenUrl.h"

#include "ui/Keymap.h"

#include "ui/FileColors.h"
#include "ui/FontPicker.h"
#include "ui/FileModel.h"
#include "ui/FileView.h"
#include "ui/IconCache.h"
#include "ui/viewer/MediaControls.h"
#include "ui/MainWindow.h"
#include "ui/Panel.h"
#include "ui/Theme.h"
#include "core/Workspaces.h"
#include "core/TomlSettings.h"
#include "core/Util.h"
#include "ui/DialogSize.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFontDatabase>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace tandem {

// ------------------------------------------------------------ key bindings

namespace {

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

QLabel* hint(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    setThemeStyle(l, QStringLiteral("color: @dimText;"));
    return l;
}

// For lists where only the first column can be edited.
class NoEditDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget*, const QStyleOptionViewItem&, const QModelIndex&) const override { return nullptr; }
};

QLabel* title(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    QFont f = l->font();
    f.setBold(true);
    l->setFont(f);
    return l;
}

// A page: rows of (title, control, hint), scrolling if needed.
struct Page {
    QScrollArea* scroll;
    QVBoxLayout* rows;
    explicit Page(QWidget* parent)
    {
        scroll = new QScrollArea(parent);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* inner = new QWidget(scroll);
        rows = new QVBoxLayout(inner);
        rows->setContentsMargins(6, 4, 14, 10);
        rows->setSpacing(4);
        scroll->setWidget(inner);
    }
    void add(const QString& name, QWidget* control, const QString& help = {})
    {
        QWidget* parent = rows->parentWidget();
        if (rows->count())
            rows->addSpacing(name.isEmpty() ? 2 : 14);  // untitled rows belong to the one above
        if (!name.isEmpty())
            rows->addWidget(title(name, parent));
        rows->addWidget(control);
        if (!help.isEmpty())
            rows->addWidget(hint(help, parent));
    }
    QWidget* finish()
    {
        rows->addStretch(1);
        return scroll;
    }
};

// One choice out of a few, as a row of toggles.
QWidget* segments(QWidget* parent, const QList<QPair<QString, QString>>& choices, const QString& current,
                  std::function<void(const QString&)> chosen)
{
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(0);
    auto* group = new QButtonGroup(w);
    for (const auto& [code, label] : choices) {
        auto* b = new QToolButton(w);
        b->setObjectName(QStringLiteral("segment"));
        b->setText(label);
        b->setCheckable(true);
        b->setChecked(code == current);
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

}  // namespace

SettingsDialog::SettingsDialog(MainWindow* window) : QDialog(window), m_window(window)
{
    setWindowTitle(tr("Settings"));
    resize(860, 600);
    rememberSize(this, QStringLiteral("settings"));
    setThemeStyle(this, QStringLiteral(
        "QListWidget#nav { background: transparent; border: none; outline: none; }"
        "QListWidget#nav::item { padding: 8px 12px; border-radius: 6px; color: @text; }"
        "QListWidget#nav::item:hover:!selected { background: @hover; }"
        "QListWidget#nav::item:selected { background: @headerActive; color: @text; }"
        "QTreeWidget::item { padding: 4px 2px; }"
        "QToolButton#segment { padding: 5px 14px; border: 1px solid @control; background: @base; }"
        "QToolButton#segment:hover:!checked { background: @altBase; border-color: @accent; }"
        "QToolButton#segment:checked { background: @accent; color: @accentText; border-color: @accent; }"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 16, 16, 12);
    auto* body = new QHBoxLayout;
    body->setSpacing(18);
    m_nav = new QListWidget(this);
    m_nav->setObjectName(QStringLiteral("nav"));
    m_nav->setFixedWidth(180);
    m_nav->setIconSize(QSize(18, 18));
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

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(hint(tr("Changes apply right away."), this), 1);
    auto* close = new QPushButton(tr("Close"), this);
    close->setDefault(true);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    outer->addLayout(buttons);
    m_nav->setCurrentRow(0);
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
    v->setSpacing(6);
    auto* main = new QComboBox(box);
    main->setObjectName(QStringLiteral("theme"));
    auto* pair = new QWidget(box);
    auto* ph = new QHBoxLayout(pair);
    ph->setContentsMargins(0, 0, 0, 0);
    auto* light = new QComboBox(pair);
    auto* dark = new QComboBox(pair);
    ph->addWidget(new QLabel(tr("Light:"), pair));
    ph->addWidget(light, 1);
    ph->addSpacing(12);
    ph->addWidget(new QLabel(tr("Dark:"), pair));
    ph->addWidget(dark, 1);
    for (QComboBox* c : {main, light, dark})
        c->setMaximumWidth(320);
    pair->setMaximumWidth(560);

    auto fill = [main, light, dark] {
        const QSettings s;
        const QSignalBlocker b1(main), b2(light), b3(dark);
        main->clear();
        light->clear();
        dark->clear();
        main->addItem(tr("Like the desktop"), QStringLiteral("system"));
        for (const ThemeInfo& t : availableThemes()) {
            main->addItem(t.name, t.id);
            (t.dark ? dark : light)->addItem(t.name, t.id);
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

    auto* tools = new QWidget(box);
    auto* th = new QHBoxLayout(tools);
    th->setContentsMargins(0, 0, 0, 0);
    auto* copy = new QPushButton(tr("Copy to edit"), tools);
    copy->setToolTip(tr("Saves the current theme with all its colours as your own theme, to change in a text editor"));
    auto* folder = new QPushButton(tr("Open themes folder"), tools);
    th->addWidget(copy);
    th->addWidget(folder);
    th->addStretch(1);
    connect(folder, &QPushButton::clicked, this, [] {
        QDir().mkpath(themesFolder());
        openExternally(QUrl::fromLocalFile(themesFolder()));
    });
    connect(copy, &QPushButton::clicked, this, [this, main, fill] {
        Theme t = theme();
        t.name = tr("%1 (copy)").arg(t.name);
        QString id = theme().id + QStringLiteral("-copy");
        for (int i = 2; QFileInfo::exists(themesFolder() + QLatin1Char('/') + id + QStringLiteral(".json")); ++i)
            id = theme().id + QStringLiteral("-copy-%1").arg(i);
        QDir().mkpath(themesFolder());
        QFile f(themesFolder() + QLatin1Char('/') + id + QStringLiteral(".json"));
        if (!f.open(QIODevice::WriteOnly) || f.write(themeJson(t)) < 0) {
            m_window->active()->showMessage(tr("Cannot write %1: %2").arg(f.fileName(), f.errorString()), true);
            return;
        }
        f.close();
        fill();
        main->setCurrentIndex(main->findData(id));  // applies it
        openExternally(QUrl::fromLocalFile(f.fileName()));
    });

    v->addWidget(main);
    v->addWidget(pair);
    v->addWidget(tools);
    v->addWidget(hint(tr("Changes apply at once. Your own themes are JSON files in the themes folder; they are "
                         "reloaded as soon as you save them."),
                      box));
    return box;
}

QWidget* SettingsDialog::appearancePage()
{
    Page page(this);
    QSettings s;
    page.add(tr("Theme"), themeChooser());

    auto* language = new QComboBox(this);
    language->addItem(tr("Like the system"), QString());
    language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    language->addItem(QStringLiteral("Deutsch"), QStringLiteral("de"));
    language->setCurrentIndex(qMax(0, language->findData(s.value(QStringLiteral("view/language")).toString())));
    connect(language, &QComboBox::currentIndexChanged, this,
            [language] { QSettings().setValue(QStringLiteral("view/language"), language->currentData()); });
    language->setMaximumWidth(320);
    page.add(tr("Language"), language, tr("Takes effect the next time Tandem starts."));

    // Fonts: a button showing the font in itself; it opens the picker.
    auto fontRow = [this](const char* familyKey, const char* sizeKey, const QString& inherit, bool fixed) {
        auto* button = new QPushButton(this);
        button->setObjectName(QLatin1String(familyKey));
        button->setMaximumWidth(320);
        button->setStyleSheet(QStringLiteral("text-align: left; padding-left: 10px;"));
        auto show = [button, familyKey, sizeKey, inherit] {
            const QSettings s;
            const QString family = s.value(QLatin1String(familyKey)).toString();
            const int size = s.value(QLatin1String(sizeKey)).toInt();
            const QString sizeText = size ? tr("%1 pt").arg(size) : tr("default size");
            button->setText(QStringLiteral("%1  ·  %2").arg(family.isEmpty() ? inherit : family, sizeText));
            QFont f = family.isEmpty() ? QApplication::font() : QFont(family);
            f.setPointSizeF(QApplication::font().pointSizeF());
            button->setFont(f);
        };
        show();
        connect(button, &QPushButton::clicked, this, [=, this] {
            const QSettings s;
            auto* picker = new FontPicker(s.value(QLatin1String(familyKey)).toString(),
                                          s.value(QLatin1String(sizeKey)).toInt(), fixed, inherit, this);
            connect(picker, &FontPicker::changed, this, [=](const QString& family, int size) {
                QSettings st;
                st.setValue(QLatin1String(familyKey), family);
                st.setValue(QLatin1String(sizeKey), size);
                applyTheme(*qApp);  // tried out at once
                show();
            });
            picker->popupBelow(button);
        });
        return button;
    };
    page.add(tr("Font"), fontRow("view/fontFamily", "view/fontSize", tr("Like the desktop"), false),
             tr("Menus, dialogs and everything else."));
    page.add(tr("File list font"), fontRow("view/listFontFamily", "view/listFontSize", tr("Like the interface"), false));
    page.add(tr("Fixed-width font"), fontRow("view/monoFontFamily", "view/monoFontSize", tr("Like the desktop"), true),
             tr("The viewer, hex view and rename templates. Only fonts with letters of equal width are listed."));

    auto* scale = new QComboBox(this);
    scale->setObjectName(QStringLiteral("interfaceScale"));
    for (int pct : {90, 100, 110, 125, 150, 175, 200})
        scale->addItem(QStringLiteral("%1 %").arg(pct), pct);
    scale->setCurrentIndex(qMax(0, scale->findData(s.value(QStringLiteral("view/interfaceScale"), 100).toInt())));
    connect(scale, &QComboBox::currentIndexChanged, this, [this, scale] {
        QSettings().setValue(QStringLiteral("view/interfaceScale"), scale->currentData());
        applyTheme(*qApp);
    });
    scale->setMaximumWidth(320);
    page.add(tr("Interface size"), scale,
             tr("Text and icons everywhere. Only the file lists: Ctrl+= and Ctrl+−."));

    auto* icons = new QComboBox(this);
    icons->addItem(tr("Like the desktop (%1)").arg(IconCache::systemTheme()), QString());
    for (const IconTheme& it : std::as_const(m_window->m_iconThemes))
        icons->addItem(it.name == it.id ? it.name : QStringLiteral("%1  (%2)").arg(it.name, it.id), it.id);
    icons->setCurrentIndex(qMax(0, icons->findData(s.value(QStringLiteral("view/iconTheme")).toString())));
    connect(icons, &QComboBox::currentIndexChanged, this, [this, icons] { m_window->setIconTheme(icons->currentData().toString()); });
    icons->setMaximumWidth(320);
    page.add(tr("Icons"), icons);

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
        page.add(QString(), autoplay, tr("Otherwise they start with Space or the play button, in the viewer and the preview."));
    }

    auto toggle = [this](const QString& text, QAction* action) {
        auto* box = new QCheckBox(text, this);
        box->setChecked(action->isChecked());
        connect(box, &QCheckBox::toggled, this, [action](bool on) {
            if (action->isChecked() != on)
                action->trigger();
        });
        return box;
    };
    page.add(tr("In the file lists"), toggle(withKey(tr("Show hidden files"), "show-hidden-files"), m_window->m_hiddenAction));
    page.add(QString(), toggle(tr("Show Git status (changed, new, ignored files)"), m_window->m_actions.value(QStringLiteral("git"))));
    auto* colors = new QCheckBox(tr("Color file names by type"), this);
    colors->setObjectName(QStringLiteral("fileColors"));
    colors->setChecked(fileColorsEnabled());
    connect(colors, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("view/fileColors"), on);
        setFileColorsEnabled(on);
        m_window->repaintFileViews();
    });
    page.add(QString(), colors,
             tr("Programs, pictures, videos, music, archives and documents, in colours that suit the theme. Own "
                "rules go in a theme's \"files\" section."));
    auto* menu = new QCheckBox(withKey(tr("Show the menu bar"), "toggle-menu-bar"), this);
    menu->setChecked(m_window->menuBar()->isVisible());
    connect(menu, &QCheckBox::toggled, this, [this](bool on) {
        m_window->showMenuBar(on);
        QSettings().setValue(QStringLiteral("window/menuBar2"), on);
    });
    page.add(QString(), menu);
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
    return page.finish();
}

QWidget* SettingsDialog::behaviourPage()
{
    Page page(this);
    auto toggle = [this](const QString& text, QAction* action) {
        auto* box = new QCheckBox(text, this);
        box->setChecked(action->isChecked());
        connect(box, &QCheckBox::toggled, this, [action](bool on) {
            if (action->isChecked() != on)
                action->trigger();
        });
        return box;
    };
    page.add(tr("Keyboard"),
             toggle(tr("Arrow keys walk folders"), m_window->m_actions.value(QStringLiteral("arrowFolders"))),
             tr("→ enters the folder or archive under the cursor, ← goes up, like lynx or mc. → never opens a "
                "file."));
    page.add(QString(), toggle(tr("Modal keys (vim, yazi)"), m_window->m_actions.value(QStringLiteral("vim"))),
             tr("Letters are commands, as in vim and yazi: j k h l to move, v for visual mode, y x p to copy, cut "
                "and paste, d to trash, r to rename, a to create, t q for tabs, / to search, : for the palette. "
                "F1 lists them all. Typing no longer starts the quick search."));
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
                      }),
             QString());
    connect(sameDrive, &QCheckBox::toggled, this, [](bool on) {
        QSettings().setValue(QStringLiteral("input/dropMovesSameDrive"), on);
        FileView::setDropMoves(FileView::dropMoves(), on);
    });
    page.add(QString(), sameDrive,
             tr("Across drives it then copies, like most file managers. Shift always moves and Ctrl always copies; "
                "into archives and to or from servers it always copies."));
    page.add(tr("Notifications"),
             toggle(tr("Notify when long operations finish"), m_window->m_actions.value(QStringLiteral("notifications"))),
             tr("A desktop notification when a copy or move that took a while is done and Tandem isn't in front."));
    return page.finish();
}

// What opens at start, and the workspaces: named sets of both panels' tabs.
QWidget* SettingsDialog::startupPage()
{
    Page page(this);
    m_startup = new QComboBox(this);
    connect(m_startup, &QComboBox::activated, this, [this] {
        const QString choice = m_startup->currentData().toString();
        if (choice == QLatin1String("home"))
            Workspaces::setStartup(StartupMode::Home);
        else if (choice.startsWith(QLatin1String("workspace:")))
            Workspaces::setStartup(StartupMode::Workspace, choice.section(QLatin1Char(':'), 1).toInt());
        else
            Workspaces::setStartup(StartupMode::Session);
    });
    page.add(tr("When Tandem starts"), m_startup,
             tr("The window's size and place are always kept. Folders given on the command line open instead."));

    m_workspaces = new QTreeWidget(this);
    m_workspaces->setHeaderLabels({tr("Name"), tr("Folders (left  │  right)")});
    m_workspaces->setRootIsDecorated(false);
    m_workspaces->setMinimumHeight(180);
    m_workspaces->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_workspaces->setItemDelegateForColumn(1, new NoEditDelegate(m_workspaces));
    m_workspaces->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    connect(m_workspaces, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (m_fillingWorkspaces || column != 0)
            return;
        const int id = item->data(0, Qt::UserRole).toInt();
        const bool ok = Workspaces::rename(id, item->text(0));
        m_workspaceNote->setText(ok ? QString() : tr("Each workspace needs a name of its own."));
        m_window->installWorkspaceCommands();
        // Not from inside the item's own signal: refilling deletes it.
        QTimer::singleShot(0, this, [this, id] { fillWorkspaces(id); });
    });

    auto* buttons = new QWidget(this);
    auto* bh = new QHBoxLayout(buttons);
    bh->setContentsMargins(0, 0, 0, 0);
    auto* add = new QPushButton(tr("Save the open tabs"), buttons);
    auto* update = new QPushButton(tr("Update from the open tabs"), buttons);
    auto* rename = new QPushButton(tr("Rename"), buttons);
    auto* remove = new QPushButton(tr("Delete"), buttons);
    for (QPushButton* b : {add, update, rename, remove})
        bh->addWidget(b);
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

    page.add(tr("Workspaces"), m_workspaces);
    page.add(QString(), buttons,
             tr("A workspace is the tabs of both panels. Alt+W opens one, or saves the open tabs under a new name. "
                "Each workspace is also a command, so it can have a key on the Keys page."));
    m_workspaceNote = hint(QString(), this);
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
    Page page(this);
    m_pluginList = new QWidget(this);
    auto* v = new QVBoxLayout(m_pluginList);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    fillPlugins();
    page.add(tr("Plugins"), m_pluginList,
             tr("Plugins are programs that run with your rights: switch on only those you trust. One that changes "
                "is switched off until you switch it on again. Their commands appear in the context menu, under "
                "Tools › Plugins, in the command palette and on the Keys page."));

    auto* tools = new QWidget(this);
    auto* th = new QHBoxLayout(tools);
    th->setContentsMargins(0, 0, 0, 0);
    auto* folder = new QPushButton(tr("Open plugins folder"), tools);
    auto* reload = new QPushButton(tr("Reload"), tools);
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
    page.add(QString(), tools, tr("Own plugins go in %1, each in a folder with a plugin.json.").arg(pluginsFolder()));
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
    if (m_window->m_plugins.isEmpty())
        v->addWidget(hint(tr("No plugins installed."), m_pluginList));
    for (const Plugin& plugin : std::as_const(m_window->m_plugins)) {
        const PluginTrust trust = pluginTrust(plugin);
        auto* box = new QCheckBox(plugin.name, m_pluginList);
        box->setChecked(trust == PluginTrust::On);
        box->setEnabled(plugin.error.isEmpty());
        QStringList about;
        if (!plugin.error.isEmpty())
            about << tr("Can't be used: %1").arg(plugin.error);
        else if (trust == PluginTrust::Changed)
            about << tr("Changed since you switched it on: check it, then switch it on again.");
        if (!plugin.description.isEmpty())
            about << plugin.description;
        about << plugin.dir;
        // Its own settings, when it has some and is switched on.
        auto findSettings = [&plugin] {
            for (const PluginAction& a : plugin.actions)
                if (a.id == plugin.settings)
                    return &a;
            return static_cast<const PluginAction*>(nullptr);
        };
        if (const PluginAction* action = findSettings(); action && trust == PluginTrust::On) {
            auto* row = new QWidget(m_pluginList);
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            box->setParent(row);
            h->addWidget(box);
            auto* open = new QPushButton(tr("Settings…"), row);
            open->setToolTip(action->title);
            h->addWidget(open);
            h->addStretch(1);
            connect(open, &QPushButton::clicked, this, [this, plugin, a = *action] {
                m_window->runPluginAction(plugin, a, m_window->active());
            });
            v->addWidget(row);
        } else {
            v->addWidget(box);
        }
        QLabel* note = hint(about.join(QLatin1Char('\n')), m_pluginList);
        note->setContentsMargins(26, 0, 0, 6);
        v->addWidget(note);
        connect(box, &QCheckBox::toggled, this, [this, plugin](bool on) {
            setPluginEnabled(plugin, on);
            m_window->installPluginCommands();
            fillPlugins();
        });
    }
}

QWidget* SettingsDialog::toolsPage()
{
    Page page(this);
    // Default apps are mostly viewers: F4 gets an editor per kind of file.
    const std::pair<const char*, const char*> groups[] = {
        {"text", QT_TR_NOOP("Text and code")}, {"image", QT_TR_NOOP("Pictures")},
        {"video", QT_TR_NOOP("Videos")},       {"audio", QT_TR_NOOP("Music and sound")}};
    auto* editors = new QWidget(this);
    auto* form = new QFormLayout(editors);
    form->setContentsMargins(0, 0, 0, 0);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (const auto& [group, label] : groups)
        form->addRow(tr(label), editorBox(editors, QLatin1String(group)));
    page.add(withKey(tr("Editors"), "edit"), editors,
             tr("An app from the list (terminal apps open in the terminal below), or a command the file is "
                "added to. Other files open in their default app."));
    page.add(withKey(tr("Terminal"), "open-terminal-here"),
             programBox(this, QStringLiteral("tools/terminal"),
                        {QStringLiteral("kitty"), QStringLiteral("alacritty"), QStringLiteral("foot"), QStringLiteral("wezterm"),
                         QStringLiteral("ghostty"), QStringLiteral("konsole"), QStringLiteral("gnome-terminal"),
                         QStringLiteral("xfce4-terminal"), QStringLiteral("tilix"), QStringLiteral("xterm")},
                        tr("Found automatically")),
             tr("Also used for commands run with Ctrl+Enter and for $EDITOR."));
    page.add(tr("Comparing two files"),
             programBox(this, QStringLiteral("tools/diff"),
                        {QStringLiteral("meld"), QStringLiteral("kdiff3"), QStringLiteral("kompare"), QStringLiteral("diffuse")},
                        tr("Found automatically (else diff -u)")),
             tr("Used by the sync dialog's Enter."));
    auto* names = new QLineEdit(this);
    names->setPlaceholderText(tr("$EDITOR in your terminal"));
    names->setText(QSettings().value(QStringLiteral("tools/nameEditor")).toString());
    connect(names, &QLineEdit::editingFinished, this,
            [names] { QSettings().setValue(QStringLiteral("tools/nameEditor"), names->text().trimmed()); });
    page.add(withKey(tr("Renaming in an editor"), "rename-in-text-editor"), names,
             tr("A command that waits until you close the file; %f is the file with the names. Empty: $EDITOR "
                "in your terminal."));
    return page.finish();
}

QWidget* SettingsDialog::keysPage()
{
    auto* w = new QWidget(this);
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 4, 6, 4);
    m_keyFilter = new QLineEdit(w);
    m_keyFilter->setPlaceholderText(tr("Find a command or a key"));
    m_keyFilter->setClearButtonEnabled(true);
    v->addWidget(m_keyFilter);
    m_keys = new QTreeWidget(w);
    m_keys->setColumnCount(3);
    m_keys->setHeaderLabels({tr("Command"), tr("Keys"), tr("Modal keys")});
    m_keys->setRootIsDecorated(false);
    m_keys->setUniformRowHeights(true);
    m_keys->setAlternatingRowColors(true);
    m_keys->header()->setStretchLastSection(false);
    m_keys->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_keys->header()->resizeSection(1, 180);
    m_keys->header()->resizeSection(2, 110);
    v->addWidget(m_keys, 1);

    // The selected command's keys, each removable, and a field that adds one.
    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(new QLabel(tr("Keys:"), w));
    m_keyChips = new QWidget(w);
    auto* chips = new QHBoxLayout(m_keyChips);
    chips->setContentsMargins(0, 0, 0, 0);
    keyRow->addWidget(m_keyChips);
    m_keyEdit = new QKeySequenceEdit(w);
    m_keyEdit->setMaximumSequenceLength(1);
    m_keyEdit->setClearButtonEnabled(false);
    m_keyEdit->setToolTip(tr("Press a key to add it"));
    keyRow->addWidget(m_keyEdit, 1);
    m_keyReset = new QPushButton(tr("Default"), w);
    m_keyReset->setAutoDefault(false);
    keyRow->addWidget(m_keyReset);
    v->addLayout(keyRow);
    // Modal keys are typed: single keys or chains, several split by commas.
    m_modalRow = new QWidget(w);
    auto* modalRow = new QHBoxLayout(m_modalRow);
    modalRow->setContentsMargins(0, 0, 0, 0);
    modalRow->addWidget(new QLabel(tr("Modal keys:"), m_modalRow));
    m_modalEdit = new QLineEdit(m_modalRow);
    m_modalEdit->setPlaceholderText(tr("For example: g g, Home (Enter saves)"));
    modalRow->addWidget(m_modalEdit, 1);
    v->addWidget(m_modalRow);
    m_keyNote = hint(tr("Pick a command, then press a key to add it."), w);
    v->addWidget(m_keyNote);
    // Saved as text: anything this page does not cover can be written there.
    auto* file = hint(tr("Saved in %1").arg(tildePath(keysFilePath())), w);
    file->setObjectName(QStringLiteral("keysFile"));
    file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(file);
    auto* resetAll = new QPushButton(tr("Reset all keys"), w);
    resetAll->setAutoDefault(false);
    auto* bottom = new QHBoxLayout;
    bottom->addStretch(1);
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
    const QString q = m_keyFilter->text().trimmed();
    const bool modal = modalOn();
    m_keys->setColumnHidden(2, !modal);
    m_modalRow->setVisible(modal);
    m_keys->clear();
    QTreeWidgetItem* reselect = nullptr;
    auto add = [&](const QString& id, const QString& name, QAction* a) {
        const QString keys = a ? keysText(a->shortcuts()) : QString();
        const QString chains = modal ? modalText(id) : QString();
        if (!q.isEmpty() && !name.contains(q, Qt::CaseInsensitive) && !keys.contains(q, Qt::CaseInsensitive) &&
            !chains.contains(q, Qt::CaseInsensitive))
            return;
        auto* it = new QTreeWidgetItem(m_keys, {name, keys, chains});
        it->setData(0, Qt::UserRole, QVariant::fromValue(a));
        it->setData(0, Qt::UserRole + 1, id);
        // Changed ones in the accent colour, the default in the tooltip.
        if (a && a->shortcuts() != defaultKeys(a)) {
            it->setForeground(1, theme().accent);
            it->setToolTip(1, tr("Default: %1").arg(keysText(defaultKeys(a)).isEmpty() ? tr("none") : keysText(defaultKeys(a))));
        }
        if (modal && Keymap::instance().modalKeys(id)) {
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
            chip->setText(k.toString(QKeySequence::NativeText) + QStringLiteral("  ✕"));
            chip->setToolTip(tr("Remove %1").arg(k.toString(QKeySequence::NativeText)));
            chip->setAutoRaise(true);
            m_keyChips->layout()->addWidget(chip);
            chip->show();
            connect(chip, &QToolButton::clicked, this, [this, k] { removeKey(k); });
        }
    m_keyEdit->setEnabled(a != nullptr);
    m_modalEdit->setEnabled(!id.isEmpty());
    m_keyReset->setEnabled(!id.isEmpty());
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
