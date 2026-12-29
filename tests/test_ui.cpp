// Drives the real main window with keystrokes (run with QT_QPA_PLATFORM=offscreen).

#include "TestLaunchGuard.h"
#include "core/Archive.h"
#include "core/DirWatcher.h"
#include "core/FolderHistory.h"
#include "core/FolderViews.h"
#include "ui/DirTab.h"
#include "ui/KeyButton.h"
#include "core/Permissions.h"
#include "ui/JobManager.h"
#include "ui/JobsPanel.h"
#include "ui/PickWindow.h"
#include "ui/ShelfPanel.h"
#include "core/ServerFiles.h"
#include "core/Shelves.h"
#include "ui/DialogKeys.h"
#include "ui/Dialogs.h"
#include "ui/EditNames.h"
#include "ui/FileModel.h"
#include "ui/CommandBar.h"
#include "ui/SyncDialog.h"
#include "ui/Network.h"
#include "ui/PathBar.h"
#include "core/Backend.h"
#include "core/Keyring.h"
#include "core/Remote.h"
#include "TestBackend.h"
#include "SshServer.h"
#include "ui/AuthDialogs.h"
#include "ui/viewer/ImageView.h"
#include "ui/viewer/ViewerWindow.h"
#include "ui/ChecksumDialog.h"
#include "ui/DiskUsageDialog.h"
#include "ui/DuplicatesDialog.h"
#include "ui/FileView.h"
#include "ui/TextEditor.h"
#include "ui/ThumbGrid.h"
#include "core/DesktopApps.h"
#include "ui/FuzzyPopup.h"
#include "ui/Keymap.h"
#include "ui/KeyChordPopup.h"
#include "ui/DragData.h"
#include "ui/IconCache.h"
#include "ui/MainWindow.h"
#include "ui/MultiRenameDialog.h"
#include "ui/PermissionsDialog.h"
#include "ui/Portal.h"
#include "ui/SettingsDialog.h"
#include "ui/ServersDialog.h"
#include "core/Subnet.h"
#include "ui/BookmarksEditor.h"
#include "ui/CardList.h"
#include "core/Servers.h"
#include "ui/AboutDialog.h"
#include "core/TomlSettings.h"
#include "ui/ShortcutsDialog.h"
#include "ui/TrashDialog.h"
#include "ui/Panel.h"
#include "ui/PathBar.h"
#include "core/Plugins.h"
#include "ui/FileColors.h"
#include "ui/Theme.h"
#include "core/Workspaces.h"
#include "ui/viewer/ImageView.h"
#include "ui/viewer/ViewerWindow.h"

#include <QPlainTextEdit>

#include <fcntl.h>
#include <sys/stat.h>
#include <QFontDatabase>
#include <QMenuBar>
#include <QMimeData>
#include <QScrollBar>
#include <QStyle>

#include <QApplication>
#include <QFileOpenEvent>
#include <QLabel>
#include <QSlider>
#include <QComboBox>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QTabBar>
#include <QToolButton>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QImage>
#include <QImageReader>
#include <QCheckBox>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QListView>
#include <QListWidget>
#include <QKeySequenceEdit>
#include <QTreeWidget>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGraphicsDropShadowEffect>
#include <QMenu>
#include <QDialog>
#include <QLineEdit>
#include <thread>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <unistd.h>
#include <QHeaderView>
#include <QStandardItemModel>
#include <QTimer>
#include <QDialogButtonBox>
#include <QVBoxLayout>

using namespace tandem;

namespace {

void writeFile(const QString& path, const QByteArray& data)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

// Answers the next modal dialog once it is open.
QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
}

void answerNextDialog(std::function<void(QWidget*)> answer)
{
    auto attempt = std::make_shared<std::function<void(int)>>();
    *attempt = [answer, attempt](int tries) {
        QWidget* w = QApplication::activeModalWidget();
        if (!w) {
            if (tries > 0)
                QTimer::singleShot(20, [attempt, tries] { (*attempt)(tries - 1); });
            return;
        }
        answer(w);
    };
    QTimer::singleShot(20, [attempt] { (*attempt)(200); });
}

// Picks an entry from the next popup menu (searching submenus too).
void chooseFromNextMenu(const QString& text)
{
    QTimer::singleShot(50, [text] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        std::function<QAction*(QMenu*)> find = [&](QMenu* m) -> QAction* {
            for (QAction* a : m->actions()) {
                if (a->text() == text)
                    return a;
                if (a->menu())
                    if (QAction* sub = find(a->menu()))
                        return sub;
            }
            return nullptr;
        };
        QAction* a = find(menu);
        QVERIFY2(a, qPrintable(text));
        menu->close();
        a->trigger();
    });
}

void rightClick(QAbstractItemView* view, int row)
{
    const QPoint pos = view->visualRect(view->model()->index(row, 0)).center();
    QContextMenuEvent ev(QContextMenuEvent::Mouse, pos, view->viewport()->mapToGlobal(pos));
    QApplication::sendEvent(view->viewport(), &ev);
}

QByteArray readName(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void acceptDialog(QWidget* w)
{
    if (auto* box = qobject_cast<QMessageBox*>(w)) {
        box->button(QMessageBox::Yes)->click();
        return;
    }
    if (auto* d = qobject_cast<QDialog*>(w))
        d->accept();
}

}  // namespace

class TestUi : public QObject {
    Q_OBJECT

    QTemporaryDir m_tmp;
    std::unique_ptr<MainWindow> m_window;
    Panel* m_left = nullptr;
    Panel* m_right = nullptr;

    QString L(const QString& rel = {}) const { return m_tmp.filePath("left" + (rel.isEmpty() ? "" : "/" + rel)); }
    QString R(const QString& rel = {}) const { return m_tmp.filePath("right" + (rel.isEmpty() ? "" : "/" + rel)); }
    FileModel* leftModel() const { return m_left->tab()->model(); }
    FileModel* rightModel() const { return m_right->tab()->model(); }

    void moveCursorTo(Panel* p, const QString& name)
    {
        const int row = p->tab()->model()->rowOf(name);
        QVERIFY2(row >= 0, qPrintable(name));
        p->view()->setCurrentRow(row);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        setKeyringHooksForTests({});  // never the real keyring
        installTestLaunchGuard();      // never real apps
        QSettings().remove(QStringLiteral("dialogs"));  // sizes from earlier runs
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_tmp.filePath("config")));
        applyTheme(*qApp);
        DirWatcher::instance();
        registerBuiltinBackends();
        installAuthDialogs();
        FolderHistory::instance().setStoragePath(m_tmp.filePath("folders.tsv"));
        FolderViews::instance().setStoragePath(m_tmp.filePath("folder-views.json"));
        QSettings().clear();  // test mode keeps settings in ~/.qttest across runs: start clean
        QFile::remove(Keymap::instance().path());  // and key bindings

        QVERIFY(QDir().mkpath(L("sub/deep")));
        QVERIFY(QDir().mkpath(R()));
        writeFile(L("file1.txt"), "one");
        writeFile(L("file2.txt"), "two two");
        writeFile(L("file10.txt"), "ten ten ten");
        writeFile(L("photo.jpg"), QByteArray(5000, 'p'));
        writeFile(L("sub/inner.txt"), "inner");

        m_window = std::make_unique<MainWindow>(QStringList{L(), R()});
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
        m_left = m_window->findChild<Panel*>("leftPanel");
        m_right = m_window->findChild<Panel*>("rightPanel");
        QVERIFY(m_left && m_right);
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_COMPARE(rightModel()->path(), R());
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
    }

    // The offscreen platform does not reactivate the window after a dialog
    // closes (a real compositor does), so do it before every step.
    void init()
    {
        if (!m_window)
            return;
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        if (!m_right->isActive())
            m_left->view()->setFocus();
    }

    void listingIsSortedNaturally()
    {
        QStringList names;
        for (int r = 0; r < leftModel()->count(); ++r)
            names << leftModel()->entry(r)->name;
        QCOMPARE(names, QStringList({"..", "sub", "file1.txt", "file2.txt", "file10.txt", "photo.jpg"}));
    }

    void foldersFirstOption()
    {
        const SortSpec original = m_left->sortSpec();
        auto restore = qScopeGuard([&] {
            m_left->setSortSpec(original);
            m_left->view()->setFocus();
        });
        m_left->setSortSpec({SortColumn::Name, false});
        QAction* option = nullptr;
        for (auto* a : m_window->findChildren<QAction*>())
            if (a->property("commandId").toString() == "folders-first")
                option = a;
        QVERIFY(option);
        QVERIFY(option->isCheckable());
        option->trigger();
        QVERIFY(!m_left->sortSpec().foldersFirst);
        QVERIFY(m_right->sortSpec().foldersFirst);
        QVERIFY(!option->isChecked());
        QStringList names;
        for (int row = 0; row < leftModel()->count(); ++row)
            names << leftModel()->entry(row)->name;
        QCOMPARE(names, QStringList({"..", "file1.txt", "file2.txt", "file10.txt", "photo.jpg", "sub"}));
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());
        QVERIFY(option->isChecked());
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QVERIFY(!option->isChecked());
        option->trigger();
        QVERIFY(m_left->sortSpec().foldersFirst);
        QCOMPARE(leftModel()->entry(1)->name, QString("sub"));
    }

    // View › Equal panel widths splits the two file panels evenly.
    void equalPanelWidths()
    {
        auto* split = qobject_cast<QSplitter*>(m_left->parentWidget()->parentWidget());
        QVERIFY(split);
        const QList<int> before = split->sizes();
        auto restore = qScopeGuard([&] { split->setSizes(before); });
        QList<int> sizes = before;
        const int total = sizes[0] + sizes[1];
        sizes[0] = total / 3;
        sizes[1] = total - sizes[0];
        split->setSizes(sizes);
        QAction* equal = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "equal-panel-widths")
                equal = a;
        QVERIFY(equal);
        equal->trigger();
        QVERIFY(qAbs(split->sizes()[0] - split->sizes()[1]) <= 1);
    }

    // The Ext column is as wide as the longest extension in the folder.
    void extColumnFitsExtensions()
    {
        QHeaderView* h = m_left->view()->header();
        const QStringList layout = m_left->columnLayout();
        h->setSectionHidden(FileModel::ColExt, false);
        auto cleanup = qScopeGuard([&] {
            QFile::remove(L("notes.markdown"));
            m_left->setColumnLayout(layout);  // also what tab switches kept
        });
        m_left->view()->fitColumns();
        const int narrow = h->sectionSize(FileModel::ColExt);
        QVERIFY(narrow < h->fontMetrics().horizontalAdvance("markdown") + 24);
        writeFile(L("notes.markdown"), "md");
        QTRY_VERIFY(leftModel()->rowOf("notes.markdown") >= 0);
        QVERIFY(h->sectionSize(FileModel::ColExt) > narrow);
        QFile::remove(L("notes.markdown"));
        QTRY_VERIFY(leftModel()->rowOf("notes.markdown") < 0);
        m_left->refresh();
        QTRY_COMPARE(h->sectionSize(FileModel::ColExt), narrow);

        // Size likewise: as wide as the sizes shown ("4.88 KiB" here), up
        // to "999.9 MiB"; a folder of tiny files gets a narrower one.
        const int here = h->sectionSize(FileModel::ColSize);
        const QFontMetrics nfm(FileView::zoomed(theme().numberFont));
        QVERIFY(here < nfm.horizontalAdvance("999.9 MiB") + 24);
        QVERIFY(QDir().mkpath(L("tiny")));
        writeFile(L("tiny/a"), "1");
        auto removeTiny = qScopeGuard([&] { QDir(L("tiny")).removeRecursively(); });
        m_left->navigate(L("tiny"));
        QTRY_COMPARE(leftModel()->path(), L("tiny"));
        QTRY_VERIFY(h->sectionSize(FileModel::ColSize) < here);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_COMPARE(h->sectionSize(FileModel::ColSize), here);

        // A width saved by older versions is ignored, and none is saved.
        m_left->setColumnLayout({"name", "ext 300", "size 98", "modified 168"});
        QCOMPARE(h->sectionSize(FileModel::ColExt), narrow);
        QVERIFY(m_left->columnLayout().contains("ext"));

        // Each tab its own: a long extension in another tab doesn't widen this one.
        writeFile(L("sub/notes.markdown"), "md");
        auto removeNote = qScopeGuard([&] { QFile::remove(L("sub/notes.markdown")); });
        m_left->addTab(L("sub"));
        QTRY_COMPARE(m_left->path(), L("sub"));
        QTRY_VERIFY(h->sectionSize(FileModel::ColExt) > narrow);
        m_left->selectSlot(1);
        QTRY_COMPARE(m_left->path(), L());
        QTRY_COMPARE(h->sectionSize(FileModel::ColExt), narrow);
        m_left->selectSlot(2);
        QTRY_COMPARE(m_left->path(), L("sub"));
        m_left->closeCurrentTab();
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L()}));
    }

    // A middle click closes a tab, as a double click does.
    void middleClickClosesTab()
    {
        m_left->addTab(L("sub"), false);
        QTRY_COMPARE(m_left->tabPaths().size(), 2);
        auto* bar = m_left->findChild<QTabBar*>();
        QVERIFY(bar);
        QVERIFY(bar->tabToolTip(1).contains(L("sub")));
        QTest::mouseClick(bar, Qt::MiddleButton, {}, bar->tabRect(1).center());
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L()}));
    }

    void enterAndLeaveFolder()
    {
        moveCursorTo(m_left, "sub");
        QTest::keyClick(m_left->view(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        QTest::keyClick(m_left->view(), Qt::Key_Backspace);
        QTRY_COMPARE(leftModel()->path(), L());
        QCOMPARE(m_left->currentName(), QString("sub"));  // cursor returns to where we came from
        QTest::keyClick(m_left->view(), Qt::Key_Left, Qt::AltModifier);  // history back
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        QTest::keyClick(m_left->view(), Qt::Key_Backspace);
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void arrowKeysWalkFolders()
    {
        moveCursorTo(m_left, "sub");
        QTest::keyClick(m_left->view(), Qt::Key_Right);
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        QTest::keyClick(m_left->view(), Qt::Key_Left);
        QTRY_COMPARE(leftModel()->path(), L());
        QCOMPARE(m_left->currentName(), QString("sub"));

        // → on a file does nothing: no app is started.
        QSignalSpy launched(m_left, &Panel::openFileRequested);
        moveCursorTo(m_left, "file1.txt");
        QTest::keyClick(m_left->view(), Qt::Key_Right);
        QTest::qWait(50);
        QCOMPARE(launched.size(), 0);
        QCOMPARE(leftModel()->path(), L());

        // Switched off, the arrows are inert again.
        m_left->setArrowFolders(false);
        moveCursorTo(m_left, "sub");
        QTest::keyClick(m_left->view(), Qt::Key_Right);
        QTest::qWait(50);
        QCOMPARE(leftModel()->path(), L());
        m_left->setArrowFolders(true);
    }

    // Text on the accent (primary buttons, selections) stays readable in
    // Tandem's own themes: at least 4.5:1, as WCAG asks for normal text.
    void ownThemesContrast()
    {
        auto luminance = [](const QColor& c) {
            auto ch = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * ch(c.redF()) + 0.7152 * ch(c.greenF()) + 0.0722 * ch(c.blueF());
        };
        auto restore = qScopeGuard([] {
            QSettings().remove("view/theme");
            applyTheme(*qApp);
        });
        for (const char* id : {"tandem-dark", "tandem-light"}) {
            QSettings().setValue("view/theme", id);
            applyTheme(*qApp);
            QCOMPARE(theme().id, QString(id));
            const double a = luminance(theme().accent), b = luminance(theme().accentText);
            const double ratio = (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
            QVERIFY2(ratio >= 4.5, qPrintable(QString("%1: %2:1").arg(id).arg(ratio, 0, 'f', 2)));
        }
    }

    void themes()
    {
        // Every shipped theme loads, and the list knows light from dark.
        const QList<ThemeInfo> all = availableThemes();
        QVERIFY(all.size() >= 16);
        for (const ThemeInfo& i : all) {
            if (i.id.startsWith("tandem-"))
                continue;
            Theme t;
            QString error;
            QVERIFY2(loadThemeFile(":/themes/" + i.id + ".json", t, &error), qPrintable(i.id + ": " + error));
            QCOMPARE(t.dark, t.base.lightness() < 128);
        }

        // A few colours are enough; the rest follow them, unknown keys are ignored.
        QTemporaryDir tmp;
        writeFile(tmp.filePath("mini.json"),
                  "{\"colors\": {\"base\": \"#ffffff\", \"text\": \"#000000\", \"accent\": \"#ff0000\","
                  " \"glow\": \"#123456\"}, \"future\": true}");
        Theme mini;
        QVERIFY(loadThemeFile(tmp.filePath("mini.json"), mini));
        QCOMPARE(mini.id, QString("mini"));
        QVERIFY(!mini.dark);  // told by the background
        QCOMPARE(mini.accent, QColor("#ff0000"));
        QCOMPARE(mini.cursorActive, QColor(255, 0, 0, 50));
        QVERIFY(mini.dimText != mini.text);
        writeFile(tmp.filePath("broken.json"), "{ nope");
        QVERIFY(!loadThemeFile(tmp.filePath("broken.json"), mini));

        // Switching restyles what is already shown.
        QDir().mkpath(QFileInfo(themesFolder()).path());
        auto restore = qScopeGuard([] {
            QSettings().remove("view/theme");
            applyTheme(*qApp);
        });
        QLabel label;
        setThemeStyle(&label, "color: @accent;");
        QSignalSpy changed(&ThemeNotifier::instance(), &ThemeNotifier::changed);
        QSettings().setValue("view/theme", "nord");
        applyTheme(*qApp);
        QCOMPARE(theme().id, QString("nord"));
        QCOMPARE(changed.size(), 1);
        QVERIFY2(label.styleSheet().contains("rgba(136,192,208"), qPrintable(label.styleSheet()));

        // An own file with a shipped theme's name replaces it, and saving it applies it.
        QDir().mkpath(themesFolder());
        QTest::qWait(300);  // the new folder is noticed and watched
        const QString own = themesFolder() + "/nord.json";
        auto removeOwn = qScopeGuard([own] { QFile::remove(own); });
        writeFile(own, "{\"name\": \"My Nord\", \"dark\": true, \"colors\": {\"accent\": \"#00ff00\"}}");
        QTRY_COMPARE(theme().name, QString("My Nord"));  // picked up by watching the folder
        QVERIFY(label.styleSheet().contains("rgba(0,255,0"));
    }

    // macOS hands a folder (Finder's Open With, Default Folder X) or a file
    // to the running app: a new tab on it; a file gets the cursor.
    void openFromSystem()
    {
        QVERIFY(QDir().mkpath(L("handed")));
        writeFile(L("handed/note.txt"), "n");
        writeFile(L("handed/note.1.txt"), "n");
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        const int tabs = int(m_left->tabPaths().size());
        auto cleanup = qScopeGuard([&] {
            while (m_left->tabPaths().size() > tabs)
                m_left->closeCurrentTab();
            m_left->navigate(L());
            QDir(L("handed")).removeRecursively();
        });
        QFileOpenEvent folder(L("handed") + "/");
        QCoreApplication::sendEvent(qApp, &folder);
        QTRY_COMPARE(m_left->tabPaths().size(), tabs + 1);
        QTRY_COMPARE(leftModel()->path(), L("handed"));

        QFileOpenEvent same(L("handed/note.1.txt"));
        QCoreApplication::sendEvent(qApp, &same);
        QTRY_COMPARE(m_left->currentPath(), L("handed/note.1.txt"));
        QCOMPARE(m_left->tabPaths().size(), tabs + 1);

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QFileOpenEvent file(L("handed/note.txt"));
        QCoreApplication::sendEvent(qApp, &file);
        QTRY_COMPARE(leftModel()->path(), L("handed"));
        QTRY_COMPARE(m_left->currentPath(), L("handed/note.txt"));
    }

    void paletteBoldMatchKeepsWholeTitle()
    {
        // Matched letters are bold and wider: the rest of a title beside a
        // subtitle was wrapped out of sight ("Stash:" for "Stash: start").
        const QList<PopupItem> items{{.title = QStringLiteral("Stash: start"), .subtitle = QStringLiteral(" ")}};
        PopupModel model;
        QListView view;
        view.resize(500, 60);
        const auto ink = [&](QList<int> positions) {
            model.set(&items, {{0, positions, {}}});
            QStyleOptionViewItem opt;
            opt.initFrom(&view);
            opt.rect = QRect(0, 0, 500, 40);
            QImage img(500, 40, QImage::Format_ARGB32);
            img.fill(Qt::transparent);
            QPainter p(&img);
            PopupDelegate(&view).paint(&p, opt, model.index(0));
            p.end();
            int n = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    n += qAlpha(img.pixel(x, y)) > 128;
            return n;
        };
        const int plain = ink({});
        QVERIFY(plain > 0);
        QVERIFY2(ink({0, 1, 2, 3, 4}) >= plain, "part of the title is missing");
    }

    // A plugin: switched on in Settings, it becomes a command; its answer marks a file.
    void pluginCommand()
    {
        const QString dir = pluginsFolder() + "/marker";
        QVERIFY(QDir().mkpath(dir));
        auto cleanup = qScopeGuard([dir] { QDir(dir).removeRecursively(); });
        writeFile(dir + "/plugin.json",
                  "{\"name\": \"Marker\", \"actions\": [{\"title\": \"Mark the second\", "
                  "\"run\": [\"sh\", \"-c\", \"echo '{\\\"select\\\": [\\\"file2.txt\\\"], "
                  "\\\"message\\\": \\\"marked\\\"}'\"]}], \"settings\": \"mark-the-second\"}");

        SettingsDialog settings(m_window.get());
        settings.showPage(5);
        auto* reload = [&] {
            for (auto* b : settings.findChildren<QPushButton*>())
                if (b->text() == tr("Reload"))
                    return b;
            return static_cast<QPushButton*>(nullptr);
        }();
        QVERIFY(reload);
        reload->click();
        QCheckBox* box = nullptr;
        QTRY_VERIFY((box = [&] {
            for (auto* c : settings.findChildren<QCheckBox*>())
                if (c->text() == "Marker" && !c->isHidden())
                    return c;
            return static_cast<QCheckBox*>(nullptr);
        }()));
        QVERIFY(!box->isChecked());  // off until switched on
        const auto settingsButton = [&] {
            for (auto* b : settings.findChildren<QPushButton*>())
                if (b->text() == tr("Settings…") && !b->isHidden())
                    return b;
            return static_cast<QPushButton*>(nullptr);
        };
        QVERIFY(!settingsButton());  // a plugin that is off runs nothing
        box->setChecked(true);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        moveCursorTo(m_left, "file1.txt");
        QPushButton* own = nullptr;
        QTRY_VERIFY((own = settingsButton()));  // its own settings: runs the action named
        own->click();
        QTRY_VERIFY(leftModel()->markedNames().contains("file2.txt"));
        leftModel()->markAll(false);
        settings.close();

        QAction* command = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "plugin-marker-mark-the-second")
                command = a;
        QVERIFY(command);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        moveCursorTo(m_left, "file1.txt");  // something to run on
        command->trigger();
        QTRY_VERIFY(leftModel()->markedNames().contains("file2.txt"));
        leftModel()->markAll(false);

        // Changing the plugin switches it off again.
        writeFile(dir + "/plugin.json", "{\"actions\": [{\"title\": \"Other\", \"run\": \"true\"}]}");
        bool reloaded = false;
        SettingsDialog again(m_window.get());
        for (auto* b : again.findChildren<QPushButton*>())
            if (b->text() == tr("Reload"))
                b->click();
        QTRY_VERIFY((reloaded = std::none_of(m_window->actions().cbegin(), m_window->actions().cend(), [](QAction* a) {
                         return a->property("commandId").toString().startsWith("plugin-marker");
                     })));
    }

    // Workspaces: Alt+W saves the open tabs under a new name; the workspace's
    // own command brings them back in place of the tabs open then.
    void workspaces()
    {
        auto restore = qScopeGuard([this] {
            for (const Workspace& w : Workspaces::all())
                Workspaces::remove(w.id);
            Workspaces::setStartup(StartupMode::Session);
            m_left->replaceTabs({L()}, 0);
            m_right->replaceTabs({R()}, 0);
            QTRY_COMPARE(leftModel()->path(), L());
            QTRY_COMPARE(rightModel()->path(), R());
            m_left->view()->setFocus();
        });
        m_left->replaceTabs({L(), L("sub")}, 1, {1, 4});
        m_right->replaceTabs({R()}, 0);
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());

        auto visiblePopup = [this] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    return p;
            return static_cast<FuzzyPopup*>(nullptr);
        };
        QTest::keyClick(m_right->view(), Qt::Key_W, Qt::AltModifier);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY((popup = visiblePopup()));
        QTest::keyClicks(QApplication::focusWidget(), "Project");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->title.contains("Project"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(Workspaces::byName("Project"));
        const Workspace saved = *Workspaces::byName("Project");
        QCOMPARE(saved.left.paths, QStringList({L(), L("sub")}));
        QCOMPARE(saved.left.numbers, QList<int>({1, 4}));
        QCOMPARE(saved.left.current, 1);
        QCOMPARE(saved.right.paths, QStringList({R()}));
        QVERIFY(saved.rightActive);

        // Its own command, for the palette and a key.
        auto command = [this](int id) {
            for (QAction* a : m_window->actions())
                if (a->property("commandId").toString() == QString("workspace-%1").arg(id))
                    return a;
            return static_cast<QAction*>(nullptr);
        };
        QAction* open = command(saved.id);
        QVERIFY(open);
        QCOMPARE(open->text(), QString("Project"));

        m_left->replaceTabs({R()}, 0);
        m_right->replaceTabs({L(), R(), L("sub")}, 2);
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        open->trigger();
        QCOMPARE(m_left->tabPaths(), QStringList({L(), L("sub")}));
        QCOMPARE(m_left->tabSlots(), QList<int>({1, 4}));
        QCOMPARE(m_left->currentTabIndex(), 1);
        QCOMPARE(m_right->tabPaths(), QStringList({R()}));  // replaced, not added to
        QTRY_VERIFY(m_right->isActive());
        QTRY_COMPARE(leftModel()->path(), L("sub"));

        // Alt+W, Ctrl+S: the open tabs in its place.
        m_right->replaceTabs({R(), L()}, 1);
        QTRY_COMPARE(rightModel()->path(), L());
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());
        QTest::keyClick(m_right->view(), Qt::Key_W, Qt::AltModifier);
        QTRY_VERIFY((popup = visiblePopup()));
        QTest::keyClicks(QApplication::focusWidget(), "Project");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->title == "Project");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(!popup->isVisible());
        QCOMPARE(Workspaces::all().size(), 1);
        QCOMPARE(Workspaces::byId(saved.id)->right.paths, QStringList({R(), L()}));
        Workspaces::save(saved);  // as it was, for what follows
        m_right->replaceTabs({R()}, 0);
        QTRY_COMPARE(rightModel()->path(), R());

        // Settings › Startup: renamed in place, the command follows; deleted, it goes.
        {
            SettingsDialog settings(m_window.get());
            settings.showPage(2);
            QTreeWidget* list = nullptr;
            for (auto* t : settings.findChildren<QTreeWidget*>())
                if (t->topLevelItemCount() == 1 && t->topLevelItem(0)->text(0) == "Project")
                    list = t;
            QVERIFY(list);
            list->topLevelItem(0)->setText(0, "Renamed");
            QTRY_COMPARE(Workspaces::byId(saved.id)->name, QString("Renamed"));
            QTRY_VERIFY(command(saved.id) && command(saved.id)->text() == "Renamed");

            QComboBox* startup = nullptr;
            for (auto* c : settings.findChildren<QComboBox*>())
                if (c->findData(QString("workspace:%1").arg(saved.id)) >= 0)
                    startup = c;
            QVERIFY(startup);
            QCOMPARE(startup->currentData().toString(), QString("session"));  // the default
            startup->setCurrentIndex(startup->findData(QString("workspace:%1").arg(saved.id)));
            emit startup->activated(startup->currentIndex());
            QCOMPARE(Workspaces::startupMode(), StartupMode::Workspace);
        }

        // At start: the workspace, unless folders are given; or home in both panels.
        auto startedWith = [](const QStringList& args) {
            const auto titles = Keymap::actionTitle;  // a window sets it to its own
            auto restore = qScopeGuard([titles] { Keymap::actionTitle = titles; });
            MainWindow other(args);
            Panel* l = other.findChild<Panel*>("leftPanel");
            Panel* r = other.findChild<Panel*>("rightPanel");
            return QStringList{l->tabPaths().join(","), r->tabPaths().join(","), r->isActive() ? "right" : "left"};
        };
        QCOMPARE(startedWith({}), QStringList({L() + "," + L("sub"), R(), "right"}));
        QCOMPARE(startedWith({L("sub")}), QStringList({L("sub"), R(), "right"}));
        Workspaces::setStartup(StartupMode::Home);
        QCOMPARE(startedWith({}), QStringList({QDir::homePath(), QDir::homePath(), "left"}));

        {
            SettingsDialog settings(m_window.get());
            QPushButton* remove = nullptr;
            QTreeWidget* list = nullptr;
            for (auto* b : settings.findChildren<QPushButton*>())
                if (b->text() == "Delete")
                    remove = b;
            for (auto* t : settings.findChildren<QTreeWidget*>())
                if (t->topLevelItemCount() == 1 && t->topLevelItem(0)->text(0) == "Renamed")
                    list = t;
            QVERIFY(remove && list);
            list->setCurrentItem(list->topLevelItem(0));
            remove->click();
            QVERIFY(Workspaces::all().isEmpty());
            QVERIFY(!command(saved.id));
        }
    }

    // Several archives at once: each unpacked next to itself, several
    // top-level items in a folder of their own.
    void unpackSeveralHere()
    {
        QTemporaryDir tmp;
        QVERIFY(QDir().mkpath(tmp.filePath("one/a")));
        writeFile(tmp.filePath("one/a/x.txt"), "x");
        writeFile(tmp.filePath("y.txt"), "y");
        writeFile(tmp.filePath("z.txt"), "z");
        for (auto [sources, archive] : {std::pair{QStringList{tmp.filePath("one/a")}, QString("first.zip")},
                                        std::pair{QStringList{tmp.filePath("y.txt"), tmp.filePath("z.txt")}, QString("second.tar.gz")}}) {
            PackJob job(sources, L(archive));
            QSignalSpy done(&job, &Job::finished);
            job.start();
            QVERIFY(done.wait(5000));
        }
        auto cleanup = qScopeGuard([this] {
            for (const char* n : {"first.zip", "second.tar.gz", "a", "second"})
                QFileInfo(L(n)).isDir() ? (void)QDir(L(n)).removeRecursively() : (void)QFile::remove(L(n));
        });
        m_left->navigate(L());
        QTRY_VERIFY(leftModel()->rowOf("second.tar.gz") >= 0);
        leftModel()->setMarkedNames({"first.zip", "second.tar.gz"});
        m_left->view()->setFocus();
        QAction* here = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "unpack-here")
                here = a;
        QVERIFY(here);
        here->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(L("a/x.txt")), 10000);             // one item: as it is
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(L("second/z.txt")), 10000);        // several: own folder
        QVERIFY(QFile::exists(L("second/y.txt")));
    }

    void fileColorsAndFading()
    {
        auto restore = qScopeGuard([] {
            setFileColorsEnabled(false);
            FileView::setInactiveDim(0);
            QSettings().remove("view/theme");
            applyTheme(*qApp);
        });
        QSettings().setValue("view/theme", "nord");
        applyTheme(*qApp);
        auto entry = [](const QString& name, uint32_t mode = S_IFREG | 0644, bool dir = false) {
            FileEntry e;
            e.name = name;
            e.mode = mode;
            e.isDir = dir;
            return e;
        };
        QVERIFY(!fileColor(entry("a.jpg")));  // off unless switched on
        setFileColorsEnabled(true);
        QCOMPARE(*fileColor(entry("a.JPG")), QColor("#b48ead"));
        QCOMPARE(*fileColor(entry("b.tar.gz")), QColor("#bf616a"));
        QCOMPARE(*fileColor(entry("run", S_IFREG | 0755)), QColor("#a3be8c"));
        QCOMPARE(*fileColor(entry("song.flac", S_IFREG | 0755)), QColor("#8fbcbb"));  // the name wins over the x bit
        QVERIFY(!fileColor(entry("notes.txt")));
        QVERIFY(!fileColor(entry("Pictures", S_IFDIR | 0755, true)));

        // A theme's own rules come first; kinds it leaves out are simply not coloured.
        QTemporaryDir tmp;
        QDir().mkpath(themesFolder());
        const QString own = themesFolder() + "/rules.json";
        auto removeOwn = qScopeGuard([own] { QFile::remove(own); });
        writeFile(own, "{\"colors\": {\"base\": \"#000000\"}, \"files\": {\"*.txt\": \"#123456\", "
                       "\"image\": \"#654321\"}}");
        QSettings().setValue("view/theme", "rules");
        applyTheme(*qApp);
        QCOMPARE(*fileColor(entry("notes.txt")), QColor("#123456"));
        QCOMPARE(*fileColor(entry("a.png")), QColor("#654321"));
        QVERIFY(!fileColor(entry("b.zip")));

        // Only the panel that isn't active fades.
        FileView::setInactiveDim(0.3);
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QCOMPARE(m_left->view()->fade(), 0.0);
        QCOMPARE(m_right->view()->fade(), 0.3);
    }

    void activeHeaderHighlight()
    {
        auto restore = qScopeGuard([this] {
            FileView::setHighlightActiveHeader(true);
            QSettings().remove("view/highlightActiveHeader");
            m_left->updateActiveStyle();
            m_right->updateActiveStyle();
            m_left->view()->setFocus();
            (void)QTest::qWaitFor([this] { return m_left->isActive(); }, 2000);
        });
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QVERIFY(!m_right->isActive());

        auto* leftPath = m_left->findChild<QWidget*>("panelHeader");
        auto* rightPath = m_right->findChild<QWidget*>("panelHeader");
        QVERIFY(leftPath && rightPath);
        auto styleOf = [](QWidget* w) { return w->property("tandemStyle").toString(); };

        // Default: active panel's path and column headers are highlighted; inactive panel's are quiet.
        QVERIFY(FileView::highlightActiveHeader());
        QVERIFY(styleOf(leftPath).contains("#panelHeader { background: @accent; }"));
        QVERIFY(styleOf(m_left->view()->header()).contains("QHeaderView { background: @text;"));
        QVERIFY(styleOf(rightPath).contains("#panelHeader { background: @header; }"));
        QVERIFY(styleOf(m_right->view()->header()).contains("QHeaderView { background: @header;"));

        // Turning the Appearance checkbox off switches both headers on the active panel to the quiet style live.
        SettingsDialog dlg(m_window.get());
        auto* box = dlg.findChild<QCheckBox*>("activeHeader");
        QVERIFY(box);
        QVERIFY(box->isChecked());
        box->setChecked(false);
        QVERIFY(!FileView::highlightActiveHeader());
        QCOMPARE(QSettings().value("view/highlightActiveHeader").toBool(), false);
        QVERIFY(styleOf(leftPath).contains("#panelHeader { background: @header; }"));
        QVERIFY(styleOf(m_left->view()->header()).contains("QHeaderView { background: @header;"));
        QVERIFY(styleOf(rightPath).contains("#panelHeader { background: @header; }"));
        QVERIFY(styleOf(m_right->view()->header()).contains("QHeaderView { background: @header;"));

        // Switching the active panel keeps both panels' headers quiet.
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());
        QVERIFY(styleOf(rightPath).contains("#panelHeader { background: @header; }"));
        QVERIFY(styleOf(m_right->view()->header()).contains("QHeaderView { background: @header;"));

        // Turning it back on highlights the active panel's headers again.
        box->setChecked(true);
        QVERIFY(FileView::highlightActiveHeader());
        QCOMPARE(QSettings().value("view/highlightActiveHeader").toBool(), true);
        QVERIFY(styleOf(rightPath).contains("#panelHeader { background: @accent; }"));
        QVERIFY(styleOf(m_right->view()->header()).contains("QHeaderView { background: @text;"));
        QVERIFY(styleOf(leftPath).contains("#panelHeader { background: @header; }"));
        QVERIFY(styleOf(m_left->view()->header()).contains("QHeaderView { background: @header;"));
    }

    // Ctrl+= / Ctrl+wheel / Ctrl+0: bigger rows in both lists, remembered.
    void listZoom()
    {
        auto restore = qScopeGuard([this] { m_window->setZoom(false, 100); });
        m_left->view()->setFocus();
        auto* percent = m_left->findChild<QLabel*>("zoomPercent");
        auto* other = m_right->findChild<QLabel*>("zoomPercent");
        auto* slider = m_left->findChild<QSlider*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(percent && other && slider);
        QCOMPARE(percent->text(), "100%");
        slider->setValue(95);
        QCOMPARE(percent->text(), "95%");
        QCOMPARE(other->text(), "95%");
        slider->setValue(100);
        const int row = m_left->view()->sizeHintForRow(0);
        QTest::keyClick(m_left->view(), Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(FileView::listZoom(), 100 + FileView::kZoomStep);
        QCOMPARE(percent->text(), "110%");
        QTRY_VERIFY(m_left->view()->sizeHintForRow(0) > row);
        QTRY_VERIFY(m_right->view()->sizeHintForRow(0) > row);
        QCOMPARE(QSettings().value("view/listZoom").toInt(), 110);
        QTest::keyClick(m_left->view(), Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(FileView::listZoom(), 100);
        QTRY_COMPARE(m_left->view()->sizeHintForRow(0), row);
    }

    // Fonts from the settings: the interface, the lists (on top of it), fixed width.
    void fonts()
    {
        auto restore = qScopeGuard([] {
            QSettings s;
            for (const char* k : {"view/fontFamily", "view/fontSize", "view/listFontFamily", "view/listFontSize",
                                  "view/monoFontFamily", "view/monoFontSize"})
                s.remove(k);
            applyTheme(*qApp);
        });
        const QString family = QFontDatabase::families().value(0);
        QSettings s;
        s.setValue("view/fontSize", 13);
        s.setValue("view/listFontFamily", family);
        s.setValue("view/monoFontSize", 15);
        applyTheme(*qApp);
        QCOMPARE(QApplication::font().pointSizeF(), 13.0);
        QCOMPARE(theme().listFont.family(), family);
        QCOMPARE(theme().listFont.pointSizeF(), 13.0);  // the size comes from the interface font
        QCOMPARE(monoFont().pointSizeF(), 15.0);
        QVERIFY(QFontInfo(monoFont()).fixedPitch());
    }

    // Interface size: fonts and icons, applied at once, inside Tandem.
    void interfaceSize()
    {
        auto restore = qScopeGuard([] {
            QSettings().remove("view/interfaceScale");
            applyTheme(*qApp);
        });
        const double font = QApplication::font().pointSizeF();
        const int icon = QApplication::style()->pixelMetric(QStyle::PM_SmallIconSize);
        QSettings().setValue("view/interfaceScale", 150);
        applyTheme(*qApp);
        QCOMPARE(interfaceScale(), 1.5);
        QCOMPARE(QApplication::font().pointSizeF(), font * 1.5);
        QCOMPARE(QApplication::style()->pixelMetric(QStyle::PM_SmallIconSize), qRound(icon * 1.5));
        QSettings().setValue("view/interfaceScale", 100);
        applyTheme(*qApp);
        QCOMPARE(QApplication::font().pointSizeF(), font);
        QVERIFY(qEnvironmentVariableIsEmpty("QT_SCALE_FACTOR"));
    }

    // The Bookmarks menu lists bookmarks with their keys, and pins; a click goes there.
    void bookmarksMenu()
    {
        FolderHistory& h = FolderHistory::instance();
        QTRY_VERIFY(h.isLoaded());
        h.setBookmark(L("sub"), "zs");
        h.setPinned(R(), true);
        auto restore = qScopeGuard([&h, this] {
            h.setPinned(L("sub"), false);
            h.setPinned(R(), false);
        });
#ifdef Q_OS_MACOS
        // Text after a tab would become a real shortcut in the macOS menu bar.
        const QString subText = "sub   (zs)";
#else
        const QString subText = "sub\tzs";
#endif
        QMenu* menu = nullptr;
        for (QAction* a : m_window->menuBar()->actions())
            if (a->menu() && a->text().remove('&') == "Bookmarks")
                menu = a->menu();
        QVERIFY(menu);
        emit menu->aboutToShow();
        QAction* sub = nullptr;
        bool pinned = false;
        for (QAction* a : menu->actions()) {
            if (a->text() == subText)
                sub = a;
            pinned |= a->text() == baseName(R());
        }
        QVERIFY(sub);
        QVERIFY(pinned);
#ifdef Q_OS_MACOS
        for (QAction* a : menu->actions())
            QVERIFY2(!a->text().contains('\t'), qPrintable(a->text()));
#endif
        emit menu->aboutToShow();  // filled anew, not twice
        int count = 0;
        for (QAction* a : menu->actions())
            count += a->text() == subText;
        QCOMPARE(count, 1);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        for (QAction* a : menu->actions())
            if (a->text() == subText)
                a->trigger();
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Rows: dates people read at a glance, folders with item counts, no Ext/Attributes columns.
    void rowsAtAGlance()
    {
        const QDateTime now(QDate(2026, 11, 4), QTime(15, 0));
        auto at = [&](int days, int h, int m) { return QDateTime(now.date().addDays(days), QTime(h, m)).toSecsSinceEpoch(); };
        QCOMPARE(FileModel::relativeDate(now.toSecsSinceEpoch() - 20, now), QString("just now"));
        QCOMPARE(FileModel::relativeDate(now.toSecsSinceEpoch() - 12 * 60, now), QString("12 min ago"));
        QVERIFY(FileModel::relativeDate(at(0, 9, 5), now).startsWith("Today "));
        QVERIFY(FileModel::relativeDate(at(-1, 9, 5), now).startsWith("Yesterday "));
        QVERIFY(FileModel::relativeDate(at(-3, 9, 5), now).contains(QLocale().toString(QTime(9, 5), QLocale::ShortFormat)));
        QCOMPARE(FileModel::relativeDate(at(-30, 9, 5), now), QLocale().toString(now.date().addDays(-30), "d MMM"));
        QCOMPARE(FileModel::relativeDate(QDateTime(QDate(2024, 3, 2), QTime(1, 0)).toSecsSinceEpoch(), now),
                 QLocale().toString(QDate(2024, 3, 2), "d MMM yyyy"));

        // A local folder: its subfolders say how many items they hold.
        QVERIFY(QDir().mkpath(L("counted/a")));
        writeFile(L("counted/x.txt"), "x");
        writeFile(L("counted/.hidden"), "h");
        auto cleanup = qScopeGuard([this] { QDir(L("counted")).removeRecursively(); });
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_VERIFY(leftModel()->rowOf("counted") >= 0);  // the watcher reports the new folder
        const int row = leftModel()->rowOf("counted");
        leftModel()->data(leftModel()->index(row, FileModel::ColSize), Qt::DisplayRole);  // asks for the count
        QTRY_COMPARE(leftModel()->data(leftModel()->index(row, FileModel::ColSize), Qt::DisplayRole).toString(),
                     QString("2 items"));  // hidden files aren't counted while they're hidden

        // The type leads each row; attributes can come back from the header menu.
        QVERIFY(!m_left->view()->isColumnHidden(FileModel::ColExt));
        QCOMPARE(m_left->view()->header()->visualIndex(FileModel::ColExt), 0);
        QVERIFY(m_left->view()->isColumnHidden(FileModel::ColAttr));
        // Dragged elsewhere, it is still there after a restart.
        QHeaderView* h = m_left->view()->header();
        h->moveSection(h->visualIndex(FileModel::ColExt), 2);
        const QStringList saved = m_left->columnLayout();
        QCOMPARE(saved.mid(0, 3), QStringList({"name", "size", "ext"}));
        m_left->setColumnLayout({});
        QCOMPARE(h->visualIndex(FileModel::ColExt), 0);
        m_left->setColumnLayout(saved);
        QCOMPARE(h->visualIndex(FileModel::ColExt), 2);
        QCOMPARE(m_left->columnLayout(), saved);
        m_left->setColumnLayout({});
    }

    // Colour by type goes to the type column; names only when it is hidden.
    void typeColumnCarriesColor()
    {
        QVERIFY(FileView::coloredByType(FileModel::ColExt, false));
        QVERIFY(!FileView::coloredByType(FileModel::ColName, false));
        QVERIFY(FileView::coloredByType(FileModel::ColName, true));
        QVERIFY(!FileView::coloredByType(FileModel::ColSize, true));
    }

    // The list the keys go to shows its cursor as a solid bar; the other
    // panel's cursor never is one.
    void solidCursorOnlyWhereKeysGo()
    {
        FileView* l = m_left->view();
        FileView* r = m_right->view();
        const bool wasLeft = l->isActive(), wasRight = r->isActive();
        auto restore = qScopeGuard([&] {
            l->setTypingFor(false);
            r->setTypingFor(false);
            l->setActive(wasLeft);
            r->setActive(wasRight);
        });
        l->setActive(true);
        r->setActive(false);
        l->setTypingFor(true);
        r->setTypingFor(true);
        QVERIFY(l->solidCursor(l->currentRow()));
        QVERIFY(!l->solidCursor(l->currentRow() + 1));
        QVERIFY(!r->solidCursor(r->currentRow()));
    }

    // Owner, group, octal mode, created, accessed and link target: hidden
    // until switched on, filled from the listing.
    void extraColumns()
    {
        QVERIFY(QDir().mkpath(L("extra")));
        writeFile(L("extra/file.txt"), "x");
        QVERIFY(::chmod(QFile::encodeName(L("extra/file.txt")).constData(), 0640) == 0);
        QVERIFY(::symlink("file.txt", QFile::encodeName(L("extra/link")).constData()) == 0);
        auto cleanup = qScopeGuard([this] {
            QDir(L("extra")).removeRecursively();
            m_left->setColumnLayout({});
        });
        m_left->navigate(L("extra"));
        QTRY_COMPARE(leftModel()->path(), L("extra"));
        for (int c = FileModel::ColOwner; c < FileModel::ColCount; ++c)
            QVERIFY(m_left->view()->isColumnHidden(c));

        FileModel* m = leftModel();
        const int file = m->rowOf("file.txt");
        const int link = m->rowOf("link");
        auto text = [m](int row, int col) { return m->data(m->index(row, col), Qt::DisplayRole).toString(); };
        QCOMPARE(text(file, FileModel::ColOctal), QString("640"));
        QCOMPARE(text(link, FileModel::ColLinkTarget), QString("file.txt"));
        QCOMPARE(text(file, FileModel::ColLinkTarget), QString());
        QVERIFY(!text(file, FileModel::ColAccessed).isEmpty());
        // Names are looked up on a worker; until then the cell is empty.
        text(file, FileModel::ColOwner);
        QTRY_COMPARE(text(file, FileModel::ColOwner), userName(::getuid()));
        QTRY_COMPARE(text(file, FileModel::ColGroup), groupName(::getgid()));

        // The layout is kept by name: order, widths, what's hidden.
        m_left->setColumnLayout({"ext", "name", "owner 77", "size 120", "-modified", "nonsense 5"});
        QHeaderView* h = m_left->view()->header();
        QCOMPARE(h->logicalIndex(0), int(FileModel::ColExt));
        QCOMPARE(h->logicalIndex(1), int(FileModel::ColName));
        QCOMPARE(h->logicalIndex(2), int(FileModel::ColOwner));
        QCOMPARE(h->logicalIndex(3), int(FileModel::ColSize));
        QVERIFY(!h->isSectionHidden(FileModel::ColOwner));
        QVERIFY(h->isSectionHidden(FileModel::ColTime));
        QVERIFY(h->sectionSize(FileModel::ColSize) < 120);  // fits the sizes shown, whatever was saved
        const QStringList layout = m_left->columnLayout();
        QCOMPARE(layout.mid(0, 5), QStringList({"ext", "name", "owner 77", "size", "-modified"}));
        QVERIFY(layout.contains("-link"));  // not named: where it was, hidden
        QCOMPARE(layout.size(), int(FileModel::ColCount));

        // Header state from older versions turns into the same kind of layout.
        QStandardItemModel five(0, 5);
        QHeaderView old(Qt::Horizontal);
        old.setModel(&five);
        old.resizeSection(FileModel::ColSize, 111);
        old.setSectionHidden(FileModel::ColExt, true);
        old.moveSection(old.visualIndex(FileModel::ColTime), 1);
        QCOMPARE(Panel::columnLayoutFromHeaderState(old.saveState()).mid(1),
                 QStringList({"modified " + QString::number(old.sectionSize(FileModel::ColTime)), "-ext", "size",
                              "attributes " + QString::number(old.sectionSize(FileModel::ColAttr))}));
        QVERIFY(Panel::columnLayoutFromHeaderState("garbage").isEmpty());

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // The F-key bar says how many go, and where to.
    void fkeysNameTheTarget()
    {
        m_left->navigate(L());
        m_right->navigate(R());
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_COMPARE(rightModel()->path(), R());
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        auto* f5 = m_window->findChild<QAbstractButton*>("fkey-F5");
        QVERIFY(f5);
        QTRY_COMPARE(f5->accessibleName(), "Copy → " + baseName(R()));
        leftModel()->setMarkedNames({"file1.txt", "file2.txt"});
        QTRY_COMPARE(f5->accessibleName(), "Copy 2 → " + baseName(R()));
        QTRY_COMPARE(m_window->findChild<QAbstractButton*>("fkey-F8")->accessibleName(), QString("Trash 2"));
        leftModel()->markAll(false);
        m_right->view()->setFocus();  // the other way round
        QTRY_COMPARE(f5->accessibleName(), "Copy → " + baseName(L()));
        m_left->view()->setFocus();
    }

    // Marked items get a bar with what they are and what fits them.
    void selectionBar()
    {
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QFrame* bar = m_left->selectionBar();
        QVERIFY(!bar->isVisible());
        leftModel()->setMarkedNames({"file1.txt", "sub"});
        QTRY_VERIFY(bar->isVisible());
        QStringList texts;
        for (auto* l : bar->findChildren<QLabel*>())
            texts << l->text();
        QVERIFY2(texts.join(' ').contains("1 folder, 1 file"), qPrintable(texts.join(' ')));
        QAbstractButton* unmark = nullptr;
        for (auto* b : bar->findChildren<QAbstractButton*>())
            if (b->accessibleName() == "Unmark")
                unmark = b;
        QVERIFY(unmark);
        unmark->click();
        QTRY_VERIFY(!bar->isVisible());
        QVERIFY(leftModel()->markedNames().isEmpty());
        QVERIFY(!m_right->selectionBar()->isVisible());  // only the active panel has one
    }

    // Copy to any open tab, also one that is not shown: picked from a list.
    void copyToAnOpenTab()
    {
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QTemporaryDir hidden;
        DirTab* extra = m_right->addTab(hidden.path(), false);  // a tab in the background
        auto closeIt = qScopeGuard([this] {
            m_right->cycleTab(1);
            if (m_right->tab()->model()->path() != R())
                m_right->closeCurrentTab();
            QTRY_COMPARE(m_right->tab()->model()->path(), R());
        });
        QVERIFY(extra);
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QTRY_VERIFY(!m_left->tab()->isLoading());
        moveCursorTo(m_left, "file2.txt");
        QCOMPARE(m_left->currentPath(), L("file2.txt"));
        QTest::keyClick(m_left->view(), Qt::Key_F5, Qt::AltModifier | Qt::ShiftModifier);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY([&] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    popup = p;
            return popup != nullptr;
        }());
        QTest::keyClicks(QApplication::focusWidget(), QFileInfo(hidden.path()).fileName());
        QCOMPARE(m_left->currentPath(), L("file2.txt"));
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == hidden.path());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return, Qt::ShiftModifier);  // right away
        QTRY_VERIFY(QFile::exists(hidden.filePath("file2.txt")));
        QVERIFY(QFile::exists(L("file2.txt")));  // copied, not moved
    }

    // Copy to lists every bookmark, also one without a key.
    void copyToListsAllBookmarks()
    {
        FolderHistory& h = FolderHistory::instance();
        QTRY_VERIFY(h.isLoaded());
        // A name the random temp folder can't match: "sub" could ("…bXYZ/right").
        QVERIFY(QDir().mkpath(L("bookmarked-only")));
        h.setPinned(L("bookmarked-only"), true);
        auto cleanup = qScopeGuard([&] {
            h.setPinned(L("bookmarked-only"), false);
            QDir(L("bookmarked-only")).removeRecursively();
        });
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        moveCursorTo(m_left, "file2.txt");
        QTest::keyClick(m_left->view(), Qt::Key_F5, Qt::AltModifier | Qt::ShiftModifier);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY([&] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    popup = p;
            return popup != nullptr;
        }());
        QTest::keyClicks(QApplication::focusWidget(), "bookmarkedonly");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == L("bookmarked-only"));
        QCOMPARE(popup->currentItem()->section, QObject::tr("Bookmarks"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
    }

    // Moving elsewhere offers the same targets, and moves. The selection bar
    // doesn't repeat the bottom bar's Copy, Move and Trash.
    void moveElsewhere()
    {
        writeFile(L("to-move.txt"), "m");
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QTemporaryDir hidden;
        DirTab* extra = m_right->addTab(hidden.path(), false);
        auto closeIt = qScopeGuard([this] {
            m_right->cycleTab(1);
            if (m_right->tab()->model()->path() != R())
                m_right->closeCurrentTab();
            QTRY_COMPARE(m_right->tab()->model()->path(), R());
            QFile::remove(L("to-move.txt"));
        });
        QVERIFY(extra);
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QTRY_VERIFY(!m_left->tab()->isLoading());
        QTRY_VERIFY(leftModel()->rowOf("to-move.txt") >= 0);
        leftModel()->setMarkedNames({"to-move.txt"});
        QFrame* bar = m_left->selectionBar();
        QTRY_VERIFY(bar->isVisible());
        for (auto* b : bar->findChildren<QAbstractButton*>())
            for (const char* dup : {"Copy", "Move", "Trash"})
                QVERIFY2(!b->accessibleName().startsWith(QLatin1String(dup)), qPrintable(b->accessibleName()));
        QAction* moveTo = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "move-to-an-open-tab-bookmark-or-folder")
                moveTo = a;
        QVERIFY(moveTo);
        moveTo->trigger();
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY([&] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    popup = p;
            return popup != nullptr;
        }());
        QTest::keyClicks(QApplication::focusWidget(), QFileInfo(hidden.path()).fileName());
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == hidden.path());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return, Qt::ShiftModifier);  // right away
        QTRY_VERIFY(QFile::exists(hidden.filePath("to-move.txt")));
        QTRY_VERIFY(!QFile::exists(L("to-move.txt")));  // moved, not copied
    }

    // Operations show as an entry in the bottom bar, and the panel the files
    // go to fills a line under its header; a drag says what dropping would do.
    void transfersWhereTheyHappen()
    {
        QTemporaryDir tmp;
        writeFile(tmp.filePath("big.bin"), QByteArray(4 << 20, 'b'));
        writeFile(tmp.filePath("second.bin"), QByteArray(4 << 20, 's'));
        auto* jobs = m_window->findChild<JobManager*>();
        auto* bar = m_window->findChild<JobsPanel*>();
        QVERIFY(jobs && bar);
        QTRY_VERIFY_WITH_TIMEOUT(jobs->jobs().isEmpty(), 3000);  // finished jobs from earlier tests linger 1.5 s
        JobsButton* entry = bar->button();
        QVERIFY(entry && !entry->isVisible() && !bar->isVisible());
        auto* job = new CopyJob(CopyJob::Mode::Copy, {tmp.filePath("big.bin")}, R());
        job->setPaused(true);
        QElapsedTimer waited;
        waited.start();
        jobs->add(job);
        // Not at once: quick ones never show.
        QVERIFY(!entry->isVisible());
        QVERIFY(!m_right->showsTransfer());
        QTRY_VERIFY_WITH_TIMEOUT(entry->isVisible(), 3000);
        QVERIFY(waited.elapsed() >= 700);
        // An entry in the bottom bar, not a list across the window.
        QVERIFY(!bar->isVisible());
        QCOMPARE(bar->mainRow()->job(), job);
        QVERIFY(entry->accessibleName().contains(job->title()));
        QTRY_VERIFY(m_right->showsTransfer());
        QVERIFY(!m_left->showsTransfer());

        // Clicked: the list, over the window above the entry.
        entry->click();
        QTRY_VERIFY(bar->isVisible());
        QVERIFY(bar->width() <= JobsPanel::kWidth * interfaceScale() + 1);
        QVERIFY(bar->geometry().bottom() < entry->mapTo(m_window.get(), QPoint(0, 0)).y());
        QVERIFY(bar->mainRow()->text().contains(job->title()));
        // The numbers under the title, not off at the far end.
        QTRY_VERIFY(bar->mainRow()->text().contains("4.00 MiB"));
        QLabel* numbers = nullptr;
        QLabel* title = nullptr;
        for (QLabel* l : bar->mainRow()->findChildren<QLabel*>()) {
            if (l->text().contains("4.00 MiB"))
                numbers = l;
            if (l->text().startsWith(job->title().left(4)))
                title = l;
        }
        QVERIFY(numbers && numbers->isVisible() && title);
        QVERIFY(numbers->mapTo(bar, QPoint(0, 0)).y() > title->mapTo(bar, QPoint(0, 0)).y());
        QVERIFY(numbers->mapTo(bar, QPoint(0, 0)).x() < bar->width() / 3);
        entry->click();
        QTRY_VERIFY(!bar->isVisible());

        // A second one: the entry keeps the running one and counts the other;
        // the list has both.
        auto* second = new CopyJob(CopyJob::Mode::Copy, {tmp.filePath("second.bin")}, L());
        second->setPaused(true);
        jobs->add(second);
        QTest::qWait(250);
        QCOMPARE(bar->mainRow()->job(), job);
        QVERIFY(entry->accessibleName().contains("+1"));
        bar->setExpanded(true);
        int rows = 0;
        for (JobRow* r : bar->findChildren<JobRow*>())
            rows += r->isVisible();
        QCOMPARE(rows, 2);
        bar->setExpanded(false);

        // Cancelled: both go, and so do the entry and the line.
        jobs->dismiss(second);
        jobs->dismiss(job);
        QTRY_VERIFY(!m_right->showsTransfer());
        QTRY_VERIFY_WITH_TIMEOUT(!entry->isVisible(), 5000);

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(tmp.filePath("big.bin"))});
        FileView* v = m_left->view();
        const QPoint below(10, v->viewport()->height() - 5);  // past the last row: into the folder itself
        QDragEnterEvent enter(below, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(v->viewport(), &enter);
        QDragMoveEvent move(below, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(v->viewport(), &move);
        QCOMPARE(v->dropText(), "Copy big.bin into " + baseName(L()));
        QDragMoveEvent shifted(below, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(v->viewport(), &shifted);
        QCOMPARE(v->dropText(), "Move big.bin into " + baseName(L()));
        QDragLeaveEvent leave;
        QApplication::sendEvent(v->viewport(), &leave);
        QVERIFY(v->dropText().isEmpty());
    }

    // The preview as an inspector: facts and actions under the content, a two-way switch.
    void previewInspector()
    {
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        moveCursorTo(m_left, "file1.txt");
        QSettings().setValue("preview/info", false);
        QTest::keyClick(m_left->view(), Qt::Key_Q, Qt::ControlModifier);
        auto restore = qScopeGuard([this] {
            QSettings().remove("preview/info");
            m_left->view()->setFocus();
            QTest::keyClick(m_left->view(), Qt::Key_Q, Qt::ControlModifier);
        });
        ViewerWindow* v = nullptr;  // with a preview below each panel, the left one's
        QTRY_VERIFY([&] {
            for (ViewerWindow* w : m_window->findChildren<ViewerWindow*>())
                if (w->currentPath() == L("file1.txt"))
                    v = w;
            return v != nullptr;
        }());
        QStringList facts;
        QTRY_VERIFY([&] {
            facts.clear();
            for (auto* l : v->findChildren<QLabel*>())
                if (l->isVisibleTo(v))
                    facts << l->text();
            return facts.contains("Modified") && facts.contains("Location");
        }());
        QStringList actions;
        for (auto* b : v->findChildren<QAbstractButton*>())
            if (b->isVisibleTo(v))
                actions << b->accessibleName();
        // Opening and editing have their keys; no buttons for them.
        QVERIFY2(!actions.contains("Open") && !actions.contains("Edit"), qPrintable(actions.join(", ")));
        QToolButton* details = nullptr;
        for (auto* b : v->findChildren<QToolButton*>())
            if (b->text() == "Details")
                details = b;
        QVERIFY(details);
        details->click();
        QTRY_COMPARE(v->mode(), ViewerWindow::Mode::Info);
        details->click();  // checked again: stays on details
        QVERIFY(ViewerWindow::showsInfo());  // remembered for every preview, as Ctrl+I does
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(v->mode() != ViewerWindow::Mode::Info);
        QVERIFY(!ViewerWindow::showsInfo());
        details->click();
        QTRY_COMPARE(v->mode(), ViewerWindow::Mode::Info);
        for (auto* b : v->findChildren<QToolButton*>())
            if (b->text() == "Preview")
                b->click();
        QTRY_VERIFY(v->mode() != ViewerWindow::Mode::Info);
    }

    void quickSearch()
    {
        auto restore = qScopeGuard([] {
            Panel::setTypeToFilter(true);
            QSettings().remove("input/typeToFilter");
        });

        // Default: typing in the list opens the Ctrl+F filter bar and hides non-matches.
        QVERIFY(Panel::typeToFilter());
        m_left->view()->setFocus();
        m_left->view()->setCurrentRow(0);
        QTest::keyClicks(m_left->view(), "p");
        auto* filterEdit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(filterEdit);
        QTest::keyClicks(filterEdit, "ho");
        QCOMPARE(filterEdit->text(), QString("pho"));
        QTRY_COMPARE(m_left->currentName(), QString("photo.jpg"));
        QVERIFY(leftModel()->rowOf("file1.txt") < 0);
        // Enter returns focus to the filtered list; Esc there clears the filter.
        QTest::keyClick(filterEdit, Qt::Key_Return);
        QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget*>(m_left->view()));
        QVERIFY(leftModel()->rowOf("file1.txt") < 0);
        QTest::keyClick(m_left->view(), Qt::Key_Escape);
        QTRY_VERIFY(leftModel()->rowOf("file1.txt") >= 0);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(m_left->view()));

        // Settings → Behaviour → Keyboard can switch typing back to jump-to-match.
        SettingsDialog dlg(m_window.get());
        dlg.show();
        dlg.findChild<QListWidget*>()->setCurrentRow(1);
        QToolButton* jumpBtn = nullptr;
        QToolButton* filterBtn = nullptr;
        for (auto* b : dlg.findChildren<QToolButton*>()) {
            if (b->text() == QObject::tr("Jump to match"))
                jumpBtn = b;
            else if (b->text() == QObject::tr("Filter the list"))
                filterBtn = b;
        }
        QVERIFY(jumpBtn && filterBtn);
        QVERIFY(filterBtn->isChecked());
        jumpBtn->click();
        QVERIFY(!Panel::typeToFilter());
        QCOMPARE(QSettings().value("input/typeToFilter").toBool(), false);
        dlg.close();

        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        m_left->view()->setCurrentRow(0);
        QTest::keyClicks(m_left->view(), "p");
        auto* search = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(search);
        QTest::keyClicks(search, "ho");
        QTRY_COMPARE(m_left->currentName(), QString("photo.jpg"));
        QVERIFY(leftModel()->rowOf("file1.txt") >= 0);  // jump mode does not hide entries
        QTest::keyClick(search, Qt::Key_Escape);
        QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget*>(m_left->view()));
    }

    void markWithInsertAndPattern()
    {
        moveCursorTo(m_left, "file1.txt");
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        QCOMPARE(leftModel()->markedNames(), QStringList({"file1.txt", "file2.txt"}));
        QCOMPARE(leftModel()->stats().markedBytes, int64_t(3 + 7));
        leftModel()->markAll(false);
        QCOMPARE(leftModel()->markByPattern("*.txt", true), 3);
        leftModel()->markAll(false);
    }

    // Shift with End/Home marks through the last/first file; with a page key
    // it marks the files passed over, like Shift+Down held. From a marked
    // file it unmarks instead.
    void markWithShiftPageKeys()
    {
        moveCursorTo(m_left, "file1.txt");
        QTest::keyClick(m_left->view(), Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(leftModel()->markedNames(), QStringList({"file1.txt", "file2.txt", "file10.txt", "photo.jpg"}));
        QCOMPARE(m_left->currentName(), QString("photo.jpg"));
        QTest::keyClick(m_left->view(), Qt::Key_Home, Qt::ShiftModifier);
        QCOMPARE(leftModel()->markedNames(), QStringList());
        QCOMPARE(m_left->view()->currentRow(), 0);

        moveCursorTo(m_left, "file1.txt");
        QTest::keyClick(m_left->view(), Qt::Key_PageDown, Qt::ShiftModifier);  // the page reaches the end
        QCOMPARE(leftModel()->markedNames(), QStringList({"file1.txt", "file2.txt", "file10.txt"}));
        QCOMPARE(m_left->currentName(), QString("photo.jpg"));
        QTest::keyClick(m_left->view(), Qt::Key_PageUp, Qt::ShiftModifier);
        QCOMPARE(leftModel()->markedNames().size(), 5);  // everything but ..
        leftModel()->markAll(false);
    }

    void copyWithF5()
    {
        moveCursorTo(m_left, "file1.txt");
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        moveCursorTo(m_left, "sub");
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F5);
        QTRY_VERIFY(QFile::exists(R("sub/inner.txt")));
        QTRY_VERIFY(rightModel()->rowOf("file1.txt") >= 0);  // watcher updated the other panel
        QTRY_VERIFY(rightModel()->rowOf("sub") >= 0);
        QCOMPARE(leftModel()->markedNames(), QStringList());  // marks cleared after the op
    }

    void moveWithF6()
    {
        writeFile(L("movable.txt"), "m");
        QTRY_VERIFY(leftModel()->rowOf("movable.txt") >= 0);
        moveCursorTo(m_left, "movable.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F6);
        QTRY_VERIFY(QFile::exists(R("movable.txt")));
        QTRY_COMPARE(leftModel()->rowOf("movable.txt"), -1);
        QTRY_VERIFY(rightModel()->rowOf("movable.txt") >= 0);
    }

    void conflictPromptSkip()
    {
        moveCursorTo(m_left, "file1.txt");
        answerNextDialog([](QWidget* w) {
            acceptDialog(w);  // the destination prompt
            answerNextDialog([](QWidget* prompt) {
                for (auto* b : prompt->findChildren<QPushButton*>())
                    if (b->text() == QObject::tr("&Skip"))
                        b->click();
            });
        });
        writeFile(R("file1.txt"), "keep me");
        QTest::keyClick(m_left->view(), Qt::Key_F5);
        QTest::qWait(500);
        QCOMPARE(QFile(R("file1.txt")).size(), qint64(7));
    }

    void newFolderWithF7()
    {
        answerNextDialog([](QWidget* w) {
            auto* dlg = qobject_cast<QInputDialog*>(w);
            QVERIFY(dlg);
            dlg->setTextValue("made/nested");
            dlg->accept();
        });
        QTest::keyClick(m_left->view(), Qt::Key_F7);
        QTRY_VERIFY(QFileInfo(L("made/nested")).isDir());
        QTRY_COMPARE(m_left->currentName(), QString("made"));  // cursor jumps to the new folder
    }

    void renameInPlace()
    {
        moveCursorTo(m_left, "file2.txt");
        leftModel()->setData(leftModel()->index(m_left->view()->currentRow(), 0), "renamed.txt", Qt::EditRole);
        QTRY_VERIFY(QFile::exists(L("renamed.txt")));
        QTRY_COMPARE(m_left->currentName(), QString("renamed.txt"));
    }

    // Enter on a file opens it with the default app, which tests only record.
    void openingAFileStartsNothingReal()
    {
        writeFile(L("open-me.txt"), "x");
        QTRY_VERIFY(leftModel()->rowOf("open-me.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "open-me.txt");
        {
            QMutexLocker lock(&launchedMutex());
            launchedForTests().clear();
        }
        QTest::keyClick(m_left->view(), Qt::Key_Return);
        QTRY_VERIFY([] {
            QMutexLocker lock(&launchedMutex());
            return launchedForTests().join('\n').contains("open-me.txt");
        }());
    }

    // F2 renames in place, like Shift+F6, and has a button in the F-key bar;
    // the name is selected without its extension, F2 again selects all of it.
    // Enter confirms the new name without also opening the file.
    void renameWithF2()
    {
        writeFile(L("f2.txt"), "x");
        QTRY_VERIFY(leftModel()->rowOf("f2.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "f2.txt");
        QSignalSpy opened(m_left->view(), &FileView::openRequested);
        QTest::keyClick(m_left->view(), Qt::Key_F2);
        QLineEdit* editor = nullptr;
        QTRY_VERIFY((editor = qobject_cast<QLineEdit*>(QApplication::focusWidget())));
        // F2 again takes the extension too, once more only the name.
        QTRY_COMPARE(editor->selectedText(), QString("f2"));
        QTest::keyClick(editor, Qt::Key_F2);
        QCOMPARE(editor->selectedText(), QString("f2.txt"));
        QTest::keyClick(editor, Qt::Key_F2);
        QCOMPARE(editor->selectedText(), QString("f2"));
        QCOMPARE(QApplication::focusWidget(), editor);  // still the same rename
        editor->setText("f2-renamed.txt");
        QTest::keyClick(editor, Qt::Key_Return);
        QTRY_VERIFY(QFile::exists(L("f2-renamed.txt")));
        QVERIFY(!QFile::exists(L("f2.txt")));
        QCOMPARE(opened.count(), 0);
        QVERIFY(m_window->findChild<QAbstractButton*>("fkey-F2"));
    }

    void deletePermanentlyWithShiftF8()
    {
        moveCursorTo(m_left, "made");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F8, Qt::ShiftModifier);
        QTRY_VERIFY(!QFile::exists(L("made")));
        QTRY_COMPARE(leftModel()->rowOf("made"), -1);
    }

    void externalChangesShowUp()
    {
        writeFile(L("from-outside.txt"), "hello");
        QTRY_VERIFY(leftModel()->rowOf("from-outside.txt") >= 0);
        QFile::remove(L("from-outside.txt"));
        QTRY_COMPARE(leftModel()->rowOf("from-outside.txt"), -1);
    }

    void tabs()
    {
        moveCursorTo(m_left, "sub");
        QTest::keyClick(m_left->view(), Qt::Key_T, Qt::ControlModifier);
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L(), L("sub")}));
        QTRY_COMPARE(m_left->path(), L("sub"));
        // Numbered titles; Alt+number switches.
        auto* bar = m_left->findChild<QTabBar*>();
        QVERIFY(bar);
        QCOMPARE(bar->tabText(0).left(1), QString("1"));
        QCOMPARE(bar->tabText(1), QString("2  sub"));
        QTest::keyClick(m_left->view(), Qt::Key_1, Qt::AltModifier);
        QTRY_COMPARE(m_left->path(), L());
        QTest::keyClick(m_left->view(), Qt::Key_2, Qt::AltModifier);
        QTRY_COMPARE(m_left->path(), L("sub"));

        // Alt+5 creates tab 5 here; numbers stay put and sorted.
        QTest::keyClick(m_left->view(), Qt::Key_5, Qt::AltModifier);
        QTRY_COMPARE(m_left->tabSlots(), QList<int>({1, 2, 5}));
        QCOMPARE(m_left->path(), L("sub"));
        QCOMPARE(bar->tabText(2), QString("5  sub"));
        QTest::keyClick(m_left->view(), Qt::Key_2, Qt::AltModifier);
        QTest::keyClick(m_left->view(), Qt::Key_W, Qt::ControlModifier);  // close tab 2
        QTRY_COMPARE(m_left->tabSlots(), QList<int>({1, 5}));
        QTest::keyClick(m_left->view(), Qt::Key_T, Qt::ControlModifier);   // takes the free 2
        QTRY_COMPARE(m_left->tabSlots(), QList<int>({1, 2, 5}));
        for (int n : {5, 2}) {
            m_left->selectSlot(n);
            QTest::keyClick(m_left->view(), Qt::Key_W, Qt::ControlModifier);
        }
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L()}));
    }

    // A pinned tab stays in its folder: what it opens goes to a new tab. It
    // comes first, Ctrl+W leaves it, and workspaces neither save nor replace it.
    void pinnedTabs()
    {
        auto restore = qScopeGuard([this] {
            const QList<int> numbers = m_left->tabSlots();
            const QList<bool> pins = m_left->tabPins();
            for (int i = 0; i < numbers.size(); ++i)
                if (pins.value(i)) {
                    m_left->selectSlot(numbers[i]);
                    m_left->togglePinTab();
                }
            for (const Workspace& w : Workspaces::all())
                Workspaces::remove(w.id);
            m_left->replaceTabs({L()}, 0);
            QTRY_COMPARE(leftModel()->path(), L());
            m_left->view()->setFocus();
        });
        m_left->replaceTabs({L()}, 0);
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        m_left->togglePinTab();
        auto* bar = m_left->findChild<QTabBar*>();
        QCOMPARE(m_left->tabPins(), QList<bool>({true}));
        QVERIFY(!bar->tabIcon(0).isNull());

        // Entering a folder opens it in a new tab.
        moveCursorTo(m_left, "sub");
        QTest::keyClick(m_left->view(), Qt::Key_Return);
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L(), L("sub")}));
        QTRY_COMPARE(m_left->path(), L("sub"));
        QCOMPARE(m_left->tabPins(), QList<bool>({true, false}));

        // Ctrl+W leaves it; going up from it opens a tab too.
        QTest::keyClick(m_left->view(), Qt::Key_1, Qt::AltModifier);
        QTRY_COMPARE(m_left->path(), L());
        QTest::keyClick(m_left->view(), Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(m_left->tabPaths(), QStringList({L(), L("sub")}));
        m_left->goUp();
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L(), L("sub"), parentPath(L())}));
        QTRY_COMPARE(m_left->currentName(), baseName(L()));

        // Pinning moves a tab to the front; its number stays.
        m_left->togglePinTab();  // tab 3
        QCOMPARE(m_left->tabSlots(), QList<int>({1, 3, 2}));
        QCOMPARE(bar->tabText(1).left(1), QString("3"));
        m_left->togglePinTab();
        QCOMPARE(m_left->tabSlots(), QList<int>({1, 2, 3}));
        QTest::keyClick(m_left->view(), Qt::Key_W, Qt::ControlModifier);
        QTRY_COMPARE(m_left->tabSlots(), QList<int>({1, 2}));

        // Saved as a workspace without it; opening one keeps it.
        m_left->selectSlot(2);
        auto visiblePopup = [this] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    return p;
            return static_cast<FuzzyPopup*>(nullptr);
        };
        QTest::keyClick(m_left->view(), Qt::Key_W, Qt::AltModifier);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY((popup = visiblePopup()));
        QTest::keyClicks(QApplication::focusWidget(), "Pinless");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->title.contains("Pinless"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(Workspaces::byName("Pinless"));
        QCOMPARE(Workspaces::byName("Pinless")->left.paths, QStringList({L("sub")}));
        QCOMPARE(Workspaces::byName("Pinless")->left.current, 0);
        m_left->replaceTabs({R()}, 0, {1});  // number 1 is the pinned tab's
        QCOMPARE(m_left->tabPaths(), QStringList({L(), R()}));
        QCOMPARE(m_left->tabPins(), QList<bool>({true, false}));
        QCOMPARE(m_left->tabSlots(), QList<int>({1, 2}));
        QTRY_COMPARE(m_left->path(), R());

        // Restored pinned, in front.
        Panel p;
        p.restoreTabs({L(), R()}, 1, {2, 1}, {}, {false, true});
        QCOMPARE(p.tabPaths(), QStringList({R(), L()}));
        QCOMPARE(p.tabPins(), QList<bool>({true, false}));
        QCOMPARE(p.currentTabIndex(), 0);
        QTRY_COMPARE(p.path(), R());
    }

    void restoredTabsKeepOrder()
    {
        Panel p;
        p.restoreTabs({L(), L("sub"), R()}, 1);
        QCOMPARE(p.tabPaths(), QStringList({L(), L("sub"), R()}));
        QCOMPARE(p.currentTabIndex(), 1);
        QTRY_COMPARE(p.path(), L("sub"));
    }

    void historyRemembersCursorAndMarks()
    {
        moveCursorTo(m_left, "photo.jpg");
        leftModel()->setMarked(leftModel()->rowOf("file1.txt"), true);
        moveCursorTo(m_left, "sub");
        moveCursorTo(m_left, "photo.jpg");
        m_left->navigate(L("sub"));
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        moveCursorTo(m_left, "inner.txt");
        QTest::keyClick(m_left->view(), Qt::Key_Left, Qt::AltModifier);
        QTRY_COMPARE(leftModel()->path(), L());
        QCOMPARE(m_left->currentName(), QString("photo.jpg"));
        QCOMPARE(leftModel()->markedNames(), QStringList({"file1.txt"}));
        QTest::keyClick(m_left->view(), Qt::Key_Right, Qt::AltModifier);
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        QCOMPARE(m_left->currentName(), QString("inner.txt"));
        QTest::keyClick(m_left->view(), Qt::Key_Backspace);
        QTRY_COMPARE(leftModel()->path(), L());
        QCOMPARE(leftModel()->markedNames(), QStringList({"file1.txt"}));
        leftModel()->markAll(false);
    }

    void contextMenuActsOnClickedItemOnly()
    {
        leftModel()->setMarked(leftModel()->rowOf("file1.txt"), true);
        leftModel()->setMarked(leftModel()->rowOf("file10.txt"), true);
        chooseFromNextMenu(QObject::tr("Copy full paths as text"));
        rightClick(m_left->view(), leftModel()->rowOf("photo.jpg"));
        QCOMPARE(QApplication::clipboard()->text(), L("photo.jpg"));
        QCOMPARE(leftModel()->markedNames().size(), 2);  // marks survive

        chooseFromNextMenu(QObject::tr("Copy full paths as text"));
        rightClick(m_left->view(), leftModel()->rowOf("file1.txt"));  // marked: acts on all marks
        QCOMPARE(QApplication::clipboard()->text(), L("file1.txt") + "\n" + L("file10.txt"));
        leftModel()->markAll(false);
    }

    void contextMenuCopiesNamesWithoutPaths()
    {
        chooseFromNextMenu(QObject::tr("Copy names as text"));
        rightClick(m_left->view(), leftModel()->rowOf("photo.jpg"));
        QCOMPARE(QApplication::clipboard()->text(), QString("photo.jpg"));

        leftModel()->setMarked(leftModel()->rowOf("file1.txt"), true);
        leftModel()->setMarked(leftModel()->rowOf("file10.txt"), true);
        chooseFromNextMenu(QObject::tr("Copy names as text"));
        rightClick(m_left->view(), leftModel()->rowOf("file1.txt"));
        QCOMPARE(QApplication::clipboard()->text(), QString("file1.txt\nfile10.txt"));
        leftModel()->markAll(false);
    }

    void contextMenuCopiesNamesWithoutExtension()
    {
        // A folder keeps its whole name: "v1.2" has no extension.
        QVERIFY(QDir().mkdir(L("v1.2")));
        QTRY_VERIFY(leftModel()->rowOf("v1.2") >= 0);
        leftModel()->setMarked(leftModel()->rowOf("photo.jpg"), true);
        leftModel()->setMarked(leftModel()->rowOf("v1.2"), true);
        chooseFromNextMenu(QObject::tr("Copy names without extension as text"));
        rightClick(m_left->view(), leftModel()->rowOf("photo.jpg"));
        const QStringList got = QApplication::clipboard()->text().split('\n');
        QCOMPARE(QSet<QString>(got.begin(), got.end()), QSet<QString>({"photo", "v1.2"}));
        leftModel()->markAll(false);
        QVERIFY(QDir().rmdir(L("v1.2")));
        QTRY_COMPARE(leftModel()->rowOf("v1.2"), -1);
    }

    void contextMenuCopiesFolderPath()
    {
        chooseFromNextMenu(QObject::tr("Copy folder path as text"));
        rightClick(m_left->view(), leftModel()->rowOf("photo.jpg"));
        QCOMPARE(QApplication::clipboard()->text(), leftModel()->path());
    }

    void contextMenuOffersShelfAndCopyTo()
    {
        QStringList texts;
        QTimer::singleShot(50, [&texts] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            QVERIFY(menu);
            for (QAction* a : menu->actions())
                texts << a->text();
            menu->close();
        });
        rightClick(m_left->view(), leftModel()->rowOf("photo.jpg"));
        QVERIFY(texts.contains(QObject::tr("Put on a shelf…")));
        QVERIFY(texts.contains(QObject::tr("Copy to an open tab, bookmark or folder…")));
        QVERIFY(texts.contains(QObject::tr("View")));
        // Items made by hand show the key of the command doing the same.
        const QString terminal = QObject::tr("Open terminal here");
        QVERIFY(std::any_of(texts.cbegin(), texts.cend(), [&](const QString& t) { return t.startsWith(terminal + '\t'); }));
    }

    // Dragging files anywhere in the window shows where a new shelf goes.
    void fileDragShowsNewShelf()
    {
        auto* bar = m_window->findChild<QWidget*>("shelfBar");
        auto* add = m_window->findChild<QToolButton*>("shelf-new");
        QVERIFY(bar && add);
        QVERIFY(!add->isVisibleTo(bar));
        emit m_left->view()->fileDragging(true);
        QVERIFY(add->isVisibleTo(bar));
        emit m_left->view()->fileDragging(false);
        QVERIFY(!add->isVisibleTo(bar));
    }

    void contextMenuNewFileOnEmptyArea()
    {
        answerNextDialog([](QWidget* w) {
            auto* dlg = qobject_cast<QInputDialog*>(w);
            QVERIFY(dlg);
            dlg->setTextValue("blank.txt");
            dlg->accept();
        });
        chooseFromNextMenu(QObject::tr("New file…"));
        const QPoint empty(20, m_left->view()->viewport()->height() - 5);
        QContextMenuEvent ev(QContextMenuEvent::Mouse, empty, m_left->view()->viewport()->mapToGlobal(empty));
        QApplication::sendEvent(m_left->view()->viewport(), &ev);
        QTRY_VERIFY(QFile::exists(L("blank.txt")));
        QTRY_COMPARE(m_left->currentName(), QString("blank.txt"));
    }

    void switchPanelsWithTab()
    {
        QTest::keyClick(m_left->view(), Qt::Key_Tab);
        QTRY_VERIFY(m_right->isActive());
        QVERIFY(!m_left->isActive());
        QTest::keyClick(m_right->view(), Qt::Key_Tab);
        QTRY_VERIFY(m_left->isActive());
    }

    void sortBySize()
    {
        QTest::keyClick(m_left->view(), Qt::Key_F6, Qt::ControlModifier);
        QCOMPARE(m_left->sortSpec().column, SortColumn::Size);
        // Biggest file first, folders stay on top.
        int firstFile = -1;
        for (int r = 0; r < leftModel()->count(); ++r)
            if (!leftModel()->entry(r)->isDir) {
                firstFile = r;
                break;
            }
        QCOMPARE(leftModel()->entry(firstFile)->name, QString("photo.jpg"));
        QTest::keyClick(m_left->view(), Qt::Key_F3, Qt::ControlModifier);
        QCOMPARE(m_left->sortSpec().column, SortColumn::Name);
    }

    void missingFolderShowsError()
    {
        m_left->navigate(L("does-not-exist"));
        QTest::qWait(200);
        QCOMPARE(leftModel()->path(), L());  // stays where it was
    }

    void iconThemes()
    {
        const QString base = m_tmp.filePath("icons");
        QVERIFY(QDir().mkpath(base + "/Tandem Test/places/16"));
        QVERIFY(QDir().mkpath(base + "/SomeCursors/cursors"));
        writeFile(base + "/Tandem Test/index.theme",
                  "[Icon Theme]\nName=Tandem Test\nDirectories=places/16\n\n[places/16]\nSize=16\nType=Fixed\n");
        writeFile(base + "/SomeCursors/index.theme", "[Icon Theme]\nName=Some Cursors\n");
        QImage img(16, 16, QImage::Format_ARGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(base + "/Tandem Test/places/16/folder.png"));

        QIcon::setThemeSearchPaths(QIcon::themeSearchPaths() << base);
        const QList<IconTheme> themes = scanIconThemes();
        const auto has = [&](const QString& id) {
            return std::any_of(themes.begin(), themes.end(), [&](const IconTheme& t) { return t.id == id; });
        };
        QVERIFY(has("Tandem Test"));
        QVERIFY(!has("SomeCursors"));  // cursor-only theme

        const QString before = QIcon::themeName();
        IconCache::setTheme("Tandem Test");
        QCOMPARE(QIcon::themeName(), QString("Tandem Test"));
        FileEntry dir;
        dir.isDir = true;
        const QImage got = IconCache::forEntry(dir).pixmap(16).toImage();
        QCOMPARE(got.pixelColor(8, 8), QColor(Qt::red));
        IconCache::setTheme({});  // back to the system theme
        QCOMPARE(QIcon::themeName(), before);
    }

    void archives()
    {
        // Pack with Alt+F5 into the right panel.
        moveCursorTo(m_left, "sub");
        answerNextDialog([this](QWidget* w) {
            auto* edit = w->findChild<QLineEdit*>();
            QVERIFY(edit);
            edit->setText(R("pack.zip"));
            acceptDialog(w);
        });
        QTest::keyClick(m_left->view(), Qt::Key_F5, Qt::AltModifier);
        QTRY_VERIFY(QFileInfo(R("pack.zip")).size() > 0);
        QTRY_VERIFY(rightModel()->rowOf("pack.zip") >= 0);

        // Enter it like a folder, then a folder inside it.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());
        moveCursorTo(m_right, "pack.zip");
        QTest::keyClick(m_right->view(), Qt::Key_Return);
        QTRY_COMPARE(rightModel()->path(), R("pack.zip"));
        QVERIFY(m_right->inArchive());
        QVERIFY(rightModel()->rowOf("sub") >= 0);
        moveCursorTo(m_right, "sub");
        QTest::keyClick(m_right->view(), Qt::Key_Return);
        QTRY_COMPARE(rightModel()->path(), R("pack.zip/sub"));
        QVERIFY(rightModel()->rowOf("inner.txt") >= 0);

        // F3 views a member (extracted to the cache behind the scenes).
        moveCursorTo(m_right, "inner.txt");
        QTest::keyClick(m_right->view(), Qt::Key_F3);
        ViewerWindow* viewer = nullptr;
        QTRY_VERIFY((viewer = m_window->findChild<ViewerWindow*>()) != nullptr);
        QTRY_COMPARE(viewer->textEdit()->toPlainText(), QString("inner"));
        viewer->close();
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>() == nullptr);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();

        // F5 extracts into the other panel.
        QVERIFY(QDir().mkpath(L("unpacked")));
        m_left->navigate(L("unpacked"));
        QTRY_COMPARE(leftModel()->path(), L("unpacked"));
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_right->view(), Qt::Key_F5);
        QTRY_VERIFY(QFile::exists(L("unpacked/inner.txt")));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();

        // Archives are writable: F5 from outside adds, F7 makes a folder,
        // rename and F8 change members. Each is one rewrite of the archive.
        writeFile(L("unpacked/added.txt"), "added");
        QTRY_VERIFY(leftModel()->rowOf("added.txt") >= 0);
        m_left->view()->setFocus();
        moveCursorTo(m_left, "added.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F5);
        QTRY_VERIFY(rightModel()->rowOf("added.txt") >= 0);
        QVERIFY(QFile::exists(L("unpacked/added.txt")));  // copied, not moved
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());

        answerNextDialog([](QWidget* w) {
            w->findChild<QLineEdit*>()->setText("made");
            acceptDialog(w);
        });
        QTest::keyClick(m_right->view(), Qt::Key_F7);
        QTRY_VERIFY(rightModel()->rowOf("made") >= 0);

        m_right->doRename("added.txt", "renamed.txt");
        QTRY_VERIFY(rightModel()->rowOf("renamed.txt") >= 0);
        QVERIFY(rightModel()->rowOf("added.txt") < 0);

        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        moveCursorTo(m_right, "inner.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_right->view(), Qt::Key_F8);
        QTRY_VERIFY(rightModel()->rowOf("inner.txt") < 0);
        QString err;
        QCOMPARE(readFile(extractToCache(R("pack.zip"), "sub/renamed.txt", &err)), QByteArray("added"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();

        // F4 edits a copy; every save goes back into the archive.
        const QString editorScript = m_tmp.filePath("archive-editor.sh");
        writeFile(editorScript, "#!/bin/sh\nprintf 'edited in zip' > \"$1\"\n");
        QFile::setPermissions(editorScript, QFile::permissions(editorScript) | QFile::ExeOwner);
        QSettings().setValue("tools/editor", editorScript);
        moveCursorTo(m_right, "renamed.txt");
        QTest::keyClick(m_right->view(), Qt::Key_F4);
        QTRY_COMPARE_WITH_TIMEOUT(readFile(extractToCache(R("pack.zip"), "sub/renamed.txt", &err)),
                                  QByteArray("edited in zip"), 10000);
        QSettings().remove("tools/editor");
        QTRY_VERIFY(rightModel()->rowOf("renamed.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();

        // Backspace climbs out of the archive and lands on it.
        QTest::keyClick(m_right->view(), Qt::Key_Backspace);
        QTRY_COMPARE(rightModel()->path(), R("pack.zip"));
        QTest::keyClick(m_right->view(), Qt::Key_Backspace);
        QTRY_COMPARE(rightModel()->path(), R());
        QCOMPARE(m_right->currentName(), QString("pack.zip"));
        QVERIFY(!m_right->inArchive());

        // Alt+F9 unpacks the whole archive into the other panel.
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_right->view(), Qt::Key_F9, Qt::AltModifier);
        QTRY_VERIFY(QFile::exists(L("unpacked/sub/deep")));  // single top folder: no extra level

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
    }

    void multiRenameAndUndo()
    {
        QVERIFY(QDir().mkpath(L("mr")));
        for (const char* n : {"b.txt", "a.txt", "c.txt", "keep.md"})
            writeFile(L(QString("mr/") + n), n);
        m_left->navigate(L("mr"));
        QTRY_COMPARE(leftModel()->path(), L("mr"));
        QVERIFY(leftModel()->markByPattern("*.txt", true) == 3);

        answerNextDialog([](QWidget* w) {
            auto* dlg = qobject_cast<MultiRenameDialog*>(w);
            QVERIFY(dlg);
            // Typing "{" offers the fields; Tab takes the highlighted one.
            dlg->templateEdit()->clear();
            dlg->templateEdit()->setFocus();
            QTest::keyClicks(dlg->templateEdit(), "img_{n");
            QTRY_VERIFY(dlg->completionPopup()->isVisible());
            QVERIFY(dlg->completionPopup()->currentItem()->text().startsWith("name"));
            QTest::keyClick(dlg->templateEdit(), Qt::Key_Escape);  // closes the list, not the dialog
            QVERIFY(!dlg->completionPopup()->isVisible());
            QVERIFY(dlg->isVisible());
            QTest::keyClicks(dlg->templateEdit(), ":");
            QTRY_VERIFY(dlg->completionPopup()->isVisible());  // counter styles
            dlg->templateEdit()->setText("img_{n}{e");
            dlg->templateEdit()->setCursorPosition(dlg->templateEdit()->text().size());
            dlg->templateEdit()->setFocus();
            QTest::keyClicks(dlg->templateEdit(), "x");
            QTRY_VERIFY(dlg->completionPopup()->isVisible());
            QTest::keyClick(dlg->templateEdit(), Qt::Key_Tab);
            QCOMPARE(dlg->templateEdit()->text(), QString("img_{n}{ext}"));
            QTRY_VERIFY(dlg->renameButton()->isEnabled());
            QCOMPARE(dlg->renameButton()->text(), QString("Rename 3"));
            dlg->renameButton()->click();
        });
        QTest::keyClick(m_left->view(), Qt::Key_M, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(L("mr/img_1.txt")));
        QCOMPARE(readName(L("mr/img_1.txt")), QByteArray("a.txt"));  // listing order: a, b, c
        QTRY_COMPARE(readName(L("mr/img_3.txt")), QByteArray("c.txt"));
        QVERIFY(QFile::exists(L("mr/keep.md")));
        QTRY_VERIFY(leftModel()->rowOf("img_2.txt") >= 0);

        // A mask producing a clash keeps the Rename button disabled.
        m_window->activateWindow();  // offscreen: the window stays inactive after a dialog
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        leftModel()->markByPattern("*", true);
        auto clashChecked = std::make_shared<bool>(false);
        answerNextDialog([clashChecked](QWidget* w) {
            auto* dlg = qobject_cast<MultiRenameDialog*>(w);
            QVERIFY(dlg);
            dlg->templateEdit()->setText("same");
            QTest::qWait(100);
            *clashChecked = !dlg->renameButton()->isEnabled();
            dlg->reject();
        });
        QTest::keyClick(m_left->view(), Qt::Key_M, Qt::ControlModifier);
        QTRY_VERIFY(*clashChecked);
        QTRY_VERIFY(QApplication::activeModalWidget() == nullptr);
        leftModel()->markAll(false);

        // Undo restores the old names.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QTest::keyClick(m_left->view(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(L("mr/a.txt")));
        QVERIFY(QFile::exists(L("mr/c.txt")));
        QVERIFY(!QFile::exists(L("mr/img_1.txt")));

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // GUI editors that hand the file to a window and return get their wait
    // flag, so the names aren't read before they are edited.
    void editorWaitFlags()
    {
        auto restore = qScopeGuard([] { QSettings().remove("tools/nameEditor"); });
        QString error;
        auto argv = [&](const QString& editor) {
            QSettings().setValue("tools/nameEditor", editor);
            return EditNamesSession::editorCommand("/t/names.txt", &error);
        };
        QCOMPARE(argv("code"), QStringList({"code", "--wait", "/t/names.txt"}));
        QCOMPARE(argv("/usr/local/bin/code %f"), QStringList({"/usr/local/bin/code", "--wait", "/t/names.txt"}));
        QCOMPARE(argv("code -w"), QStringList({"code", "-w", "/t/names.txt"}));  // already waits
        QCOMPARE(argv("code --new-window --wait"), QStringList({"code", "--new-window", "--wait", "/t/names.txt"}));
        QCOMPARE(argv("subl"), QStringList({"subl", "-w", "/t/names.txt"}));
        QCOMPARE(argv("zed"), QStringList({"zed", "--wait", "/t/names.txt"}));
        QCOMPARE(argv("kate -b"), QStringList({"kate", "-b", "/t/names.txt"}));  // not one of them
        QCOMPARE(argv("vim"), QStringList({"vim", "/t/names.txt"}));
        // Names Arch packages use.
        QCOMPARE(argv("zeditor"), QStringList({"zeditor", "--wait", "/t/names.txt"}));
        QCOMPARE(argv("code-oss"), QStringList({"code-oss", "--wait", "/t/names.txt"}));
        QCOMPARE(argv("vscodium"), QStringList({"vscodium", "--wait", "/t/names.txt"}));

        // A GUI editor in $VISUAL runs without a terminal around it.
        QSettings().remove("tools/nameEditor");
        const QByteArray oldVisual = qgetenv("VISUAL");
        const bool hadVisual = qEnvironmentVariableIsSet("VISUAL");
        auto restoreVisual = qScopeGuard([&] {
            if (hadVisual)
                qputenv("VISUAL", oldVisual);
            else
                qunsetenv("VISUAL");
        });
        qputenv("VISUAL", "code");
        QCOMPARE(EditNamesSession::editorCommand("/t/names.txt", &error),
                 QStringList({"code", "--wait", "/t/names.txt"}));
    }

    void renameInTextEditor()
    {
        QVERIFY(QDir().mkpath(L("ed")));
        for (const char* n : {"one.txt", "two.txt", "three.log"})
            writeFile(L(QString("ed/") + n), n);
        m_left->navigate(L("ed"));
        QTRY_COMPARE(leftModel()->path(), L("ed"));
        auto useEditor = [](const QString& cmd) { QSettings().setValue("tools/nameEditor", cmd); };

        // The "editor" swaps .txt for .md on every line.
        useEditor("sed -i.bak s/\\.txt$/.md/ %f");
        leftModel()->markByPattern("*", true);
        answerNextDialog([](QWidget* w) {
            auto* dlg = qobject_cast<RenameConfirmDialog*>(w);
            QVERIFY(dlg);
            QVERIFY(dlg->renameButton()->isEnabled());
            dlg->renameButton()->click();
        });
        QTest::keyClick(m_left->view(), Qt::Key_E, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(L("ed/one.md")));
        QVERIFY(QFile::exists(L("ed/two.md")));
        QVERIFY(QFile::exists(L("ed/three.log")));
        QTRY_VERIFY(leftModel()->rowOf("one.md") >= 0);

        // A deleted line: warn, rename nothing.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        useEditor("sed -i.bak 1d %f");
        leftModel()->markByPattern("*", true);
        answerNextDialog([](QWidget* w) {
            auto* box = qobject_cast<QMessageBox*>(w);
            QVERIFY(box);
            QVERIFY(box->text().contains("Expected 3 lines"));
            box->button(QMessageBox::Cancel)->click();
        });
        QTest::keyClick(m_left->view(), Qt::Key_E, Qt::ControlModifier);
        QTRY_VERIFY(QApplication::activeModalWidget() == nullptr);
        QTest::qWait(200);
        QVERIFY(QFile::exists(L("ed/one.md")));

        // Nothing changed: no dialog at all.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        useEditor("true");
        QTest::keyClick(m_left->view(), Qt::Key_E, Qt::ControlModifier);
        QTest::qWait(400);
        QVERIFY(QApplication::activeModalWidget() == nullptr);

        QSettings().remove("tools/nameEditor");
        leftModel()->markAll(false);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void commandPaletteAndJump()
    {
        auto* popup = m_window->findChild<FuzzyPopup*>();
        QVERIFY(popup);

        // Palette: run "Show hidden files" by typing a few letters.
        QSettings().remove("palette/recent");
        QAction* hidden = nullptr;
        for (QAction* a : m_window->actions())
            if (a->text() == QObject::tr("Show hidden files"))
                hidden = a;
        QVERIFY(hidden);
        const bool before = hidden->isChecked();
        QTest::keyClick(m_left->view(), Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "shw hid");
        QTRY_COMPARE(popup->currentItem()->title.startsWith(QObject::tr("Show hidden files")), true);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(!popup->isVisible());
        QCOMPARE(hidden->isChecked(), !before);
        hidden->trigger();  // back to how it was
        QTRY_COMPARE(hidden->isChecked(), before);

        // Used lately: on top of the empty palette, and first among similar
        // matches while typing.
        auto* model = qobject_cast<PopupModel*>(popup->findChild<QListView*>()->model());
        QVERIFY(model);
        auto openPalette = [&] {
            m_left->view()->setFocus();
            QTest::keyClick(m_left->view(), Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
            QTRY_VERIFY(popup->isVisible());
        };
        openPalette();
        QVERIFY(popup->currentItem()->title.startsWith(QObject::tr("Show hidden files")));
        QCOMPARE(model->header(0), QObject::tr("Recently used"));
        QTest::keyClicks(QApplication::focusWidget(), "zoom");
        QTRY_COMPARE(popup->currentItem()->title, QObject::tr("Zoom in"));  // by name
        QTest::keyClicks(QApplication::focusWidget(), " out");
        QTRY_COMPARE(popup->currentItem()->title, QObject::tr("Zoom out"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(!popup->isVisible());
        m_left->zoomBy(0);
        openPalette();
        QCOMPARE(popup->currentItem()->title, QObject::tr("Zoom out"));
        QTest::keyClicks(QApplication::focusWidget(), "zoom");
        QTRY_COMPARE(popup->currentItem()->title, QObject::tr("Zoom out"));  // used lately
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
        QSettings().remove("palette/recent");

        // Visited folders aren't in the palette (Ctrl+J and Ctrl+D have them);
        // Ctrl+D there goes on to the bookmarks.
        m_left->navigate(L("sub/deep"));
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "deep");
        QTRY_VERIFY(!popup->currentItem() || popup->currentItem()->key != L("sub/deep"));
        // Nor the files here: quick search and the filter have them.
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(QApplication::focusWidget(), "file10.txt");
        QTest::qWait(100);
        QVERIFY(!popup->currentItem() || popup->currentItem()->title != QString("file10.txt"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_D, Qt::ControlModifier);
        QTRY_COMPARE(popup->findChild<QLineEdit*>()->placeholderText(), QObject::tr("Type a bookmark's key"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());

        // Jump: visited folders are offered; Enter goes there. Ctrl+J in the
        // palette switches to it, keeping what was typed.
        m_left->navigate(L("sub/deep"));
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "sub");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_J, Qt::ControlModifier);
        QTRY_VERIFY(popup->findChild<QLineEdit*>()->placeholderText().startsWith(QObject::tr("Jump to a folder")));
        QCOMPARE(popup->query(), QString("sub"));
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key.startsWith(L("sub")));
        QTest::keyClicks(QApplication::focusWidget(), " dee");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == L("sub/deep"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());

        // And between the folders and the bookmarks, both ways, as their
        // footers say; a list's own key leaves it as it is.
        QTest::keyClick(m_left->view(), Qt::Key_J, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_J, Qt::ControlModifier);
        QVERIFY(popup->findChild<QLineEdit*>()->placeholderText().startsWith(QObject::tr("Jump to a folder")));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_D, Qt::ControlModifier);
        QTRY_COMPARE(popup->findChild<QLineEdit*>()->placeholderText(), QObject::tr("Type a bookmark's key"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_J, Qt::ControlModifier);
        QTRY_VERIFY(popup->findChild<QLineEdit*>()->placeholderText().startsWith(QObject::tr("Jump to a folder")));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
    }

    // What modal keys can do (a, w, J, K) is a command too: in the palette and
    // the menus, with a key of its own if wanted; w still opens the jobs.
    void modalActionsAreCommands()
    {
        QHash<QString, QAction*> commands;
        for (QAction* a : m_window->actions())
            commands.insert(a->property("commandId").toString(), a);
        for (const char* id : {"create", "jobs", "preview-up", "preview-down"})
            QVERIFY2(commands.contains(id), id);
        auto* jobs = m_window->findChild<JobsPanel*>();
        QVERIFY(jobs);
        QTemporaryDir tmp;  // something to list
        writeFile(tmp.filePath("slow.bin"), QByteArray(1 << 20, 's'));
        auto* job = new CopyJob(CopyJob::Mode::Copy, {tmp.filePath("slow.bin")}, R());
        job->setPaused(true);
        m_window->findChild<JobManager*>()->add(job);
        auto dismiss = qScopeGuard([this, job] { m_window->findChild<JobManager*>()->dismiss(job); });
        const bool was = jobs->isExpanded();
        commands["jobs"]->trigger();
        QCOMPARE(jobs->isExpanded(), !was);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->setVimKeys(true);
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_W);
        QCOMPARE(jobs->isExpanded(), was);
        m_left->setVimKeys(false);
    }

    // Hints name the keys as they are: with modal keys on, the letters.
    void keyHintsFollowModalKeys()
    {
        QAction* vim = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "modal-keys-vim-yazi")
                vim = a;
        QVERIFY(vim);
        auto* trash = static_cast<KeyButton*>(m_window->findChild<QAbstractButton*>("fkey-F8"));
        auto* copy = static_cast<KeyButton*>(m_window->findChild<QAbstractButton*>("fkey-F5"));
        QVERIFY(trash && copy);
        QTRY_COMPARE(trash->keys(), QString("F8"));
        vim->trigger();
        auto off = qScopeGuard([vim] {
            if (vim->isChecked())
                vim->trigger();
        });
        QVERIFY(vim->isChecked());
        QTRY_COMPARE(trash->keys(), QString("d"));
        QCOMPARE(copy->keys(), QString("F5"));  // no letter for it: the F-key still works
        QCOMPARE(m_window->keyHint("command-palette"), QString(":"));
        QCOMPARE(m_window->keyHint("command-palette", false), QKeySequence("Ctrl+Shift+P").toString(QKeySequence::NativeText));
        vim->trigger();
        QTRY_COMPARE(trash->keys(), QString("F8"));
    }

    void undoWithCtrlZ()
    {
        qputenv("XDG_DATA_HOME", QFile::encodeName(m_tmp.filePath("data")));  // private trash
        QVERIFY(QDir().mkpath(m_tmp.filePath("data")));
        QVERIFY(QDir().mkpath(L("u")));
        writeFile(L("u/doc.txt"), "doc");
        m_left->navigate(L("u"));
        QTRY_COMPARE(leftModel()->path(), L("u"));
        auto focusLeft = [this] {
            m_window->activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
            m_left->view()->setFocus();
        };

        // Move to the right panel, then undo: it comes back.
        moveCursorTo(m_left, "doc.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F6);
        QTRY_VERIFY(QFile::exists(R("doc.txt")));
        QTRY_VERIFY(!QFile::exists(L("u/doc.txt")));
        focusLeft();
        QTest::qWait(100);
        QTest::keyClick(m_left->view(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(L("u/doc.txt")));
        QTRY_VERIFY(!QFile::exists(R("doc.txt")));

        // Trash, then undo: restored.
        QTRY_VERIFY(leftModel()->rowOf("doc.txt") >= 0);
        focusLeft();
        moveCursorTo(m_left, "doc.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F8);
        QTRY_VERIFY(!QFile::exists(L("u/doc.txt")));
        focusLeft();
        QTest::qWait(100);
        QTest::keyClick(m_left->view(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(L("u/doc.txt")));
        QCOMPARE(readName(L("u/doc.txt")), QByteArray("doc"));

        // New folder, then undo: gone (it's empty).
        focusLeft();
        answerNextDialog([](QWidget* w) {
            auto* dlg = qobject_cast<QInputDialog*>(w);
            QVERIFY(dlg);
            dlg->setTextValue("fresh/inner");
            dlg->accept();
        });
        QTest::keyClick(m_left->view(), Qt::Key_F7);
        QTRY_VERIFY(QFileInfo(L("u/fresh/inner")).isDir());
        focusLeft();
        QTest::keyClick(m_left->view(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!QFile::exists(L("u/fresh")));

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void filterAsYouType()
    {
        QVERIFY(QDir().mkpath(L("flt/inside")));
        for (const char* n : {"alpha.txt", "beta.txt", "gamma.jpg", "alpine.jpg"})
            writeFile(L(QString("flt/") + n), n);
        m_left->navigate(L("flt"));
        QTRY_COMPARE(leftModel()->path(), L("flt"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();

        auto visible = [this] {
            QStringList out;
            for (int r = 0; r < leftModel()->count(); ++r)
                if (!leftModel()->entry(r)->isParent)
                    out << leftModel()->entry(r)->name;
            return out;
        };
        QTest::keyClick(m_left->view(), Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QTest::keyClicks(QApplication::focusWidget(), "al");
        QTRY_COMPARE(visible(), QStringList({"alpha.txt", "alpine.jpg"}));
        QTest::keyClicks(QApplication::focusWidget(), " *.jpg");
        QTRY_COMPARE(visible(), QStringList({"alpine.jpg"}));
        QCOMPARE(m_left->currentName(), QString("alpine.jpg"));
        // Of several patterns one is enough, as in a shell.
        QTest::keyClicks(QApplication::focusWidget(), " *.txt");
        QTRY_COMPARE(visible(), QStringList({"alpha.txt", "alpine.jpg"}));
        for (int i = 0; i < 6; ++i)
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backspace);
        QTRY_COMPARE(visible(), QStringList({"alpine.jpg"}));
        // As through all subfolders: a capital makes the case count.
        auto* field = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(field);
        const QString kept = field->text();
        field->setText("ALP");
        QTRY_COMPARE(visible(), QStringList());
        field->setText("alp");
        QTRY_COMPARE(visible(), QStringList({"alpha.txt", "alpine.jpg"}));
        field->setText(kept);
        QTRY_COMPARE(visible(), QStringList({"alpine.jpg"}));

        // Live updates respect the filter.
        writeFile(L("flt/also.jpg"), "x");     // "al" + jpg: shows up
        writeFile(L("flt/other.jpg"), "x");    // hidden
        QTRY_VERIFY(leftModel()->rowOf("also.jpg") >= 0);
        QTest::qWait(300);
        QCOMPARE(leftModel()->rowOf("other.jpg"), -1);

        // Esc brings everything back.
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(leftModel()->rowOf("other.jpg") >= 0);
        QCOMPARE(leftModel()->rowOf("beta.txt") >= 0, true);

        // A new folder starts unfiltered.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_F, Qt::ControlModifier);
        QTest::keyClicks(QApplication::focusWidget(), "inside");
        QTRY_COMPARE(visible(), QStringList({"inside"}));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        moveCursorTo(m_left, "inside");
        QTest::keyClick(m_left->view(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), L("flt/inside"));
        QCOMPARE(leftModel()->filter(), QString());
        QTest::keyClick(m_left->view(), Qt::Key_Backspace);
        QTRY_COMPARE(leftModel()->path(), L("flt"));
        QVERIFY(leftModel()->rowOf("beta.txt") >= 0);

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Alt+A: the permissions editor, with the octal field and extra people.
    void permissionsEditor()
    {
        QVERIFY(QDir().mkpath(L("pe")));
        writeFile(L("pe/doc.txt"), "x");
        ::chmod(QFile::encodeName(L("pe/doc.txt")).constData(), 0600);
        m_left->navigate(L("pe"));
        QTRY_COMPARE(leftModel()->path(), L("pe"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "doc.txt");
        const bool acl = readPermissions(L("pe/doc.txt")).aclSupported;
        auto checked = std::make_shared<bool>(false);
        answerNextDialog([acl, checked](QWidget* w) {
            auto* dlg = qobject_cast<PermissionsDialog*>(w);
            QVERIFY(dlg);
            QCOMPARE(dlg->octalEdit()->text(), QString("600"));
            QVERIFY(!dlg->applyButton()->isEnabled());  // nothing changed yet
            dlg->bitBox(1, 0)->click();                  // group may read
            QCOMPARE(dlg->octalEdit()->text(), QString("640"));
            dlg->octalEdit()->setText("644");            // typed as a number
            emit dlg->octalEdit()->textEdited("644");
            QVERIFY(dlg->bitBox(2, 0)->isChecked());
            if (acl) {
                dlg->addEdit()->setText("nobody");
                QTest::keyClick(dlg->addEdit(), Qt::Key_Return);
            }
            QVERIFY(dlg->applyButton()->isEnabled());
            *checked = true;
            dlg->applyButton()->click();
        });
        QTest::keyClick(m_left->view(), Qt::Key_A, Qt::AltModifier);
        QTRY_VERIFY(*checked);
        QTRY_COMPARE(readPermissions(L("pe/doc.txt")).mode, 0644u);
        if (acl) {
            QTRY_COMPARE(readPermissions(L("pe/doc.txt")).acl.size(), 1);
            QCOMPARE(readPermissions(L("pe/doc.txt")).acl[0].perms, uint32_t(PermRead));
        }
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Alt+Shift+C: compute and save checksums, then check them.
    void checksumRoundTrip()
    {
        QVERIFY(QDir().mkpath(L("ck")));
        writeFile(L("ck/one.iso"), "first");
        writeFile(L("ck/two.iso"), "second");
        writeFile(L("ck/three.iso"), "third");
        QString saved;
        {
            ChecksumDialog make({L("ck/one.iso"), L("ck/two.iso"), L("ck/three.iso")}, m_window.get());
            make.show();
            QVERIFY(!make.isVerifying());
            QTRY_VERIFY(!make.isBusy());
            QCOMPARE(make.list()->topLevelItem(0)->text(1).size(), 64);  // SHA-256 by default
            make.saveOne();
            saved = make.saved();
        }
        // Directory input is walked asynchronously on a worker thread.
        {
            ChecksumDialog dirSum({L("ck")}, m_window.get());
            dirSum.show();
            QVERIFY(!dirSum.isVerifying());
            QTRY_VERIFY(!dirSum.isBusy());
            QVERIFY(dirSum.list()->topLevelItemCount() >= 3);
        }
        QCOMPARE(saved, L("ck/ck.sha256"));
        writeFile(L("ck/two.iso"), "changed!");
        QFile::remove(L("ck/three.iso"));
        ChecksumDialog check({saved}, m_window.get());
        check.show();
        QVERIFY(check.isVerifying());
        QTRY_VERIFY(!check.isBusy());
        QCOMPARE(check.summary(), QObject::tr("%1 OK · %2 different · %3 missing").arg(1).arg(1).arg(1));
    }

    // Ctrl+Shift+U: disk usage, browse down and up, delete with sizes updating.
    void diskUsageWindow()
    {
        QVERIFY(QDir().mkpath(L("du/videos")));
        QVERIFY(QDir().mkpath(L("du/docs")));
        writeFile(L("du/videos/film.mkv"), QByteArray(3 << 20, 'v'));
        writeFile(L("du/videos/clip.mp4"), QByteArray(1 << 20, 'c'));
        writeFile(L("du/docs/a.txt"), "a");
        DiskUsageDialog dlg(L("du"), false, m_window.get());
        dlg.show();
        QTRY_VERIFY(!dlg.isCounting());
        QCOMPARE(dlg.list()->topLevelItem(0)->text(0), QString("videos"));  // biggest first
        dlg.list()->setCurrentItem(dlg.list()->topLevelItem(0));
        QTest::keyClick(dlg.list(), Qt::Key_Return);
        QCOMPARE(dlg.current()->name, QString("videos"));
        QCOMPARE(dlg.list()->topLevelItem(0)->text(0), QString("film.mkv"));
        const int64_t before = dlg.current()->parent->size;
        QSignalSpy deleted(&dlg, &DiskUsageDialog::deleteRequested);
        dlg.list()->setCurrentItem(dlg.list()->topLevelItem(0));
        dlg.deleteSelected(false);
        QCOMPARE(deleted.size(), 1);
        QCOMPARE(deleted.first().at(0).toStringList(), QStringList({L("du/videos/film.mkv")}));
        QVERIFY(dlg.current()->parent->size < before);
        QTest::keyClick(dlg.list(), Qt::Key_Backspace);
        QCOMPARE(dlg.current()->name, L("du"));
        QCOMPARE(dlg.list()->currentItem()->text(0), QString("videos"));  // back on the folder we came from
    }

    // Alt+Shift+F7: duplicates, keep one of each, the rest to the trash.
    void duplicateFinder()
    {
        QVERIFY(QDir().mkpath(L("dup/a")));
        QVERIFY(QDir().mkpath(L("dup/b")));
        writeFile(L("dup/a/song.mp3"), QByteArray(200000, 's'));
        writeFile(L("dup/b/song (1).mp3"), QByteArray(200000, 's'));
        writeFile(L("dup/b/song (2).mp3"), QByteArray(200000, 's'));
        writeFile(L("dup/a/unique.txt"), "only one");
        QFile f(L("dup/a/song.mp3"));  // the oldest copy
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(QDateTime::currentDateTime().addDays(-30), QFileDevice::FileModificationTime));
        f.close();
        m_left->navigate(L("dup"));
        QTRY_COMPARE(leftModel()->path(), L("dup"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        auto checked = std::make_shared<bool>(false);
        answerNextDialog([checked](QWidget* w) {
            auto* dlg = qobject_cast<DuplicatesDialog*>(w);
            QVERIFY(dlg);
            dlg->search();
            QTRY_VERIFY(!dlg->isSearching());
            QCOMPARE(dlg->results()->topLevelItemCount(), 1);
            QCOMPARE(dlg->results()->topLevelItem(0)->childCount(), 3);
            dlg->keep(false);  // the oldest stays
            QCOMPARE(dlg->ticked().size(), 2);
            QVERIFY(!dlg->ticked().contains(dlg->results()->topLevelItem(0)->child(0)->data(0, Qt::UserRole).toString()));
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text().startsWith(QObject::tr("Move")))
                    b->click();
            QCOMPARE(dlg->results()->topLevelItemCount(), 0);  // one left: not a duplicate anymore
            *checked = true;
            dlg->accept();
        });
        QTest::keyClick(m_left->view(), Qt::Key_F7, Qt::AltModifier | Qt::ShiftModifier);
        QTRY_VERIFY(*checked);
        QTRY_VERIFY(!QFile::exists(L("dup/b/song (1).mp3")) && !QFile::exists(L("dup/b/song (2).mp3")));
        QVERIFY(QFile::exists(L("dup/a/song.mp3")));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Ctrl+Shift+F1: thumbnails in a grid, remembered for the folder.
    void thumbnailGrid()
    {
        QVERIFY(QDir().mkpath(L("photos/inner")));
        const QList<QColor> colors = {Qt::red, Qt::green, Qt::blue, Qt::yellow, Qt::magenta, Qt::cyan};
        for (int i = 0; i < colors.size(); ++i) {
            QImage img(400, 300, QImage::Format_RGB32);
            img.fill(colors[i]);
            QVERIFY(img.save(L(QString("photos/p%1.jpg").arg(i)), "JPG"));
        }
        writeFile(L("photos/notes.txt"), "text");
        m_left->navigate(L("photos"));
        QTRY_COMPARE(leftModel()->path(), L("photos"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        QVERIFY(!m_left->view()->thumbnails());
        QTest::keyClick(m_left->view(), Qt::Key_F1, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(m_left->view()->thumbnails());
        ThumbGrid* grid = m_left->view()->thumbGrid();
        QTRY_VERIFY(grid->isVisible());

        // The pictures show up (made in the background).
        auto colorIn = [&](int row) {
            const QImage shot = grid->grab().toImage();
            const QRect r = grid->cellRect(row);
            return shot.pixelColor(r.left() + 8 + grid->cellSize() / 2, r.top() + 8 + grid->cellSize() / 2);
        };
        const int p2 = leftModel()->rowOf("p2.jpg");
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(colorIn(p2).blue() - 255) < 40 && colorIn(p2).red() < 60, 10000);

        // Arrows: sideways one, up/down a row.
        m_left->view()->setCurrentRow(0);
        QTest::keyClick(m_left->view(), Qt::Key_Right);
        QCOMPARE(m_left->view()->currentRow(), 1);
        QTest::keyClick(m_left->view(), Qt::Key_Down);
        QCOMPARE(m_left->view()->currentRow(), qMin(1 + grid->columns(), leftModel()->count() - 1));

        // Per-folder mode (default): thumbnails stay on photos, while an
        // unconfigured subfolder uses the default list view; coming back restores it.
        QVERIFY(!m_left->view()->verticalScrollBar()->isVisible());  // only the grid's own scrollbar
        moveCursorTo(m_left, "inner");
        QTest::keyClick(m_left->view(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), L("photos/inner"));
        QVERIFY(!m_left->view()->thumbnails());
        QTest::keyClick(m_left->view(), Qt::Key_Backspace);
        QTRY_COMPARE(leftModel()->path(), L("photos"));
        QVERIFY(m_left->view()->thumbnails());
        QCOMPARE(m_left->tabGrids(), QList<bool>{true});  // saved with the tabs

        // With per-folder views off, the grid belongs to the tab and stays while moving around.
        {
            auto restorePerFolder = qScopeGuard([] { FolderViews::setEnabled(true); });
            FolderViews::setEnabled(false);
            moveCursorTo(m_left, "inner");
            QTest::keyClick(m_left->view(), Qt::Key_Return);
            QTRY_COMPARE(leftModel()->path(), L("photos/inner"));
            QVERIFY(m_left->view()->thumbnails());
            QTest::keyClick(m_left->view(), Qt::Key_Backspace);
            QTRY_COMPARE(leftModel()->path(), L("photos"));
            QVERIFY(m_left->view()->thumbnails());
        }

        // Zoom: the slider and Ctrl+= / Ctrl+0 change the grid of both panels.
        auto* percent = m_left->findChild<QLabel*>("zoomPercent");
        QVERIFY(percent);
        const int before = grid->cellSize();
        QTest::keyClick(m_left->view(), Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(grid->cellSize(), before + ThumbGrid::kSizeStep);
        QCOMPARE(percent->text(), "111%");
        QTest::keyClick(m_left->view(), Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(grid->cellSize(), int(ThumbGrid::kDefaultSize));
        QCOMPARE(percent->text(), "100%");

        QTest::keyClick(m_left->view(), Qt::Key_F1, Qt::ControlModifier | Qt::ShiftModifier);  // off again
        QVERIFY(!m_left->view()->thumbnails());
        FolderViews::instance().reset(L("photos"));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void perFolderSettings()
    {
        auto restore = qScopeGuard([this] {
            FolderViews::setEnabled(true);
            QSettings().remove("view/perFolder");
            FolderViews::instance().resetAll();
            m_left->setDefaultSortSpec({SortColumn::Name, false, true});
            m_left->navigate(L());
        });

        QVERIFY(QDir().mkpath(L("pfs-a/sub")));
        QVERIFY(QDir().mkpath(L("pfs-b")));
        writeFile(L("pfs-a/small.txt"), "1");
        writeFile(L("pfs-a/big.txt"), QByteArray(1000, 'b'));
        writeFile(L("pfs-b/alpha.txt"), "a");
        writeFile(L("pfs-b/zeta.txt"), QByteArray(500, 'z'));

        m_left->setDefaultSortSpec({SortColumn::Name, false, true});
        m_left->navigate(L("pfs-a"));
        QTRY_COMPARE(leftModel()->path(), L("pfs-a"));
        m_left->view()->setFocus();

        // Sort by size descending, turn foldersFirst off, and switch to thumbnails in pfs-a.
        QTest::keyClick(m_left->view(), Qt::Key_F6, Qt::ControlModifier);
        QCOMPARE(m_left->sortSpec().column, SortColumn::Size);
        QVERIFY(m_left->sortSpec().descending);
        QAction* foldersFirst = nullptr;
        QAction* resetView = nullptr;
        for (auto* a : m_window->findChildren<QAction*>()) {
            const QString id = a->property("commandId").toString();
            if (id == "folders-first")
                foldersFirst = a;
            else if (id == "reset-folder-view")
                resetView = a;
        }
        QVERIFY(foldersFirst && resetView);
        foldersFirst->trigger();
        QVERIFY(!m_left->sortSpec().foldersFirst);
        m_left->toggleThumbnails();
        QVERIFY(m_left->view()->thumbnails());
        QVERIFY(FolderViews::instance().has(L("pfs-a")));

        // Unconfigured folder (and subfolder of pfs-a) uses panel default sort and list view.
        m_left->navigate(L("pfs-a/sub"));
        QTRY_COMPARE(leftModel()->path(), L("pfs-a/sub"));
        QCOMPARE(m_left->sortSpec(), SortSpec({SortColumn::Name, false, true}));
        QVERIFY(!m_left->view()->thumbnails());
        QVERIFY(foldersFirst->isChecked());

        m_left->navigate(L("pfs-b"));
        QTRY_COMPARE(leftModel()->path(), L("pfs-b"));
        QCOMPARE(m_left->sortSpec(), SortSpec({SortColumn::Name, false, true}));
        QVERIFY(!m_left->view()->thumbnails());

        // Returning to pfs-a restores its saved sort, foldersFirst, and thumbnail mode.
        m_left->navigate(L("pfs-a"));
        QTRY_COMPARE(leftModel()->path(), L("pfs-a"));
        QCOMPARE(m_left->sortSpec(), SortSpec({SortColumn::Size, true, false}));
        QVERIFY(m_left->view()->thumbnails());
        QVERIFY(!foldersFirst->isChecked());
        QCOMPARE(m_left->view()->header()->sortIndicatorSection(), int(SortColumn::Size));
        QCOMPARE(m_left->view()->header()->sortIndicatorOrder(), Qt::DescendingOrder);

        // Panel default sort stayed untouched when pfs-a was changed.
        QCOMPARE(m_left->defaultSortSpec(), SortSpec({SortColumn::Name, false, true}));

        // Settings → Appearance & view toggle turns per-folder mode off and back on live.
        {
            SettingsDialog dlg(m_window.get());
            dlg.show();
            dlg.findChild<QListWidget*>()->setCurrentRow(0);
            QCheckBox* box = nullptr;
            for (auto* c : dlg.findChildren<QCheckBox*>())
                if (c->text() == QObject::tr("Remember sort and view per folder"))
                    box = c;
            QVERIFY(box && box->isChecked());
            box->setChecked(false);
            QVERIFY(!FolderViews::enabled());
            QCOMPARE(QSettings().value("view/perFolder").toBool(), false);
            QCOMPARE(m_left->sortSpec(), SortSpec({SortColumn::Name, false, true}));
            box->setChecked(true);
            QVERIFY(FolderViews::enabled());
            QCOMPARE(m_left->sortSpec(), SortSpec({SortColumn::Size, true, false}));
            QVERIFY(m_left->view()->thumbnails());
        }

        // Reset folder view command restores pfs-a to the default view and forgets it.
        resetView->trigger();
        QVERIFY(!FolderViews::instance().has(L("pfs-a")));
        QCOMPARE(m_left->sortSpec(), SortSpec({SortColumn::Name, false, true}));
        QVERIFY(!m_left->view()->thumbnails());
        QVERIFY(foldersFirst->isChecked());
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void compareRemoteFiles()
    {
        // Diff can't read server locations: Tandem downloads first, and a
        // failed diff never reads as "identical".
        QTemporaryDir serverDir, localDir;
        writeFile(serverDir.filePath("a.txt"), "server\n");
        writeFile(localDir.filePath("a.txt"), "local\n");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        auto unregister = qScopeGuard([] { registerBackend("test", nullptr); });
        const QVariant oldTool = QSettings().value("tools/diff");
        auto restore = qScopeGuard([oldTool] {
            if (oldTool.isValid())
                QSettings().setValue("tools/diff", oldTool);
            else
                QSettings().remove("tools/diff");
        });
        QSettings().setValue("tools/diff", "/nonexistent/tandem-diff");  // use the built-in view
        if (QStandardPaths::findExecutable("diff").isEmpty())
            QSKIP("diff is not installed");

        SyncDialog dlg(localDir.path(), "test://srv/", [](const SyncPlan&) { return QList<Job*>{}; }, m_window.get());
        dlg.show();
        QTRY_VERIFY(!dlg.isComparing());
        dlg.model()->setShown(SyncModel::GroupDiffers, true);
        const int row = dlg.model()->rowOf("a.txt");
        QVERIFY(row >= 0);
        dlg.view()->setCurrentIndex(dlg.model()->index(row, 0));
        QTest::keyClick(dlg.view(), Qt::Key_Return);
        QPlainTextEdit* text = nullptr;
        QTRY_VERIFY((text = dlg.findChild<QPlainTextEdit*>()) != nullptr);
        QVERIFY(text->toPlainText().contains("-local"));
        QVERIFY(text->toPlainText().contains("+server"));
    }

    void backgroundRefreshKeepsLatestCursorAndMarks()
    {
        QTemporaryDir serverDir;
        writeFile(serverDir.filePath("a.txt"), "a");
        writeFile(serverDir.filePath("b.txt"), "b");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        auto unregister = qScopeGuard([] { registerBackend("test", nullptr); });
        m_right->navigate("test://srv/");
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/"));
        moveCursorTo(m_right, "a.txt");
        backend->latencyMs = 250;
        m_right->refresh();
        QVERIFY(m_right->tab()->isLoading());
        moveCursorTo(m_right, "b.txt");
        rightModel()->setMarked(rightModel()->rowOf("b.txt"), true);
        QTRY_VERIFY(!m_right->tab()->isLoading());
        QCOMPARE(m_right->currentName(), QString("b.txt"));
        QVERIFY(rightModel()->markedNames().contains("b.txt"));
        backend->latencyMs = 0;
        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        QVERIFY(ioPool()->waitForDone(5000));
    }

    // Ctrl+C on a server, Ctrl+V in a local folder (and back) copies the files.
    void clipboardWithServer()
    {
        QTemporaryDir serverDir;
        writeFile(serverDir.filePath("from server.txt"), "s");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        auto unregister = qScopeGuard([] { registerBackend("test", nullptr); });
        QVERIFY(QDir().mkpath(L("clip")));
        writeFile(L("clip/local.txt"), "l");
        m_left->navigate(L("clip"));
        QTRY_COMPARE(leftModel()->path(), L("clip"));
        m_right->navigate("test://srv/");
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/"));
        QTRY_VERIFY(rightModel()->rowOf("from server.txt") >= 0);

        moveCursorTo(m_right, "from server.txt");
        m_right->view()->setFocus();
        QTest::keyClick(m_right->view(), Qt::Key_C, Qt::ControlModifier);
        // Other programs get a real server URL, not a local file.
        const QList<QUrl> urls = QApplication::clipboard()->mimeData()->urls();
        QCOMPARE(urls.size(), 1);
        QCOMPARE(urls.first().scheme(), QString("test"));
        QCOMPARE(urls.first().path(), QString("/from server.txt"));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(readFile(L("clip/from server.txt")), QByteArray("s"), 5000);

        moveCursorTo(m_left, "local.txt");
        QTest::keyClick(m_left->view(), Qt::Key_C, Qt::ControlModifier);
        m_right->view()->setFocus();
        QTest::keyClick(m_right->view(), Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(readFile(serverDir.filePath("local.txt")), QByteArray("l"), 5000);

        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        QVERIFY(ioPool()->waitForDone(5000));
    }

    // A jump host: another saved SSH server, its name followed on rename;
    // the address from there and the home network only once one is chosen.
    void savedServerJumpHost()
    {
        ServerList& list = ServerList::instance();
        const QList<SavedServer> before = list.servers();
        setLocalAddressesForTests(QList<Subnet>{*Subnet::parse("192.168.5.20/24")});
        auto restore = qScopeGuard([&] {
            list.save(before);
            setLocalAddressesForTests(std::nullopt);
        });
        SavedServer vps, desk, nas;
        vps.name = "vps";
        vps.host = "vps.example.org";
        desk.name = "desk";
        desk.host = "192.168.5.10";
        nas.name = "nas";
        nas.type = "smb";
        nas.host = "nas.lan";
        QVERIFY(list.save({vps, desk, nas}));

        ServersDialog dlg(m_window.get(), "sftp://192.168.5.10/");
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        QCOMPARE(dlg.list()->currentRow(), 1);
        auto* jump = dlg.findChild<QComboBox*>("jump");
        auto* address = dlg.findChild<QLineEdit*>("jumpAddress");
        auto* directIn = dlg.findChild<QLineEdit*>("directIn");
        QVERIFY(jump && address && directIn);
        QCOMPARE(jump->count(), 2);  // none, vps: not itself, not the SMB share
        QVERIFY(!address->isVisibleTo(&dlg));
        jump->setCurrentIndex(jump->findData("vps"));
        QVERIFY(address->isVisibleTo(&dlg));
        address->setText("10.10.0.2");
        QPushButton* useNetwork = nullptr;
        for (auto* b : dlg.findChildren<QPushButton*>())
            if (b->text() == QObject::tr("Use %1").arg("192.168.5.0/24"))
                useNetwork = b;
        QVERIFY(useNetwork);
        useNetwork->click();
        QCOMPARE(directIn->text(), QString("192.168.5.0/24"));

        // A network that doesn't read isn't saved.
        directIn->setText("home");
        QVERIFY(!dlg.save());
        directIn->setText("192.168.5.0/24");

        // Renaming the jump host keeps desk going through it.
        dlg.list()->setCurrentRow(0);
        dlg.findChild<QLineEdit*>("name")->setText("gateway");
        QCOMPARE(dlg.servers()[1].jump, QString("gateway"));
        QVERIFY(dlg.save());
        const SavedServer saved = list.servers()[1];
        QCOMPARE(saved.jump, QString("gateway"));
        QCOMPARE(saved.jumpAddress, QString("10.10.0.2"));
        QCOMPARE(saved.directIn, QString("192.168.5.0/24"));
        QVERIFY(readFile(list.path()).contains("jump = \"gateway\""));

        // Without the jump host, desk can't be saved.
        dlg.list()->setCurrentRow(0);
        for (auto* b : dlg.findChildren<QPushButton*>())
            if (b->text() == QObject::tr("&Remove"))
                b->click();
        QVERIFY(!dlg.save());
    }

    // Servers: saved with their login, imported from the SSH config, offered
    // under their name in Locations; a recent one is saved with Ctrl+S.
    void savedServersWindow()
    {
        ServerList& list = ServerList::instance();
        const QList<SavedServer> before = list.servers();
        QStringList stored;
        setKeyringHooksForTests({[](const QString&, const QString&, const QString&) { return std::optional<StoredLogin>(); },
                                 [&stored](const QString& protocol, const QString& server, const StoredLogin& login) {
                                     stored << protocol + " " + server + " " + login.domain + "\\" + login.user + " " + login.password;
                                     return true;
                                 }});
        auto restore = qScopeGuard([&] {
            QVERIFY(ioPool()->waitForDone(5000));
            setKeyringHooksForTests({});
            list.save(before);
            Network::instance().forgetServer("sftp://zed@other.lan");
        });
        QVERIFY(list.save({}));
        QTemporaryDir tmp;
        writeFile(tmp.filePath("ssh_config"), "Host box\n  HostName box.lan\n  User bob\n  IdentityFile ~/.ssh/box\nHost *\n  User x\n");

        {
            ServersDialog dlg(m_window.get());
            dlg.sshConfigPath = tmp.filePath("ssh_config");
            dlg.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dlg));
            for (auto* b : dlg.findChildren<QPushButton*>())
                if (b->text() == QObject::tr("&Add"))
                    b->click();
            for (auto* b : dlg.findChildren<QToolButton*>())
                if (b->text() == QObject::tr("SMB (Windows share)"))
                    b->click();
            dlg.findChild<QLineEdit*>("name")->setText("Qwertz share");
            dlg.findChild<QLineEdit*>("host")->setText("nas.lan");
            dlg.findChild<QLineEdit*>("user")->setText("bob");
            dlg.findChild<QLineEdit*>("domain")->setText("HOME");
            dlg.findChild<QLineEdit*>("password")->setText("secret");
            dlg.findChild<QLineEdit*>("folder")->setText("media");
            // The port shows the usual one as a hint; empty keeps it.
            auto* port = dlg.findChild<QLineEdit*>("port");
            QCOMPARE(port->placeholderText(), QString("445"));
            port->setText("1445");
            QCOMPARE(dlg.servers().last().port, 1445);
            port->clear();
            QCOMPARE(dlg.servers().last().port, 0);
            QVERIFY(!dlg.findChild<QLineEdit*>("keyFile")->isVisibleTo(&dlg));  // SSH only

            answerNextDialog([](QWidget* w) {
                auto* picks = w->findChild<QListWidget*>();
                QVERIFY(picks);
                QCOMPARE(picks->count(), 1);  // "Host *" isn't a server
                picks->item(0)->setCheckState(Qt::Checked);
                acceptDialog(w);
            });
            dlg.importFromSsh();
            QCOMPARE(dlg.servers().size(), 2);
            QVERIFY(dlg.save());
        }
        QCOMPARE(list.servers().size(), 2);
        QCOMPARE(list.servers()[0].uri(), QString("smb://HOME;bob@nas.lan/media"));
        QCOMPARE(list.servers()[1].uri(), QString("sftp://bob@box.lan"));
        QCOMPARE(list.servers()[1].keyFile, QString("~/.ssh/box"));
        QTRY_COMPARE(stored, QStringList({"smb nas.lan HOME\\bob secret"}));
        QVERIFY(readFile(list.path()).contains("key-file = \"~/.ssh/box\""));
        QVERIFY(!readFile(list.path()).contains("secret"));  // passwords stay in the keyring

        // Locations: saved servers by name; a recent one only when not saved.
        Network::instance().rememberServer("sftp://bob@box.lan");
        Network::instance().rememberServer("sftp://zed@other.lan");
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        auto openLocations = [&]() -> FuzzyPopup* {
            m_left->showLocations();
            FuzzyPopup* popup = nullptr;
            [&] { QTRY_VERIFY([&] {
                for (auto* p : m_window->findChildren<FuzzyPopup*>())
                    if (p->isVisible())
                        popup = p;
                return popup != nullptr;
            }()); }();
            return popup;
        };
        FuzzyPopup* popup = openLocations();
        QVERIFY(popup);
        QTest::keyClicks(QApplication::focusWidget(), "qwertz");
        QTRY_VERIFY(popup->currentItem());
        QCOMPARE(popup->currentItem()->key, QString("saved:smb://HOME;bob@nas.lan/media"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(QApplication::focusWidget(), "bob@box");
        QTRY_VERIFY(popup->currentItem());
        QVERIFY(!popup->currentItem()->key.startsWith("recent:"));  // listed as the saved "box"
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(QApplication::focusWidget(), "other.lan");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == "recent:sftp://zed@other.lan");
        QString offered;
        answerNextDialog([&offered](QWidget* w) {
            if (auto* d = qobject_cast<ServersDialog*>(w))
                offered = d->servers().last().uri();
            QMetaObject::invokeMethod(w, "reject", Qt::QueuedConnection);
        });
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(offered, QString("sftp://zed@other.lan"));
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QCOMPARE(list.servers().size(), 2);  // cancelled: nothing saved

        // Saved and recent servers carry a type badge, the address without
        // its scheme; Ctrl+E opens the saved one in the servers window.
        popup = openLocations();
        QVERIFY(popup);
        QTest::keyClicks(popup->findChild<QLineEdit*>(), "qwertz");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key.startsWith("saved:"));
        QCOMPARE(popup->currentItem()->badge, QString("SMB"));
        QCOMPARE(popup->currentItem()->subtitle, QString("HOME;bob@nas.lan/media"));
        QString shown;
        answerNextDialog([&shown](QWidget* w) {
            if (auto* d = qobject_cast<ServersDialog*>(w))
                shown = d->list()->currentItem() ? d->list()->currentItem()->text() : QString("?");
            QMetaObject::invokeMethod(w, "reject", Qt::QueuedConnection);
        });
        QTest::keyClick(popup->findChild<QLineEdit*>(), Qt::Key_E, Qt::ControlModifier);
        QTRY_COMPARE(shown, QString("Qwertz share"));
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QCOMPARE(list.servers().size(), 2);  // nothing added

        // The same with the mouse: right-click, Edit….
        popup = openLocations();
        QTest::keyClicks(popup->findChild<QLineEdit*>(), "qwertz");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key.startsWith("saved:"));
        shown.clear();
        answerNextDialog([&shown](QWidget* w) {
            if (auto* d = qobject_cast<ServersDialog*>(w))
                shown = d->list()->currentItem() ? d->list()->currentItem()->text() : QString("?");
            QMetaObject::invokeMethod(w, "reject", Qt::QueuedConnection);
        });
        {
            auto* view = popup->findChild<QListView*>();
            const QPoint at = view->visualRect(view->currentIndex()).center();
            chooseFromNextMenu("Edit…");
            QContextMenuEvent menuEvent(QContextMenuEvent::Mouse, at, view->viewport()->mapToGlobal(at));
            QApplication::sendEvent(view->viewport(), &menuEvent);
        }
        QTRY_COMPARE(shown, QString("Qwertz share"));
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QVERIFY(!popup->isVisible());

        // The servers window is offered in the Servers section itself.
        popup = openLocations();
        QTest::keyClicks(popup->findChild<QLineEdit*>(), "edit servers");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->title == "Edit servers…");
        QTest::keyClick(popup->findChild<QLineEdit*>(), Qt::Key_Escape);
    }

    // Server folders notice changes made elsewhere (polled while shown).
    void serverFolderRefreshes()
    {
        QTemporaryDir serverDir;
        writeFile(serverDir.filePath("a.txt"), "a");
        writeFile(serverDir.filePath("b.txt"), "b");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        m_right->navigate("test://srv/");
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/"));
        QTRY_VERIFY(rightModel()->rowOf("b.txt") >= 0);
        QVERIFY(m_right->tab()->needsPolling());
        m_right->view()->setCurrentRow(rightModel()->rowOf("b.txt"));

        const int before = backend->calls;
        m_right->tab()->poll();  // nothing changed: one listing, no reload
        QTRY_VERIFY(backend->calls > before);
        QTest::qWait(100);
        QCOMPARE(m_right->currentName(), QString("b.txt"));

        writeFile(serverDir.filePath("new-from-elsewhere.txt"), "n");  // someone else
        m_right->tab()->poll();
        QTRY_VERIFY(rightModel()->rowOf("new-from-elsewhere.txt") >= 0);
        QCOMPARE(m_right->currentName(), QString("b.txt"));  // the cursor stays
#ifdef Q_OS_MACOS
        QVERIFY(m_left->tab()->needsPolling()); // catches file content/metadata changes beside kqueue
#else
        QVERIFY(!m_left->tab()->needsPolling()); // local folders have inotify
#endif

        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        // A poll can still be reading the mock server after navigation completes.
        QVERIFY(ioPool()->waitForDone(5000));
        registerBackend("test", nullptr);
    }

    // The trash window: lists what's there, restores, deletes for good.
    void trashWindow()
    {
#ifdef Q_OS_MACOS
        QSKIP("macOS Trash browsing is delegated to Finder; native trash/undo is tested separately");
#endif
        QVERIFY(QDir().mkpath(L("tw")));
        writeFile(L("tw/old-report.pdf"), "pdf");
        writeFile(L("tw/gone.txt"), "bye");
        QVERIFY(QFile::moveToTrash(L("tw/old-report.pdf")));
        QVERIFY(QFile::moveToTrash(L("tw/gone.txt")));
        TrashDialog dlg(m_window.get());
        dlg.show();
        QTRY_VERIFY(!dlg.isLoading());
        auto rowOf = [&](const QString& name) -> QTreeWidgetItem* {
            for (int i = 0; i < dlg.list()->topLevelItemCount(); ++i)
                if (dlg.list()->topLevelItem(i)->text(0) == name)
                    return dlg.list()->topLevelItem(i);
            return nullptr;
        };
        QTRY_VERIFY(rowOf("old-report.pdf") && rowOf("gone.txt"));
        QCOMPARE(rowOf("old-report.pdf")->text(1), L("tw"));
        // Filtering must keep focus in the filter field rather than stealing it to the list.
        auto* filter = dlg.findChild<QLineEdit*>();
        QVERIFY(filter);
        dlg.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&dlg));
        filter->setFocus();
        QTest::keyClicks(filter, "old");
        QVERIFY(filter->hasFocus());
        QCOMPARE(dlg.list()->topLevelItemCount(), 1);
        QTest::keyClick(filter, Qt::Key_Escape);
        QVERIFY(filter->text().isEmpty());
        QVERIFY(rowOf("old-report.pdf") && rowOf("gone.txt"));
        // Just deleted, said as the file lists say it.
        QCOMPARE(rowOf("gone.txt")->text(2), FileModel::relativeDate(QDateTime::currentSecsSinceEpoch(), QDateTime::currentDateTime()));
        dlg.list()->clearSelection();
        rowOf("old-report.pdf")->setSelected(true);
        dlg.restoreSelected();
        QTRY_COMPARE(readFile(L("tw/old-report.pdf")), QByteArray("pdf"));
        QTRY_VERIFY(!dlg.isLoading() && !rowOf("old-report.pdf"));
        rowOf("gone.txt")->setSelected(true);
        dlg.deleteSelected(false);
        QTRY_VERIFY(!dlg.isLoading() && !rowOf("gone.txt"));
        QVERIFY(!QFile::exists(L("tw/gone.txt")));
    }

    // Ctrl+Shift+F5: a link in the other panel; Ctrl+Z takes it away again.
    // Alt+F5: the format picks the extension (and typing one picks the
    // format); only ZIP and 7-Zip take a password, typed twice.
    void packDialog()
    {
        QSettings().remove("pack/format");
        auto restore = qScopeGuard([] { QSettings().remove("pack/format"); });
        bool checked = false;
        answerNextDialog([&checked](QWidget* w) {
            auto* target = w->findChild<QLineEdit*>("target");
            auto* format = w->findChild<QComboBox*>("format");
            auto* password = w->findChild<QLineEdit*>("password");
            auto* repeat = w->findChild<QLineEdit*>("repeat");
            auto* buttons = w->findChild<QDialogButtonBox*>();
            QPushButton* ok = buttons->button(QDialogButtonBox::Ok);
            QCOMPARE(target->text(), QString("/data/photos.zip"));
            QCOMPARE(target->selectedText(), QString("photos"));
            format->setCurrentIndex(format->findText("tar.zst", Qt::MatchContains));
            QCOMPARE(target->text(), QString("/data/photos.tar.zst"));
            QVERIFY(!password->isEnabled());
            target->setFocus();
            target->selectAll();
            QTest::keyClicks(target, "/data/pics.zip");
            QVERIFY(format->currentText().contains(".zip"));
            QVERIFY(password->isEnabled());
            password->setText("secret");
            QVERIFY(!ok->isEnabled());  // not repeated yet
            repeat->setText("secreT");
            QVERIFY(!ok->isEnabled());
            repeat->setText("secret");
            QVERIFY(ok->isEnabled());
            checked = true;
            ok->click();
        });
        const auto choice = askPack(m_window.get(), "2 items", "/data/photos");
        QVERIFY(checked);
        QVERIFY(choice);
        QCOMPARE(choice->target, QString("/data/pics.zip"));
        QCOMPARE(choice->password, QString("secret"));
        QCOMPARE(QSettings().value("pack/format").toString(), QString(".zip"));
    }

    // Enter in a conflict overwrites only when that loses nothing newer.
    void conflictDefault()
    {
        auto defaultAnswer = [](int64_t srcTime, int64_t dstTime) {
            PromptRequest req;
            req.kind = PromptRequest::Kind::Conflict;
            req.srcPath = "/a/f";
            req.dstPath = "/b/f";
            req.srcTime = srcTime;
            req.dstTime = dstTime;
            PromptDialog dlg(req, nullptr);
            for (QPushButton* b : dlg.findChildren<QPushButton*>())
                if (b->isDefault())
                    return b->text();
            return QString();
        };
        QCOMPARE(defaultAnswer(2000, 1000), QObject::tr("&Overwrite"));
        QCOMPARE(defaultAnswer(1000, 1000), QObject::tr("&Overwrite"));
        QCOMPARE(defaultAnswer(1000, 2000), QObject::tr("&Skip"));
    }

    // Tab and the arrow keys pick another answer, and Enter then takes it.
    void dialogKeysChooseTheAnswer()
    {
        auto keysThenEnter = [](QMessageBox::StandardButton start, const QList<Qt::Key>& keys) {
            QMessageBox box(QMessageBox::Question, "Move to trash", "Move it?", QMessageBox::Yes | QMessageBox::No);
            box.setDefaultButton(start);
            keepDefaultButton(box);
            box.show();
            box.activateWindow();
            if (!QTest::qWaitForWindowActive(&box))
                return QMessageBox::NoButton;
            for (Qt::Key k : keys)
                QTest::keyClick(QApplication::focusWidget(), k);
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
            return box.standardButton(box.clickedButton());
        };
        QCOMPARE(keysThenEnter(QMessageBox::Yes, {}), QMessageBox::Yes);
        QCOMPARE(keysThenEnter(QMessageBox::Yes, {Qt::Key_Tab}), QMessageBox::No);
        QCOMPARE(keysThenEnter(QMessageBox::No, {Qt::Key_Left}), QMessageBox::Yes);
        QCOMPARE(keysThenEnter(QMessageBox::No, {Qt::Key_Left, Qt::Key_Right}), QMessageBox::No);
        QCOMPARE(keysThenEnter(QMessageBox::Yes, {Qt::Key_Down, Qt::Key_Down}), QMessageBox::Yes);  // wraps

        // The job prompts too, over both rows of buttons.
        PromptRequest req;
        req.kind = PromptRequest::Kind::Error;
        req.srcPath = "/a/f";
        PromptDialog dlg(req, nullptr);
        int result = -1;
        QObject::connect(&dlg, &QDialog::finished, [&result](int r) { result = r; });
        dlg.show();
        dlg.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&dlg));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);  // Retry -> Skip
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_COMPARE(result, int(Answer::Skip));
    }

    // macOS: a button's underlined letter presses it (alone, or with Option
    // in a text field). Installed here by hand; Linux has it built in.
    void dialogLetterKeys()
    {
        std::unique_ptr<QObject> keys(installDialogKeys(qApp));
        auto answerFor = [](QKeyCombination key) {
            PromptRequest req;
            req.kind = PromptRequest::Kind::TrashFailed;
            req.srcPath = "/Volumes/share/f";
            PromptDialog dlg(req, nullptr);
            int result = -1;
            QObject::connect(&dlg, &QDialog::finished, [&result](int r) { result = r; });
            dlg.show();
            dlg.activateWindow();
            if (!QTest::qWaitForWindowActive(&dlg))
                return -2;
            QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : &dlg, key.key(),
                            key.keyboardModifiers());
            QTest::qWaitFor([&] { return result != -1; }, 2000);
            return result;
        };
        QCOMPARE(answerFor(Qt::Key_S), int(Answer::Skip));
        QCOMPARE(answerFor(Qt::Key_A), int(Answer::DeletePermanentlyAll));
        QCOMPARE(answerFor(Qt::ALT | Qt::Key_D), int(Answer::DeletePermanently));
        QCOMPARE(answerFor(Qt::Key_C), int(Answer::Cancel));
        QCOMPARE(answerFor(Qt::Key_Return), int(Answer::DeletePermanently));

        // Typing in a field stays typing; Option+letter still presses.
        QDialog dlg;
        auto* edit = new QLineEdit(&dlg);
        auto* ok = new QPushButton("&Save", &dlg);
        int saved = 0;
        QObject::connect(ok, &QPushButton::clicked, [&saved] { ++saved; });
        auto* layout = new QVBoxLayout(&dlg);
        layout->addWidget(edit);
        layout->addWidget(ok);
        dlg.show();
        dlg.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&dlg));
        edit->setFocus();
        QTest::keyClicks(edit, "ss");
        QCOMPARE(edit->text(), QString("ss"));
        QCOMPARE(saved, 0);
        QTest::keyClick(edit, Qt::Key_S, Qt::AltModifier);
        QTRY_COMPARE(saved, 1);
    }

    void createLinks()
    {
        QVERIFY(QDir().mkpath(L("lk")));
        writeFile(L("lk/target.txt"), "t");
        m_left->navigate(L("lk"));
        m_right->navigate(R());
        QTRY_COMPARE(leftModel()->path(), L("lk"));
        QTRY_COMPARE(rightModel()->path(), R());
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "target.txt");
        answerNextDialog([](QWidget* w) {
            for (auto* b : w->findChildren<QToolButton*>())
                if (b->text() == QObject::tr("Relative"))
                    b->click();
            acceptDialog(w);
        });
        QTest::keyClick(m_left->view(), Qt::Key_F5, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(QFileInfo(R("target.txt")).isSymLink());
        QCOMPARE(readFile(R("target.txt")), QByteArray("t"));
        QVERIFY(!QFileInfo(R("target.txt")).symLinkTarget().isEmpty());
        QTRY_VERIFY(rightModel()->rowOf("target.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!QFileInfo(R("target.txt")).exists() && !QFileInfo(R("target.txt")).isSymLink());
        QCOMPARE(readFile(L("lk/target.txt")), QByteArray("t"));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // On a server the link is made by a worker, never the UI thread.
    void createLinkOnServer()
    {
        QTemporaryDir serverDir;
        QVERIFY(QDir().mkpath(serverDir.filePath("src")));
        QVERIFY(QDir().mkpath(serverDir.filePath("dst")));
        writeFile(serverDir.filePath("src/target.txt"), "t");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        auto unregister = qScopeGuard([] { registerBackend("test", nullptr); });
        m_left->navigate("test://srv/src");
        m_right->navigate("test://srv/dst");
        QTRY_COMPARE(leftModel()->path(), QString("test://srv/src"));
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/dst"));
        QTRY_VERIFY(leftModel()->rowOf("target.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "target.txt");
        backend->uiThreadCalls = 0;
        answerNextDialog([](QWidget* w) { acceptDialog(w); });
        QTest::keyClick(m_left->view(), Qt::Key_F5, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(QFileInfo(serverDir.filePath("dst/target.txt")).isSymLink());
        QCOMPARE(backend->uiThreadCalls.load(), 0);
        m_left->navigate(L());
        m_right->navigate(R());
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_COMPARE(rightModel()->path(), R());
        QVERIFY(ioPool()->waitForDone(5000));
    }

    // Files on a server drag like any others: within one server a drop moves
    // (when drops move), and the server's paths reach the job.
    void dragOnServer()
    {
        QTemporaryDir serverDir;
        QVERIFY(QDir().mkpath(serverDir.filePath("src")));
        QVERIFY(QDir().mkpath(serverDir.filePath("dst")));
        writeFile(serverDir.filePath("src/one.txt"), "1");
        writeFile(serverDir.filePath("src/two.txt"), "2");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        auto restore = qScopeGuard([&] {
            FileView::setDropMoves(false, true);
            m_left->navigate(L());
            m_right->navigate(R());
            registerBackend("test", nullptr);
        });
        FileView::setDropMoves(true, true);
        m_left->navigate("test://srv/src");
        m_right->navigate("test://srv/dst");
        QTRY_COMPARE(leftModel()->path(), QString("test://srv/src"));
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/dst"));
        QTRY_VERIFY(leftModel()->rowOf("one.txt") >= 0);

        auto dragOf = [&](const QString& name) {
            moveCursorTo(m_left, name);
            QStringList paths;
            emit m_left->view()->dragPathsRequested(paths);
            return paths;
        };
        FileView* v = m_right->view();
        const QPoint below(10, v->viewport()->height() - 5);
        auto drop = [&](const QStringList& paths, Qt::KeyboardModifiers keys) {
            std::unique_ptr<QMimeData> data(locationsMimeData(paths));
            QDragEnterEvent enter(below, Qt::CopyAction | Qt::MoveAction, data.get(), Qt::LeftButton, keys);
            QApplication::sendEvent(v->viewport(), &enter);
            QDragMoveEvent move(below, Qt::CopyAction | Qt::MoveAction, data.get(), Qt::LeftButton, keys);
            QApplication::sendEvent(v->viewport(), &move);
            const QString said = v->dropText().section(' ', 0, 0);
            QDropEvent dropped(below, Qt::CopyAction | Qt::MoveAction, data.get(), Qt::LeftButton, keys);
            QApplication::sendEvent(v->viewport(), &dropped);
            return said;
        };

        const QStringList one = dragOf("one.txt");
        QCOMPARE(one, QStringList{"test://srv/src/one.txt"});
        QCOMPARE(drop(one, Qt::NoModifier), QString("Move"));
        QTRY_VERIFY(QFileInfo::exists(serverDir.filePath("dst/one.txt")));
        QTRY_VERIFY(!QFileInfo::exists(serverDir.filePath("src/one.txt")));

        QTRY_VERIFY(leftModel()->rowOf("two.txt") >= 0);
        QCOMPARE(drop(dragOf("two.txt"), Qt::ControlModifier), QString("Copy"));
        QTRY_VERIFY(QFileInfo::exists(serverDir.filePath("dst/two.txt")));
        QVERIFY(QFileInfo::exists(serverDir.filePath("src/two.txt")));
        QVERIFY(ioPool()->waitForDone(5000));
    }

    // Keys for a plugin's command aren't called wrong before the plugins are loaded.
    void pluginKeysAtStartup()
    {
        const QString dir = pluginsFolder() + "/marker";
        QVERIFY(QDir().mkpath(dir));
        Keymap& km = Keymap::instance();
        QFile f(km.path());
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray original = f.readAll();
        f.close();
        const auto titles = Keymap::actionTitle;  // a window sets it to its own
        Plugin marker;
        auto restore = qScopeGuard([&] {
            Keymap::actionTitle = titles;
            setPluginEnabled(marker, false);
            QDir(dir).removeRecursively();
            writeFile(km.path(), original);
            km.load();
        });
        writeFile(dir + "/plugin.json", "{\"name\": \"Marker\", \"actions\": [{\"title\": \"Mark\", \"run\": \"true\"}]}");
        for (const Plugin& p : discoverPlugins())
            if (p.id == "marker")
                marker = p;
        QCOMPARE(marker.id, QString("marker"));
        setPluginEnabled(marker, true);
        writeFile(km.path(), "[modal]\nplugin-marker-mark = \"z 1\"\nplugin-none-x = \"z 2\"\n");
        km.load();

        MainWindow window({L(), R()});
        QStringList shown;
        auto missing = [&] {
            for (auto* l : window.findChildren<QLabel*>())
                if (l->text().startsWith("keys.toml:") && !shown.contains(l->text()))
                    shown << l->text();
            return !shown.isEmpty();
        };
        QTRY_VERIFY(missing());
        QCOMPARE(shown.size(), 1);
        QVERIFY2(shown.first().contains("plugin-none-x"), qPrintable(shown.first()));
        QVERIFY2(!shown.first().contains("plugin-marker-mark"), qPrintable(shown.first()));
    }

    // A long message leaves the panel's width alone; the tooltip has all of it.
    void longMessageKeepsWidth()
    {
        const int width = m_left->minimumSizeHint().width();
        const QString text = QString("long & <b>message</b> ").repeated(100);
        m_left->showMessage(text, true);
        auto clear = qScopeGuard([&] { m_left->showMessage({}); });
        m_left->layout()->activate();
        QCOMPARE(m_left->minimumSizeHint().width(), width);
        QLabel* status = nullptr;
        for (auto* l : m_left->findChildren<QLabel*>())
            if (l->text() == text)
                status = l;
        QVERIFY(status);
        QVERIFY(status->toolTip().contains(text.toHtmlEscaped()));
    }

    // keys.toml: every command listed; saving it changes keys at once, modal ones too.
    void keysToml()
    {
        Keymap& km = Keymap::instance();
        const QString path = km.path();
        QString original;
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::ReadOnly));
            original = QString::fromUtf8(f.readAll());
        }
        QVERIFY2(original.contains("# copy = \"F5\"") && original.contains("# top = \"g g\""), qPrintable(original.left(400)));
        auto write = [&](const QString& text) {
            QSaveFile f(path);  // like an editor: a new file in its place
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text.toUtf8());
            QVERIFY(f.commit());
        };
        auto restore = qScopeGuard([&] {
            write(original);
            QTRY_VERIFY(km.modalBindings().size() == Keymap::modalDefaults().size());
            QSettings().setValue("input/vimKeys", false);
            m_left->setVimKeys(false);
        });
        QAction* copy = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "copy")
                copy = a;
        QVERIFY(copy);
        QString text = original;
        text.replace("# copy = \"F5\"", "copy = [\"F2\", \"Ctrl+F5\"]");
        text.replace("# down = \"j\"", "down = \"n\"");  // n was find-next
        write(text);
        QTRY_COMPARE(copy->shortcuts(), QList<QKeySequence>({QKeySequence(Qt::Key_F2), QKeySequence(Qt::CTRL | Qt::Key_F5)}));

        // Hints name the keys as they are now, also outside the menus.
        const auto locationsTip = [&] {
            for (auto* b : m_left->findChildren<QToolButton*>())
                if (b->toolTip().startsWith("Locations"))
                    return b->toolTip();
            return QString();
        };
        QCOMPARE(locationsTip(), QString("Locations (Alt+F1 / Alt+F2)"));
        QCOMPARE(km.keyText("preview"), QString("Ctrl+Q"));
        write(QString(text).replace("# locations-left = \"Alt+F1\"", "locations-left = \"Alt+L\"")
                  .replace("# preview = \"Ctrl+Q\"", "preview = \"Ctrl+Alt+V\""));
        QTRY_COMPARE(locationsTip(), QString("Locations (Alt+L / Alt+F2)"));
        QCOMPARE(km.keyText("preview"), QString("Ctrl+Alt+V"));
        write(text);
        QTRY_COMPARE(km.keyText("preview"), QString("Ctrl+Q"));

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_VERIFY(!m_left->tab()->isLoading());
        m_left->setVimKeys(true);
        m_left->view()->setFocus();
        moveCursorTo(m_left, "sub");
        const int row = m_left->view()->currentRow();
        QTest::keyClick(m_left->view(), Qt::Key_N);
        QCOMPARE(m_left->view()->currentRow(), row + 1);
        QTest::keyClick(m_left->view(), Qt::Key_J);  // no longer bound: nothing
        QCOMPARE(m_left->view()->currentRow(), row + 1);
        QTest::keyClicks(m_left->view(), "gg");  // sequences still work
        QCOMPARE(m_left->view()->currentRow(), 0);

        // A typo: the keys from before stay, and the message says where.
        write(text + "\nbroken = \n");
        QTRY_VERIFY(!km.error().isEmpty());
        QVERIFY2(km.error().contains("line"), qPrintable(km.error()));
        QCOMPARE(copy->shortcut(), QKeySequence(Qt::Key_F2));
    }

    // Open with: a list of apps (o in modal mode, Shift+Enter otherwise); what
    // was typed can run as a command, after the apps that match.
    void openWithPicker()
    {
        DesktopApps::instance().loadAsync();
        QTRY_VERIFY(DesktopApps::instance().isLoaded());
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QTRY_VERIFY(!m_left->tab()->isLoading());
        m_left->view()->setFocus();
        moveCursorTo(m_left, "file1.txt");
        auto visiblePopup = [&]() -> FuzzyPopup* {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    return p;
            return nullptr;
        };
        QTest::keyClick(m_left->view(), Qt::Key_Return, Qt::ShiftModifier);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY((popup = visiblePopup()));
        auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(edit && edit->placeholderText().contains("file1.txt"));
        QTest::keyClicks(edit, "zzqx-no-such-app");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->title.startsWith("Run"));
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(!visiblePopup());

        m_left->setVimKeys(true);
        auto off = qScopeGuard([this] { m_left->setVimKeys(false); });
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_O);
        QTRY_VERIFY((popup = visiblePopup()));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!visiblePopup());
    }

    // Ctrl+,: settings; keys can be changed, conflicts resolved, defaults restored.
    void settingsAndKeys()
    {
        SettingsDialog dlg(m_window.get());
        dlg.show();
        dlg.showPage(4);
        // The page names the file the keys are saved in.
        auto* file = dlg.findChild<QLabel*>("keysFile");
        QVERIFY(file);
        QVERIFY(file->text().contains(QFileInfo(keysFilePath()).fileName()));
        auto find = [&](const QString& text) -> QTreeWidgetItem* {
            for (int i = 0; i < dlg.keyList()->topLevelItemCount(); ++i)
                if (dlg.keyList()->topLevelItem(i)->text(0).endsWith(text))
                    return dlg.keyList()->topLevelItem(i);
            return nullptr;
        };
        QAction* copy = nullptr;
        QAction* move = nullptr;
        for (QAction* a : m_window->actions()) {
            if (a->property("commandId").toString() == "copy")
                copy = a;
            if (a->property("commandId").toString() == "move")
                move = a;
        }
        QVERIFY(copy && move);
        QCOMPARE(move->shortcut(), QKeySequence(Qt::Key_F6));
        // Theme dropdown items carry colour swatches, and segments mark outer edges.
        auto* themeBox = dlg.findChild<QComboBox*>("theme");
        QVERIFY(themeBox && themeBox->count() > 1 && !themeBox->itemIcon(1).isNull());
        QToolButton* copies = nullptr;
        QToolButton* moves = nullptr;
        for (auto* b : dlg.findChildren<QToolButton*>()) {
            if (b->text() == QObject::tr("Copies"))
                copies = b;
            else if (b->text() == QObject::tr("Moves"))
                moves = b;
        }
        QVERIFY(copies && moves);
        QCOMPARE(copies->property("edge").toString(), QString("first"));
        QCOMPARE(moves->property("edge").toString(), QString("last"));

        QPushButton* resetOne = nullptr;
        for (auto* b : dlg.findChildren<QPushButton*>())
            if (b->text() == QObject::tr("Default"))
                resetOne = b;
        QVERIFY(resetOne);

        dlg.keyList()->setCurrentItem(find("Copy…"));
        QVERIFY(!resetOne->isEnabled());  // at default
        dlg.keyEdit()->setKeySequence(QKeySequence(Qt::Key_F6));  // Move's key, added to F5
        QVERIFY(resetOne->isEnabled());   // modified
        QCOMPARE(copy->shortcuts(), QList<QKeySequence>({QKeySequence(Qt::Key_F5), QKeySequence(Qt::Key_F6)}));
        QVERIFY(move->shortcuts().isEmpty());  // gave it up
        QVERIFY(dlg.keyNote()->text().contains("Move"));
        QCOMPARE(Keymap::instance().commandKeys("copy"), std::optional<QStringList>(QStringList({"F5", "F6"})));
        QCOMPARE(Keymap::instance().commandKeys("move"), std::optional<QStringList>(QStringList()));
        // Each key has its own remove button.
        QToolButton* removeF5 = nullptr;
        for (auto* b : dlg.findChildren<QToolButton*>())
            if (b->isVisible() && b->text().startsWith(QKeySequence(Qt::Key_F5).toString(QKeySequence::NativeText) + " "))
                removeF5 = b;
        QVERIFY(removeF5);
        removeF5->click();
        QCOMPARE(copy->shortcuts(), QList<QKeySequence>({QKeySequence(Qt::Key_F6)}));
        // A restart applies them: simulate with the saved values.
        copy->setShortcut(QKeySequence(Qt::Key_F5));
        applyKeyBindings(m_window->actions());
        QCOMPARE(copy->shortcut(), QKeySequence(Qt::Key_F6));
        for (auto* b : dlg.findChildren<QPushButton*>())
            if (b->text() == QObject::tr("Reset all keys"))
                b->click();
        QCOMPARE(copy->shortcut(), QKeySequence(Qt::Key_F5));
        QCOMPARE(move->shortcut(), QKeySequence(Qt::Key_F6));
        QVERIFY(!Keymap::instance().commandKeys("copy") && !Keymap::instance().commandKeys("move"));

        // With modal keys on, chains are typed; one taken from a default moves over.
        QAction* vim = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "modal-keys-vim-yazi")
                vim = a;
        QVERIFY(vim);
        auto vimOff = qScopeGuard([&] { if (vim->isChecked()) vim->trigger(); });
        if (!vim->isChecked())
            vim->trigger();
        QVERIFY(dlg.modalKeyEdit()->isVisibleTo(&dlg));
        auto chainsOf = [](const QString& id) {
            QStringList out;
            for (const auto& b : Keymap::instance().modalBindings())
                if (b.action == id)
                    out << b.sequence.join(' ');
            return out;
        };
        QCOMPARE(chainsOf("copy-to-clipboard"), QStringList({"y"}));
        dlg.keyList()->setCurrentItem(find("Copy…"));
        dlg.modalKeyEdit()->setText("y, c  c");
        QTest::keyClick(dlg.modalKeyEdit(), Qt::Key_Return);
        QVERIFY(dlg.isVisible());  // Enter saves modal keys without dismissing Settings
        QCOMPARE(Keymap::instance().modalKeys("copy"), std::optional<QStringList>(QStringList({"y", "c c"})));
        QVERIFY(chainsOf("copy-to-clipboard").isEmpty());
        QVERIFY(dlg.keyNote()->text().contains("y"));
        QVERIFY(find("To the top"));  // built-in modal actions are listed too
        for (auto* b : dlg.findChildren<QPushButton*>())
            if (b->text() == QObject::tr("Reset all keys"))
                b->click();
        QVERIFY(!Keymap::instance().modalKeys("copy"));
        QCOMPARE(chainsOf("copy-to-clipboard"), QStringList({"y"}));
    }

    // F1: grouped shortcuts in columns, with a filter.
    void shortcutsDialog()
    {
        ShortcutsDialog dlg(m_window.get());
        dlg.show();
        const int all = dlg.visibleEntries();
        QVERIFY(all > 40);
        dlg.filterEdit()->setText("rename");
        QVERIFY(dlg.visibleEntries() >= 2 && dlg.visibleEntries() < all);
        dlg.filterEdit()->setText("F5");
        QVERIFY(dlg.visibleEntries() >= 1);
        // Keys that were missing: workspaces, Copy to, the viewer's own.
        for (const char* key : {"Alt+W", "Alt+Shift+F5", "Ctrl+Shift+C", "Alt+="}) {
            dlg.filterEdit()->setText(key);
            QVERIFY2(dlg.visibleEntries() >= 1, key);
        }
        dlg.filterEdit()->setText(QCoreApplication::translate("Shortcuts", "Viewer (F3)"));
        QVERIFY(dlg.visibleEntries() >= 8);
        dlg.filterEdit()->setText("zzzz");
        QCOMPARE(dlg.visibleEntries(), 0);
    }

    // Dialogs share their margins.
    void dialogsShareMargins()
    {
        ShortcutsDialog shortcuts(m_window.get());
        SettingsDialog settings(m_window.get());
        const QMargins m = shortcuts.layout()->contentsMargins();
        QCOMPARE(settings.layout()->contentsMargins(), m);
        QVERIFY(m.left() > 0);
    }

    // A few text sizes, in order, for everything smaller or bigger than normal.
    void textSizes()
    {
        QFont f;
        f.setPointSizeF(10);
        double last = 0;
        for (TextSize size : {TextSize::Badge, TextSize::Small}) {
            const double pt = sized(f, size).pointSizeF();
            QVERIFY(pt > last && pt < 10);
            last = pt;
        }
        QVERIFY(sized(f, TextSize::Larger).pointSizeF() > 10);
        QVERIFY(sized(f, TextSize::Heading).pointSizeF() > sized(f, TextSize::Larger).pointSizeF());
        // Pixel-sized fonts scale by pixelSize instead of corrupting pointSizeF.
        QFont px;
        px.setPixelSize(16);
        QCOMPARE(sized(px, TextSize::Heading).pixelSize(), qRound(16 * 1.3));
        QCOMPARE(sized(px, TextSize::Small).pixelSize(), qRound(16 * 0.88));
    }

    // Key caps look the same wherever they are: one painter draws them all.
    void keyCaps()
    {
        QImage img(40, 20, QImage::Format_ARGB32);
        img.fill(Qt::transparent);
        QPainter p(&img);
        paintKeyCap(&p, QRectF(0, 0, 40, 20), QString());
        p.end();
        QCOMPARE(img.pixelColor(20, 10).rgb(), theme().header.rgb());  // filled
        QCOMPARE(img.pixelColor(20, 0).rgb(), theme().control.rgb());  // edged
    }

    // What floats over the window shares a frame and a shadow.
    void floatingPanelsLookAlike()
    {
        auto* popup = m_window->findChild<FuzzyPopup*>();
        auto* chords = m_window->findChild<KeyChordPopup*>();
        QVERIFY(popup && chords);
        QVERIFY(qobject_cast<QGraphicsDropShadowEffect*>(popup->graphicsEffect()));
        QVERIFY(qobject_cast<QGraphicsDropShadowEffect*>(chords->graphicsEffect()));
        QVERIFY(popup->styleSheet().contains("border-radius: 0"));
        QVERIFY(chords->styleSheet().contains("border-radius: 0"));
    }

    // Every dialog's buttons: Close (or Cancel) first, then what it does.
    void closeComesFirst()
    {
        QVERIFY(QDir().mkpath(L("order")));
        writeFile(L("order/a.txt"), "a");
        auto closeIsLeftmost = [](QDialog& dlg) {
            dlg.show();
            dlg.layout()->activate();
            QPushButton* close = nullptr;
            for (auto* b : dlg.findChildren<QPushButton*>())
                if (b->text() == QObject::tr("Close"))
                    close = b;
            if (!close)
                return false;
            for (auto* b : dlg.findChildren<QPushButton*>())
                if (b != close && b->isVisible() && b->y() == close->y() && b->x() < close->x())
                    return false;
            return true;
        };
        ChecksumDialog sums({L("order/a.txt")}, m_window.get());
        QVERIFY(closeIsLeftmost(sums));
        DiskUsageDialog usage(L("order"), false, m_window.get());
        QVERIFY(closeIsLeftmost(usage));
        QTRY_VERIFY(!sums.isBusy() && !usage.isCounting());
    }

    // Dialogs open at the size they had when last closed.
    void dialogRemembersSize()
    {
        QSettings().remove(QStringLiteral("dialogs/shortcuts"));
        const QSize chosen(520, 410);
        {
            ShortcutsDialog dlg(m_window.get());
            dlg.show();
            QVERIFY(dlg.size() != chosen);
            dlg.resize(chosen);
            dlg.close();
        }
        QVERIFY(isStateKey(QStringLiteral("dialogs/shortcuts")));
        ShortcutsDialog again(m_window.get());
        QCOMPARE(again.size(), chosen);
        QSettings().remove(QStringLiteral("dialogs/shortcuts"));
    }

    // Help > About Tandem: the mascot, the version, the project's page.
    void aboutDialog()
    {
        bool listed = false;
        for (auto* a : m_window->findChildren<QAction*>())
            listed = listed || a->text() == QStringLiteral("About Tandem");
        QVERIFY(listed);
        const QString oldVersion = QApplication::applicationVersion();
        QApplication::setApplicationVersion(QStringLiteral("9.8.7"));
        AboutDialog dlg(m_window.get());
        QApplication::setApplicationVersion(oldVersion);
        dlg.show();
        auto* mascot = dlg.findChild<QLabel*>(QStringLiteral("mascot"));
        QVERIFY(mascot);
        QVERIFY(!mascot->pixmap().isNull());
        QVERIFY(mascot->pixmap().width() > 100);
        bool version = false, link = false;
        for (auto* l : dlg.findChildren<QLabel*>()) {
            version = version || l->text().contains(QStringLiteral("9.8.7"));
            link = link || l->text().contains(QStringLiteral("github.com/carnager/tandem-fm"));
        }
        QVERIFY(version);
        QVERIFY(link);
    }

    // The keyboard always ends up back in a file list, and Esc closes things.
    void focusStaysWithTheLists()
    {
        QVERIFY(QDir().mkpath(L("fx")));
        for (const char* n : {"apple.txt", "banana.txt", "cherry.txt"})
            writeFile(L(QString("fx/") + n), n);
        m_left->navigate(L("fx"));
        QTRY_COMPARE(leftModel()->path(), L("fx"));
        m_right->navigate(R());
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "apple.txt");
        auto focused = [] { return QApplication::focusWidget(); };

        // A click into a preview gives the keys back to that panel's list.
        QSettings().setValue("view/previewPosition", "each");
        QTest::keyClick(m_left->view(), Qt::Key_Q, Qt::ControlModifier);
        ViewerWindow* left = nullptr;
        ViewerWindow* right = nullptr;
        QTRY_VERIFY((left = m_window->findChild<ViewerWindow*>("quickView")) != nullptr);
        QTRY_VERIFY((right = m_window->findChild<ViewerWindow*>("quickViewRight")) != nullptr);
        QTRY_COMPARE(left->textEdit()->toPlainText(), QString("apple.txt"));
        QTest::mouseClick(left->textEdit()->viewport(), Qt::LeftButton, {}, QPoint(20, 10));
        QTRY_COMPARE(focused(), static_cast<QWidget*>(m_left->view()));
        QTest::keyClick(focused(), Qt::Key_Down);
        QCOMPARE(m_left->currentName(), QString("banana.txt"));
        QTest::mouseClick(right, Qt::LeftButton, {}, QPoint(30, 30));  // the other panel's preview
        QTRY_COMPARE(focused(), static_cast<QWidget*>(m_right->view()));
        QTRY_VERIFY(m_right->isActive());
        QTest::keyClick(m_left->view(), Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>("quickView") == nullptr);
        QSettings().setValue("view/preview", false);
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());

        // Search bar: ↓ goes to the results, Esc there closes the bar.
        m_left->startSearchBar();
        auto* searchEdit = qobject_cast<QLineEdit*>(focused());
        QVERIFY(searchEdit && searchEdit->isVisible());
        QTest::keyClick(searchEdit, Qt::Key_Down);
        QCOMPARE(focused(), static_cast<QWidget*>(m_left->view()));
        QTest::keyClick(m_left->view(), Qt::Key_Escape);
        QVERIFY(!searchEdit->isVisible());
        QCOMPARE(focused(), static_cast<QWidget*>(m_left->view()));

        // Filter: Enter back to the list, Esc there clears it.
        m_left->startFilter();
        QTest::keyClicks(focused(), "an");
        QTRY_VERIFY(leftModel()->rowOf("apple.txt") < 0);
        QTest::keyClick(focused(), Qt::Key_Return);
        QCOMPARE(focused(), static_cast<QWidget*>(m_left->view()));
        QTest::keyClick(m_left->view(), Qt::Key_Escape);
        QTRY_VERIFY(leftModel()->rowOf("apple.txt") >= 0);
        QCOMPARE(focused(), static_cast<QWidget*>(m_left->view()));

        // Path bar and quick search: Esc returns to the list.
        m_left->focusPathEdit();
        QVERIFY(focused() != m_left->view());
        QTest::keyClick(focused(), Qt::Key_Escape);
        QTRY_COMPARE(focused(), static_cast<QWidget*>(m_left->view()));
        QTest::keyClicks(m_left->view(), "ch");
        QTRY_COMPARE(m_left->currentName(), QString("cherry.txt"));
        QTest::keyClick(focused(), Qt::Key_Escape);
        QTRY_COMPARE(focused(), static_cast<QWidget*>(m_left->view()));
        QTest::keyClick(focused(), Qt::Key_Up);
        QCOMPARE(m_left->currentName(), QString("banana.txt"));

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // A place typed in the path bar or Locations goes through one door.
    void goToTyped()
    {
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->goTo("sub/deep");  // relative to the folder shown
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        m_left->goTo(" " + L() + " ");
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Alt+F1: places, drives, servers in a drop-down that also takes a typed path.
    void locations()
    {
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        m_left->showLocations();
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY([&] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    popup = p;
            return popup != nullptr;
        }());
        QCOMPARE(popup->currentItem()->title, QString("Home"));
        // The footer names the keys beyond Enter.
        const QStringList footers = [&] {
            QStringList out;
            for (QLabel* l : popup->findChildren<QLabel*>())
                out << l->text();
            return out;
        }();
        QVERIFY(footers.join('|').contains("Ctrl+E"));
        auto* edit = popup->findChild<QLineEdit*>();
        QTest::keyClicks(edit, R());
        QTRY_COMPARE(popup->currentItem()->title, QString("Go to %1").arg(R()));
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), R());
        QVERIFY(!popup->isVisible());
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // F3 as a quick view: follows the panel (keys and clicks), N / P move the
    // panel's cursor, "same type only" keeps to pictures.
    void viewerFollowsPanel()
    {
        QVERIFY(QDir().mkpath(L("follow/sub")));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(L("follow/a.jpg"), "JPG"));
        writeFile(L("follow/b.txt"), "bee");
        QVERIFY(img.save(L("follow/c.png"), "PNG"));
        writeFile(L("follow/d.txt"), "dee");
        m_left->navigate(L("follow"));
        QTRY_COMPARE(leftModel()->path(), L("follow"));
        QTRY_VERIFY(!m_left->tab()->isLoading());
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "a.jpg");
        QTest::keyClick(m_left->view(), Qt::Key_F3);
        auto viewers = [&] {
            QList<ViewerWindow*> out;
            for (ViewerWindow* w : m_window->findChildren<ViewerWindow*>())
                if (w->isWindow())
                    out.append(w);
            return out;
        };
        QTRY_COMPARE(viewers().size(), 1);
        ViewerWindow* v = viewers().first();
        v->setSameKindOnly(false);
        QTRY_COMPARE(v->currentPath(), L("follow/a.jpg"));

        // The cursor moves in Tandem: the viewer shows that file.
        moveCursorTo(m_left, "b.txt");
        QTRY_COMPARE(v->currentPath(), L("follow/b.txt"));
        QTRY_COMPARE(v->textEdit()->toPlainText(), QString("bee"));
        // A click on a file, too; a folder keeps the last file.
        FileView* view = m_left->view();
        const QRect rect = view->visualRect(leftModel()->index(leftModel()->rowOf("c.png"), 0));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, rect.center());
        QTRY_COMPARE(v->currentPath(), L("follow/c.png"));
        moveCursorTo(m_left, "sub");
        QTest::qWait(300);
        QCOMPARE(v->currentPath(), L("follow/c.png"));

        // N / P step from the panel's cursor and move it.
        moveCursorTo(m_left, "c.png");
        v->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(v));
        QTest::keyClick(v, Qt::Key_N);
        QTRY_COMPARE(v->currentPath(), L("follow/d.txt"));
        QCOMPARE(m_left->currentPath(), L("follow/d.txt"));
        QTest::keyClick(v, Qt::Key_P);
        QTRY_COMPARE(v->currentPath(), L("follow/c.png"));
        QCOMPARE(m_left->currentPath(), L("follow/c.png"));

        // The panel's keys work in the viewer: ↓ / ↑ (also with a text file
        // focused), and j / k with modal keys.
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
        QTRY_COMPARE(v->currentPath(), L("follow/d.txt"));
        QTRY_COMPARE(v->textEdit()->toPlainText(), QString("dee"));
        QVERIFY(v->isAncestorOf(QApplication::focusWidget()));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
        QTRY_COMPARE(m_left->currentPath(), L("follow/c.png"));
        QTRY_COMPARE(v->currentPath(), L("follow/c.png"));
        m_left->view()->setVimKeys(true);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_J);
        QTRY_COMPARE(v->currentPath(), L("follow/d.txt"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_K);
        QTRY_COMPARE(v->currentPath(), L("follow/c.png"));
        m_left->view()->setVimKeys(false);

        // Same type only: from c.png back to a.jpg, past b.txt; nothing after c.png.
        QTest::keyClick(v, Qt::Key_T);
        QVERIFY(v->sameKindOnly());
        QTest::keyClick(v, Qt::Key_P);
        QTRY_COMPARE(v->currentPath(), L("follow/a.jpg"));
        QCOMPARE(m_left->currentPath(), L("follow/a.jpg"));
        QTest::keyClick(v, Qt::Key_N);
        QTRY_COMPARE(v->currentPath(), L("follow/c.png"));
        QTest::keyClick(v, Qt::Key_N);
        QTest::qWait(200);
        QCOMPARE(v->currentPath(), L("follow/c.png"));
        // ↑ / ↓ the same way, from the viewer; in the panel, files of
        // another type leave the picture as it is.
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
        QTRY_COMPARE(v->currentPath(), L("follow/a.jpg"));
        QCOMPARE(m_left->currentPath(), L("follow/a.jpg"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
        QTRY_COMPARE(m_left->currentPath(), L("follow/c.png"));
        QTRY_COMPARE(v->currentPath(), L("follow/c.png"));
        moveCursorTo(m_left, "d.txt");
        QTest::qWait(300);
        QCOMPARE(v->currentPath(), L("follow/c.png"));
        QCOMPARE(ViewerWindow::kindOf("x.webp"), QString("image"));
        QCOMPARE(ViewerWindow::kindOf("x.pdf"), QString("application/pdf"));

        // Typing in the find bar is typing, not stepping.
        v->setSameKindOnly(false);
        moveCursorTo(m_left, "b.txt");
        QTRY_COMPARE(v->currentPath(), L("follow/b.txt"));
        QTest::keyClick(v, Qt::Key_F7);
        QLineEdit* find = v->findChild<QLineEdit*>();
        QTRY_VERIFY(find && find->hasFocus());
        QTest::keyClicks(find, "a b");
        QTest::keyClick(find, Qt::Key_Backspace);
        QCOMPARE(find->text(), QString("a "));
        QCOMPARE(v->currentPath(), L("follow/b.txt"));
        v->setSameKindOnly(false);

        // F3 again reuses the window.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "d.txt");
        QTest::keyClick(m_left->view(), Qt::Key_F3);
        QTRY_COMPARE(v->currentPath(), L("follow/d.txt"));
        QCOMPARE(viewers().size(), 1);
        v->close();
        QTRY_COMPARE(viewers().size(), 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
    }

    void quickView()
    {
        QVERIFY(QDir().mkpath(L("qv")));
        writeFile(L("qv/a.txt"), "first file");
        writeFile(L("qv/b.txt"), "second file");
        m_left->navigate(L("qv"));
        QTRY_COMPARE(leftModel()->path(), L("qv"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "a.txt");
        // Settings live in ~/.qttest in test mode and survive runs: be explicit.
        QSettings().setValue("view/previewPosition", "each");

        QTest::keyClick(m_left->view(), Qt::Key_Q, Qt::ControlModifier);
        ViewerWindow* qv = nullptr;
        QTRY_VERIFY((qv = m_window->findChild<ViewerWindow*>("quickView")) != nullptr);
        QVERIFY(m_right->isVisible());  // the copy/move target stays
        // Default: one preview below each panel, in that panel's column.
        ViewerWindow* qv2 = m_window->findChild<ViewerWindow*>("quickViewRight");
        QVERIFY(qv2);
        QVERIFY(qv->parentWidget() == m_left->parentWidget());
        QVERIFY(qv2->parentWidget() == m_right->parentWidget());
        QVERIFY(qv->mapTo(m_window.get(), QPoint()).y() > m_left->mapTo(m_window.get(), QPoint()).y());
        QTRY_COMPARE(qv->textEdit()->toPlainText(), QString("first file"));
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(m_left->view()));  // focus stays

        QTest::keyClick(m_left->view(), Qt::Key_Down);
        QTRY_COMPARE(qv->currentPath(), L("qv/b.txt"));
        QTRY_COMPARE(qv->textEdit()->toPlainText(), QString("second file"));
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(m_left->view()));

        // The right preview shows the right panel's cursor; the left one stays.
        m_right->navigate(L("qv"));
        QTRY_COMPARE(rightModel()->path(), L("qv"));
        moveCursorTo(m_right, "a.txt");
        QTRY_COMPARE(qv2->currentPath(), L("qv/a.txt"));
        QCOMPARE(qv->currentPath(), L("qv/b.txt"));
        m_right->navigate(R());

        // One shared preview below both: follows the active panel.
        m_window->setPreviewPosition("bottom");
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>("quickViewRight") == nullptr);
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>("quickView") != nullptr);
        auto* shared = m_window->findChild<ViewerWindow*>("quickView");
        QCOMPARE(qobject_cast<QSplitter*>(shared->parentWidget())->orientation(), Qt::Vertical);
        QVERIFY(shared->parentWidget() != m_left->parentWidget());

        // On the right: a third column.
        m_window->setPreviewPosition("right");
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>("quickView") &&
                    qobject_cast<QSplitter*>(m_window->findChild<ViewerWindow*>("quickView")->parentWidget())
                            ->orientation() == Qt::Horizontal);
        QSettings().setValue("view/previewPosition", "each");

        // Photos with nearly the same names: each shows its own picture.
        QVERIFY(QDir().mkpath(L("pics")));
        const QList<QColor> colors = {Qt::red, Qt::green, Qt::blue, Qt::yellow, Qt::magenta};
        for (int i = 0; i < colors.size(); ++i) {
            QImage img(64, 48, QImage::Format_RGB32);
            img.fill(colors[i]);
            QVERIFY(img.save(L(QString("pics/IMG_2024_000%1.jpg").arg(i)), "JPG"));
        }
        m_left->navigate(L("pics"));
        QTRY_COMPARE(leftModel()->path(), L("pics"));
        qv = m_window->findChild<ViewerWindow*>("quickView");
        moveCursorTo(m_left, "IMG_2024_0000.jpg");
        auto shown = [&] {  // what is drawn, not just what was loaded
            QWidget* vp = qv->imageView()->viewport();
            const QImage im = vp->grab().toImage();
            return im.isNull() ? QColor() : im.pixelColor(im.width() / 2, im.height() / 2);
        };
        auto near = [](QColor a, QColor b) {
            return a.isValid() && qAbs(a.red() - b.red()) < 40 && qAbs(a.green() - b.green()) < 40 && qAbs(a.blue() - b.blue()) < 40;
        };
        for (int i = 0; i < colors.size(); ++i) {
            QTRY_COMPARE(qv->currentPath(), L(QString("pics/IMG_2024_000%1.jpg").arg(i)));
            QTRY_VERIFY2(near(shown(), colors[i]), qPrintable(QString("file %1 shows %2").arg(i).arg(shown().name())));
            QTest::keyClick(m_left->view(), Qt::Key_Down);
        }
        QTest::keyClick(m_left->view(), Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>("quickView") == nullptr);
        QSettings().setValue("view/preview", false);

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Moving the cursor, or a small change in width where all still fits,
    // leaves the path bar alone: rebuilt crumbs flicker.
    void cursorKeepsPathBar()
    {
        QVERIFY(QDir().mkpath(L("steady/a")));
        writeFile(L("steady/b.txt"), "b");
        writeFile(L("steady/c.jpg"), "c");
        writeFile(L("steady/d.mkv"), "d");
        auto cleanup = qScopeGuard([this] { QDir(L("steady")).removeRecursively(); });
        m_left->navigate(L("steady"));
        QTRY_COMPARE(leftModel()->path(), L("steady"));
        auto* bar = m_left->findChild<PathBar*>();
        auto shows = [bar](const QString& path) {
            for (auto* b : bar->findChildren<QToolButton*>(QStringLiteral("crumb")))
                if (b->isVisible() && b->property("path").toString() == path)
                    return true;
            return false;
        };
        QTRY_VERIFY(shows(L("steady")));
        QList<QPointer<QToolButton>> crumbs;
        for (auto* b : bar->findChildren<QToolButton*>(QStringLiteral("crumb")))
            crumbs << b;
        const int width = bar->width();
        for (int row = 0; row < leftModel()->count(); ++row) {
            m_left->view()->setCurrentRow(row);
            QTest::qWait(20);
            QCOMPARE(bar->width(), width);
        }
        for (const auto& b : crumbs)
            QVERIFY(b);

        bar->resize(bar->width() - 12, bar->height());  // the preview column grew a little
        QTest::qWait(50);
        for (const auto& b : crumbs)
            QVERIFY(b);
    }

    // A platform theme (qt6ct) setting its font after start doesn't replace
    // the one Tandem chose: half the window would change size.
    void keepsInterfaceFont()
    {
        const QFont ours = QApplication::font();
        QFont other(QStringLiteral("Serif"));
        other.setPointSizeF(ours.pointSizeF() + 5);
        QApplication::setFont(other);
        QCOMPARE(QApplication::font(), ours);
    }

    // The root is a slash itself; no second one follows it.
    void pathRootSeparator()
    {
        PathBar bar;
        bar.resize(800, 30);
        bar.show();
        bar.setPath(QStringLiteral("/usr/share"));
        auto separators = [&bar] {
            int n = 0;
            for (auto* l : bar.findChildren<QLabel*>(QStringLiteral("crumbSep")))
                n += l->isVisible() ? 1 : 0;
            return n;
        };
        QTRY_COMPARE(bar.findChildren<QToolButton*>(QStringLiteral("crumb")).size(), 3);  // "/", usr, share
        QTRY_COMPARE(separators(), 1);  // "/ usr / share"
    }

    // Dragging over the path selects that part of it, from beside the segments
    // as well as from one of them. A plain click still selects everything.
    void pathSelectPart()
    {
        QVERIFY(QDir().mkpath(L("sub/deep")));
        m_left->navigate(L("sub/deep"));
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        auto back = qScopeGuard([this] {
            m_left->view()->setFocus();
            m_left->navigate(L());
            QTRY_COMPARE(leftModel()->path(), L());
        });
        auto* bar = m_left->findChild<PathBar*>();
        auto* edit = bar->findChild<QLineEdit*>();
        QWindow* w = m_window->windowHandle();
        auto crumb = [bar](const QString& path) -> QToolButton* {
            for (auto* b : bar->findChildren<QToolButton*>("crumb"))
                if (b->isVisible() && b->property("path").toString() == path)
                    return b;
            return nullptr;
        };
        auto drag = [&](QPoint from, QPoint to) {
            QTest::mousePress(w, Qt::LeftButton, {}, from);
            QTest::mouseMove(w, (from + to) / 2);
            QTest::mouseMove(w, to);
            QTest::mouseRelease(w, Qt::LeftButton, {}, to);
        };
        auto inBar = [&](int x) { return bar->mapTo(m_window.get(), QPoint(x, bar->height() / 2)); };
        // The left edge of a character in the text field.
        auto textX = [edit](int pos) {
            int x = 0;
            while (x < edit->width() && edit->cursorPositionAt(QPoint(x, edit->height() / 2)) < pos)
                ++x;
            return x;
        };
        const QString path = L("sub/deep");
        const int deep = int(path.size()) - 4;

        // From the empty space behind the path back to the start of "deep".
        QTRY_VERIFY(crumb(path));
        const int behind = bar->width() - 3;
        QTest::mouseClick(w, Qt::LeftButton, {}, inBar(behind));
        QVERIFY(bar->isEditing());
        QCOMPARE(edit->selectedText(), path);
        const int deepX = textX(deep);
        QTest::keyClick(edit, Qt::Key_Escape);
        m_left->view()->setFocus();
        QTRY_VERIFY(!bar->isEditing() && crumb(path));
        QTest::qWait(QApplication::doubleClickInterval() + 50);
        drag(inBar(behind), inBar(deepX));
        QVERIFY(bar->isEditing());
        QCOMPARE(edit->selectedText(), QString("deep"));
        QTest::keyClick(edit, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("deep"));
        m_left->view()->setFocus();
        QTRY_VERIFY(!bar->isEditing() && crumb(path));

        // From the start of the last segment to the end; that is no click on it.
        QSignalSpy clicked(bar, &PathBar::segmentClicked);
        QToolButton* last = crumb(path);
        const QPoint start = last->mapTo(m_window.get(), QPoint(2, last->height() / 2));
        drag(start, inBar(behind));
        QVERIFY(bar->isEditing());
        QCOMPARE(edit->selectedText(), QString("deep"));
        QCOMPARE(clicked.size(), 0);
        QCOMPARE(m_left->path(), path);
        m_left->view()->setFocus();
        QTRY_VERIFY(!bar->isEditing());

        // A path too long for the bar: the text shows its end.
        const QString far = L("sub/" + QString(60, 'm') + "/end of it");
        QVERIFY(QDir().mkpath(far));
        auto cleanup = qScopeGuard([this] { QDir(L("sub/" + QString(60, 'm'))).removeRecursively(); });
        m_left->navigate(far);
        QTRY_COMPARE(leftModel()->path(), far);
        QTRY_VERIFY(crumb(far));
        QTRY_VERIFY(!crumb(L("sub")));
        last = crumb(far);
        drag(last->mapTo(m_window.get(), QPoint(2, last->height() / 2)), inBar(behind));
        QCOMPARE(edit->selectedText(), QString("end of it"));
    }

    // On the active panel's accent bar the selected part must stand out too.
    void pathSelectionShows()
    {
        QVERIFY(FileView::highlightActiveHeader());
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        auto* bar = m_left->findChild<PathBar*>();
        bar->startEditing();
        auto* edit = bar->findChild<QLineEdit*>();
        QCOMPARE(edit->palette().color(QPalette::Highlight), theme().accentText);
        QCOMPARE(edit->palette().color(QPalette::HighlightedText), theme().accent);
        m_left->view()->setFocus();
        QTRY_VERIFY(!bar->isEditing());
    }

    void pathSegments()
    {
        m_left->navigate(L("sub/deep"));
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        auto* bar = m_left->findChild<PathBar*>();
        QVERIFY(bar);
        auto segment = [bar](const QString& path) -> QToolButton* {
            for (auto* b : bar->findChildren<QToolButton*>("crumb"))
                if (b->property("path").toString() == path)
                    return b;
            return nullptr;
        };
        QTRY_VERIFY(segment(L("sub")) != nullptr);
        QTRY_VERIFY(segment(L("sub"))->isVisible());
        segment(L("sub"))->click();
        QTRY_COMPARE(leftModel()->path(), L("sub"));
        QCOMPARE(m_left->currentName(), QString("deep"));  // lands where it came from

        // Middle click opens a tab in the background.
        QTRY_VERIFY(segment(L()) != nullptr);
        QTest::mouseClick(segment(L()), Qt::MiddleButton);
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L("sub"), L()}));
        QCOMPARE(m_left->path(), L("sub"));
        m_left->cycleTab(1);
        m_left->closeCurrentTab();

        // Ctrl+L still takes a typed path (relative to the current folder).
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QTest::keyClicks(QApplication::focusWidget(), "deep");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void vimKeys()
    {
        QVERIFY(QDir().mkpath(L("vim/inner")));
        for (const char* n : {"a1.txt", "b2.txt", "c3.txt", "d4.txt"})
            writeFile(L(QString("vim/") + n), n);
        m_left->navigate(L("vim"));
        QTRY_COMPARE(leftModel()->path(), L("vim"));
        QAction* vim = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "modal-keys-vim-yazi")
                vim = a;
        QVERIFY(vim);
        vim->trigger();
        QVERIFY(vim->isChecked());
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        FileView* v = m_left->view();
        v->setFocus();
        v->setCurrentRow(0);

        QTest::keyClicks(v, "jj");
        QCOMPARE(m_left->currentName(), QString("a1.txt"));  // .., inner, a1
        QTest::keyClicks(v, "k");
        QCOMPARE(m_left->currentName(), QString("inner"));
        QTest::keyClicks(v, "G");
        QCOMPARE(m_left->currentName(), QString("d4.txt"));
        QTest::keyClicks(v, "gg");
        QCOMPARE(m_left->currentName(), QString(".."));
        QTest::keyClicks(v, "u");  // letters don't start quick search in modal mode
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(v));

        // / search, Enter, then n jumps to the next match.
        QTest::keyClicks(v, "/");
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QTest::keyClicks(QApplication::focusWidget(), "txt");
        QTRY_COMPARE(m_left->currentName(), QString("a1.txt"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
        QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget*>(v));
        QTest::keyClicks(v, "n");
        QCOMPARE(m_left->currentName(), QString("b2.txt"));
        QTest::keyClicks(v, "N");
        QCOMPARE(m_left->currentName(), QString("a1.txt"));

        // v: visual mode marks what the cursor moves over; Esc ends it, the marks stay.
        QTest::keyClicks(v, "vjj");
        QCOMPARE(leftModel()->markedNames(), QStringList({"a1.txt", "b2.txt", "c3.txt"}));
        QCOMPARE(v->visualMode(), 1);
        QTest::keyClicks(v, "k");  // moving back takes marks back
        QCOMPARE(leftModel()->markedNames(), QStringList({"a1.txt", "b2.txt"}));
        m_left->refresh();  // a refresh of the folder keeps visual mode and its range
        QTRY_VERIFY(!m_left->tab()->isLoading());
        QCOMPARE(v->visualMode(), 1);
        QTest::keyClicks(v, "j");
        QCOMPARE(leftModel()->markedNames(), QStringList({"a1.txt", "b2.txt", "c3.txt"}));
        QTest::keyClicks(v, "k");
        QTest::keyClick(v, Qt::Key_Escape);
        QCOMPARE(v->visualMode(), 0);
        QCOMPARE(leftModel()->markedNames(), QStringList({"a1.txt", "b2.txt"}));
        QTest::keyClicks(v, "V");  // V unmarks, from the cursor on
        QCOMPARE(leftModel()->markedNames(), QStringList({"a1.txt"}));
        QTest::keyClick(v, Qt::Key_Escape);

        // y copies to the clipboard, p pastes it into the shown folder.
        moveCursorTo(m_left, "a1.txt");
        QTest::keyClicks(v, "y");
        leftModel()->markAll(false);
        moveCursorTo(m_left, "inner");
        QTest::keyClicks(v, "l");
        QTRY_COMPARE(leftModel()->path(), L("vim/inner"));
        QTest::keyClicks(v, "p");
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(L("vim/inner/a1.txt")), 5000);
        QTest::keyClicks(v, "h");
        QTRY_COMPARE(leftModel()->path(), L("vim"));

        // , then a key sorts; t and q open and close a tab.
        QTest::keyClicks(v, ",s");
        QCOMPARE(m_left->sortSpec().column, SortColumn::Size);
        QTest::keyClicks(v, ",n");
        QCOMPARE(m_left->sortSpec().column, SortColumn::Name);
        const int tabs = m_left->tabPaths().size();
        QTest::keyClicks(v, "t");
        QTRY_COMPARE(m_left->tabPaths().size(), tabs + 1);
        QTest::keyClicks(m_left->view(), "q");
        QTRY_COMPARE(m_left->tabPaths().size(), tabs);
        v = m_left->view();

        // l enters, h leaves.
        moveCursorTo(m_left, "inner");
        QTest::keyClicks(v, "l");
        QTRY_COMPARE(leftModel()->path(), L("vim/inner"));
        QTest::keyClicks(v, "h");
        QTRY_COMPARE(leftModel()->path(), L("vim"));

        vim->trigger();
        QVERIFY(!vim->isChecked());
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void gitBadges()
    {
        // This repository itself: the panel shows the branch and model statuses.
        const QString repo = QStringLiteral(TANDEM_SOURCE_DIR);
        if (!QFileInfo::exists(repo + "/.git") || QStandardPaths::findExecutable("git").isEmpty())
            QSKIP("no git checkout");
        m_right->navigate(repo);
        QTRY_COMPARE(rightModel()->path(), repo);
        QTRY_VERIFY(!m_right->tab()->gitBranch().isEmpty());
        QTRY_COMPARE(rightModel()->gitStatus("build"), '!');  // ignored by .gitignore
        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
    }

    // Ctrl+K: Locations, asking for a server; a bare name is a host (sftp).
    void connectToServerIsLocations()
    {
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_K, Qt::ControlModifier);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY([&] {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    popup = p;
            return popup != nullptr;
        }());
        auto* edit = popup->findChild<QLineEdit*>();
        QVERIFY(edit->placeholderText().startsWith(QObject::tr("Server:").chopped(1)));
        QTest::keyClicks(edit, "zzhost");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->title == QObject::tr("Connect to %1").arg("sftp://zzhost"));
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
        // Opened for anything, a name only filters.
        m_left->showLocations();
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(edit, "zzhost");
        QVERIFY(!popup->currentItem());
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
    }

    // Ctrl+D is the one list of bookmarks: Ctrl+E changes a key, Del removes
    // one. Locations has a row that opens it.
    void bookmarkList()
    {
        FolderHistory& h = FolderHistory::instance();
        QTRY_VERIFY(h.isLoaded());
        h.setBookmark(L("sub"), "lb");
        auto cleanup = qScopeGuard([&] { h.setPinned(L("sub"), false); });
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        auto visiblePopup = [&]() -> FuzzyPopup* {
            for (auto* p : m_window->findChildren<FuzzyPopup*>())
                if (p->isVisible())
                    return p;
            return nullptr;
        };
        // Locations: one row for them all, none for each.
        m_left->showLocations();
        FuzzyPopup* locations = visiblePopup();
        QVERIFY(locations);
        QTest::keyClicks(locations->findChild<QLineEdit*>(), QObject::tr("Bookmarks…").chopped(1));
        QTRY_VERIFY(locations->currentItem() && locations->currentItem()->title == QObject::tr("Bookmarks…"));
        QTest::keyClick(locations->findChild<QLineEdit*>(), Qt::Key_Return);
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY((popup = visiblePopup()) && popup != locations);
        auto* edit = popup->findChild<QLineEdit*>();
        QCOMPARE(edit->placeholderText(), QObject::tr("Type a bookmark's key"));
        QTest::keyClick(edit, Qt::Key_Tab);  // search by name
        QTest::keyClicks(edit, "sub");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == L("sub"));
        QCOMPARE(popup->currentItem()->hint, QString("lb"));
        QTest::keyClick(edit, Qt::Key_E, Qt::ControlModifier);
        auto* chords = m_window->findChild<KeyChordPopup*>();
        QTRY_VERIFY(chords->isVisible());
        QTest::keyClick(chords, Qt::Key_Backspace);
        QTest::keyClicks(chords, "c");
        QTest::keyClick(chords, Qt::Key_Return);
        QCOMPARE(h.pathForKey("lc"), L("sub"));
        QTRY_VERIFY(!chords->isVisible());

        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClick(edit, Qt::Key_Tab);
        QTest::keyClicks(edit, baseName(L()) + " sub");  // a part of the path finds it too
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == L("sub"));
        QTest::keyClick(edit, Qt::Key_Delete);
        QVERIFY(!h.isPinned(L("sub")));
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
    }

    // Dragging files out: on macOS Finder can't see Option, so drags copy
    // unless Shift was held as they started; elsewhere all actions are offered.
    void dragActionsOffered()
    {
        const Qt::DropActions all = Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;
#ifdef Q_OS_MACOS
        QCOMPARE(FileView::dragActions(Qt::NoModifier), Qt::CopyAction | Qt::LinkAction);
        QCOMPARE(FileView::dragActions(Qt::AltModifier), Qt::CopyAction | Qt::LinkAction);
        QCOMPARE(FileView::dragActions(Qt::ShiftModifier), all);
        FileView::setDropMoves(true, true);  // then Finder decides too
        QCOMPARE(FileView::dragActions(Qt::NoModifier), all);
        FileView::setDropMoves(false, true);
#else
        QCOMPARE(FileView::dragActions(Qt::NoModifier), all);
        QCOMPARE(FileView::dragActions(Qt::ShiftModifier), all);
#endif
    }

    // Dropping without Shift or Ctrl: copies unless set to move; then maybe
    // only on one drive, never into archives or to or from servers.

    // The Locations button's icon is drawn in the theme's text colour, so
    // it shows whether the icon theme is made for light or dark.
    void locationsIconFollowsTheme()
    {
        const QIcon icon = IconCache::glyph("drive-harddisk", "folder", QColor("#ff00ff"));
        if (icon.isNull())
            QSKIP("no icon theme here");
        const QImage img = icon.pixmap(16).toImage();
        int seen = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (c.alpha() < 128)
                    continue;
                ++seen;
                QCOMPARE(c.rgb() & 0xffffff, QColor("#ff00ff").rgb() & 0xffffff);
            }
        QVERIFY(seen > 0);
    }


    // The Locations window's lists light up under the mouse (Qt only tells
    // a list about hovering when its viewport asks for it).
    void locationsHover()
    {
        ServersDialog dlg(m_window.get());
        for (const char* name : {"servers", "bookmarkList"}) {
            auto* list = dlg.findChild<QListWidget*>(name);
            QVERIFY2(list, name);
            QVERIFY(list->viewport()->testAttribute(Qt::WA_Hover));
        }
        QVERIFY(dlg.styleSheet().contains("segment:hover"));

        // The Locations popup (and the other popups like it) too.
        m_left->showLocations();
        FuzzyPopup* popup = nullptr;
        auto visiblePopup = [&] {
            for (auto* f : m_window->findChildren<FuzzyPopup*>())
                if (f->isVisible())
                    return f;
            return static_cast<FuzzyPopup*>(nullptr);
        };
        QTRY_VERIFY((popup = visiblePopup()));
        auto* list = popup->findChild<QListView*>();
        QVERIFY(list->viewport()->testAttribute(Qt::WA_Hover));
        const QPointF at = list->visualRect(list->model()->index(2, 0)).center();
        QEnterEvent en(at, at, list->viewport()->mapToGlobal(at));
        QApplication::sendEvent(list->viewport(), &en);
        QHoverEvent hv(QEvent::HoverMove, at, list->viewport()->mapToGlobal(at), QPointF(-1, -1));
        QApplication::sendEvent(list->viewport(), &hv);
        QTest::qWait(50);
        popup->hide();
    }

    // The menu bar is shown by default (no top bar or hamburger menu) and can still be toggled.
    void menuBarOnly()
    {
        QVERIFY(!m_window->findChild<QWidget*>("topBar"));
        QVERIFY(!m_window->findChild<QPushButton*>("searchField"));
        QVERIFY(m_window->menuBar()->isVisibleTo(m_window.get()));
        auto restore = qScopeGuard([&] {
            if (!m_window->menuBar()->isVisibleTo(m_window.get()))
                QTest::keyClick(m_window.get(), Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        });
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QTest::keyClick(m_window.get(), Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(!m_window->menuBar()->isVisibleTo(m_window.get()));
        QTest::keyClick(m_window.get(), Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(m_window->menuBar()->isVisibleTo(m_window.get()));
        // The icon sits left of the menus.
        auto* logo = qobject_cast<QLabel*>(m_window->menuBar()->cornerWidget(Qt::TopLeftCorner));
        QVERIFY(logo && !logo->pixmap().isNull());
    }

    // F4 opens the editor chosen for the kind of file: pictures in the
    // picture editor, text in the text editor.
    void editorPerType()
    {
        auto script = [&](const QString& name) {
            const QString path = m_tmp.filePath(name);
            writeFile(path, QString("#!/bin/sh\necho %1 > \"$1.edited\"\n").arg(name).toUtf8());
            QFile::setPermissions(path, QFile::permissions(path) | QFile::ExeOwner);
            return path;
        };
        QSettings().setValue("tools/editor", script("text-editor"));
        QSettings().setValue("tools/imageEditor", script("image-editor"));
        auto restore = qScopeGuard([] {
            QSettings().remove("tools/editor");
            QSettings().remove("tools/imageEditor");
        });
        writeFile(L("pic.png"), "png");
        writeFile(L("notes.txt"), "txt");
        auto removeFiles = qScopeGuard([&] {
            for (const char* f : {"pic.png", "notes.txt", "pic.png.edited", "notes.txt.edited"})
                QFile::remove(L(f));
        });
        QTRY_VERIFY(leftModel()->rowOf("notes.txt") >= 0 && leftModel()->rowOf("pic.png") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "pic.png");
        QTest::keyClick(m_left->view(), Qt::Key_F4);
        QTRY_COMPARE(readFile(L("pic.png.edited")).trimmed(), QByteArray("image-editor"));
        moveCursorTo(m_left, "notes.txt");
        QTest::keyClick(m_left->view(), Qt::Key_F4);
        QTRY_COMPARE(readFile(L("notes.txt.edited")).trimmed(), QByteArray("text-editor"));

        // Settings › Tools: a box per kind; a command typed in is kept.
        SettingsDialog dlg(m_window.get());
        auto* video = dlg.findChild<QComboBox*>("editor-video");
        QVERIFY(video && dlg.findChild<QComboBox*>("editor-text") && dlg.findChild<QComboBox*>("editor-audio"));
        video->setEditText("my-video-editor --flag");
        emit video->lineEdit()->editingFinished();
        QCOMPARE(QSettings().value("tools/videoEditor").toString(), QString("my-video-editor --flag"));
        video->setCurrentIndex(0);  // "The default app", picked from the list
        emit video->activated(0);
        QCOMPARE(QSettings().value("tools/videoEditor").toString(), QString());
        QSettings().remove("tools/videoEditor");
    }

    // Settings › Keys: the words to find come in any order, and may name the
    // command and its key. A sequence of modal keys has to match as typed.
    void keyFilterWords()
    {
        QAction* vim = nullptr;
        for (QAction* a : m_window->actions())
            if (a->property("commandId").toString() == "modal-keys-vim-yazi")
                vim = a;
        QVERIFY(vim && !vim->isChecked());
        vim->trigger();
        auto off = qScopeGuard([vim] { vim->trigger(); });

        SettingsDialog dlg(m_window.get());
        QLineEdit* filter = nullptr;
        for (auto* e : dlg.findChildren<QLineEdit*>())
            if (e->placeholderText() == SettingsDialog::tr("Find a command or a key"))
                filter = e;
        QVERIFY(filter);
        auto found = [&](const QString& text) {
            filter->setText(text);
            QStringList names;
            for (auto* t : dlg.findChildren<QTreeWidget*>())
                if (t->columnCount() == 3 && t->headerItem()->text(0) == SettingsDialog::tr("Command"))
                    for (int i = 0; i < t->topLevelItemCount(); ++i)
                        names << t->topLevelItem(i)->text(0).section(QStringLiteral(" › "), 1);
            return names;
        };
        const int all = int(found(QString()).size());
        QVERIFY(found("copy folder").contains("Copy folder path as text"));
        QCOMPARE(found("folder copy"), found("copy folder"));
        QVERIFY(found("folder copy").size() < all);
        QVERIFY(found("ctrl+c clipboard").contains("Copy to clipboard"));
        QCOMPARE(found("folder nosuchword"), QStringList());
        QCOMPARE(found("g g").size(), 1);
    }

    // The built-in editor: F4 with it chosen; saving keeps the byte-order
    // mark, CRLF, permissions and links; other encodings are read-only;
    // closing with changes asks.
    void builtinEditor()
    {
        QSettings().setValue("tools/editor", "tandem");
        auto restore = qScopeGuard([] { QSettings().remove("tools/editor"); });
        writeFile(L("crlf.txt"), "\xEF\xBB\xBFone\r\ntwo\r\n");
        QFile::setPermissions(L("crlf.txt"), QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup);
        QVERIFY(QFile::link(L("crlf.txt"), L("crlf-link.txt")));
        writeFile(L("latin.txt"), "caf\xE9\n");
        auto removeFiles = qScopeGuard([&] {
            for (const char* f : {"crlf.txt", "crlf-link.txt", "latin.txt"})
                QFile::remove(L(f));
        });
        QTRY_VERIFY(leftModel()->rowOf("crlf-link.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "crlf-link.txt");
        QTest::keyClick(m_left->view(), Qt::Key_F4);
        TextEditor* ed = nullptr;
        QTRY_VERIFY((ed = m_window->findChild<TextEditor*>()) && !ed->editor()->isReadOnly());
        QCOMPARE(ed->editor()->toPlainText(), QString("one\ntwo\n"));
        QVERIFY(!ed->isModified());

        // F4 again: the same window.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_F4);
        QCOMPARE(m_window->findChildren<TextEditor*>().size(), 1);

        ed->editor()->moveCursor(QTextCursor::End);
        ed->editor()->insertPlainText("three\n");
        QVERIFY(ed->isModified());
        QVERIFY(ed->windowTitle().startsWith("● "));
        QSignalSpy saved(ed, &TextEditor::saved);
        ed->save();
        QTRY_COMPARE(saved.count(), 1);
        QCOMPARE(saved.first().first().toBool(), true);
        QVERIFY(!ed->isModified());
        QCOMPARE(readFile(L("crlf.txt")), QByteArray("\xEF\xBB\xBFone\r\ntwo\r\nthree\r\n"));
        QVERIFY(QFileInfo(L("crlf-link.txt")).isSymLink());
        const QFile::Permissions perms = QFile::permissions(L("crlf.txt"));  // rw-r----- as before
        QVERIFY(perms.testFlag(QFile::WriteOwner) && perms.testFlag(QFile::ReadGroup));
        QVERIFY(!perms.testFlag(QFile::WriteGroup) && !perms.testFlag(QFile::ReadOther));

        // Closing with changes asks; Discard leaves the file alone.
        ed->editor()->insertPlainText("four\n");
        QPointer<TextEditor> gone(ed);
        answerNextDialog([](QWidget* w) { qobject_cast<QMessageBox*>(w)->button(QMessageBox::Discard)->click(); });
        ed->close();
        QTRY_VERIFY(!gone);
        QCOMPARE(readFile(L("crlf.txt")), QByteArray("\xEF\xBB\xBFone\r\ntwo\r\nthree\r\n"));

        // Not UTF-8: read-only, with a note.
        TextEditor* latin = TextEditor::open(L("latin.txt"), m_window.get());
        QSignalSpy loaded(latin, &TextEditor::loaded);
        QTRY_VERIFY(loaded.count() == 1 || latin->isReadOnly());
        QTRY_VERIFY(latin->isReadOnly());
        QVERIFY(latin->editor()->isReadOnly());
        latin->close();
    }

    // The bottom-right All commands button opens the palette centered, and
    // focus loss clears any earlier popup anchor so later open() centers cleanly.
    void paletteCentered()
    {
        auto* all = static_cast<KeyButton*>(m_window->findChild<QAbstractButton*>("fkey-Ctrl+Shift+P"));
        QVERIFY(all && all->isVisible());
        QTRY_COMPARE(all->keys(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P).toString(QKeySequence::NativeText));
        all->click();
        auto visiblePopup = [&] {
            for (auto* f : m_window->findChildren<FuzzyPopup*>())
                if (f->isVisible())
                    return f;
            return static_cast<FuzzyPopup*>(nullptr);
        };
        FuzzyPopup* popup = nullptr;
        QTRY_VERIFY((popup = visiblePopup()));
        auto close = qScopeGuard([&] { if (popup->isVisible()) QTest::keyClick(popup->findChild<QLineEdit*>(), Qt::Key_Escape); });
        auto* edit = popup->findChild<QLineEdit*>();
        QCOMPARE(popup->x(), (m_window->width() - popup->width()) / 2);
        // Anchoring to a widget and then losing focus must clear the anchor so a later open() centers cleanly.
        PopupItem item;
        item.title = "One";
        popup->openOver(all, "Over", {item});
        QVERIFY(popup->isVisible());
        m_left->view()->setFocus();
        QTRY_VERIFY(!popup->isVisible());
        popup->open("Centered", {item});
        QVERIFY(popup->isVisible());
        QCOMPARE(popup->x(), (m_window->width() - popup->width()) / 2);
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
    }

    void dropDefaultAction()
    {
        auto restore = qScopeGuard([] { FileView::setDropMoves(false, true); });
        FileView::setDropMoves(true, true);
        QList<MountPoint> mounts;
        for (const auto& [path, device] : {std::pair{"/", "/dev/sda1"}, {"/home", "/dev/sda2"}, {"/run/media/usb", "/dev/sdb1"}}) {
            MountPoint m;
            m.path = path;
            m.device = device;
            mounts << m;
        }
        auto action = [&](const QStringList& from, const QString& to, bool archive = false) {
            return FileView::plainDropAction(from, to, archive, mounts);
        };
        QCOMPARE(action({"/home/me/a"}, "/home/me/b"), Qt::MoveAction);
        QCOMPARE(action({"/home/me/a"}, "/srv"), Qt::CopyAction);
        QCOMPARE(action({"/home2/a"}, "/srv"), Qt::MoveAction);  // not under /home
        QCOMPARE(action({"/run/media/usb/a"}, "/run/media/usb"), Qt::MoveAction);
        QCOMPARE(action({"/home/me/a", "/run/media/usb/a"}, "/home/me"), Qt::CopyAction);
        QCOMPARE(action({"/home/me/a"}, "/home/me/x.zip/inner", true), Qt::CopyAction);
        // A server counts as one drive.
        QCOMPARE(action({"/home/me/a"}, "sftp://desk/home"), Qt::CopyAction);
        QCOMPARE(action({"sftp://desk/a"}, "/home/me"), Qt::CopyAction);
        QCOMPARE(action({"sftp://desk/a", "sftp://desk/b/c"}, "sftp://desk/d"), Qt::MoveAction);
        QCOMPARE(action({"sftp://desk/a"}, "sftp://nas/d"), Qt::CopyAction);
        QCOMPARE(action({"sftp://desk/a"}, "sftp://desk/x.zip/inner", true), Qt::CopyAction);
        FileView::setDropMoves(true, false);
        QCOMPARE(action({"/home/me/a"}, "/srv"), Qt::MoveAction);
        QCOMPARE(action({"/home/me/a"}, "/home/me/x.zip/inner", true), Qt::CopyAction);
        QCOMPARE(action({"/home/me/a"}, "sftp://desk/home"), Qt::MoveAction);
        QCOMPARE(action({"sftp://desk/a"}, "/home/me"), Qt::MoveAction);

        // In a panel, on the drive the tests run on.
        writeFile(L("drag.txt"), "x");
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(L("drag.txt"))});
        FileView* v = m_left->view();
        const QPoint below(10, v->viewport()->height() - 5);
        auto dragWith = [&](Qt::KeyboardModifiers keys) {
            QDragEnterEvent enter(below, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, keys);
            QApplication::sendEvent(v->viewport(), &enter);
            QDragMoveEvent move(below, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, keys);
            QApplication::sendEvent(v->viewport(), &move);
            const QString text = v->dropText();
            QDragLeaveEvent leave;
            QApplication::sendEvent(v->viewport(), &leave);
            return text.section(' ', 0, 0);
        };
        FileView::setDropMoves(true, true);
        QCOMPARE(dragWith(Qt::NoModifier), QString("Move"));
        QCOMPARE(dragWith(Qt::ControlModifier), QString("Copy"));
        FileView::setDropMoves(false, true);
        QCOMPARE(dragWith(Qt::NoModifier), QString("Copy"));
        QCOMPARE(dragWith(Qt::ShiftModifier), QString("Move"));

        // Remote drag MIME payload (no local URLs) still reports the dragged name, not "0 items".
        {
            QMimeData remoteData;
            remoteData.setData("application/x-tandem-locations", "sftp://nas/srv/report.pdf");
            QDragEnterEvent enter(below, Qt::CopyAction | Qt::MoveAction, &remoteData, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(v->viewport(), &enter);
            QDragMoveEvent move(below, Qt::CopyAction | Qt::MoveAction, &remoteData, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(v->viewport(), &move);
            QVERIFY(v->dropText().contains("report.pdf"));
            QDragLeaveEvent leave;
            QApplication::sendEvent(v->viewport(), &leave);
        }

        // Inactive panel navigating must not overwrite the active panel's window title.
        m_left->view()->setFocus();
        QTRY_VERIFY(m_left->isActive());
        QVERIFY(m_window->windowTitle().contains(L()));
        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        QVERIFY(m_window->windowTitle().contains(L()));

        // Settings: the checkbox only counts while drops move.
        SettingsDialog dlg(m_window.get());
        dlg.show();
        dlg.findChild<QListWidget*>()->setCurrentRow(1);
        auto* sameDrive = dlg.findChild<QCheckBox*>("dropSameDrive");
        QVERIFY(sameDrive && !sameDrive->isEnabled());
        QToolButton* moves = nullptr;
        for (auto* b : dlg.findChildren<QToolButton*>())
            if (b->text() == QObject::tr("Moves"))
                moves = b;
        QVERIFY(moves);
        moves->click();
        QVERIFY(FileView::dropMoves());
        QVERIFY(sameDrive->isEnabled());
        sameDrive->setChecked(false);
        QVERIFY(!FileView::dropMovesSameDriveOnly());
        QCOMPARE(QSettings().value("input/dropMoves").toBool(), true);
        QSettings().remove("input/dropMoves");
        QSettings().remove("input/dropMovesSameDrive");
    }

    // Locations › Bookmarks: a list like the servers, the selected one in a
    // form; keys, folders and order saved together, nothing on a clash.
    void bookmarksWindow()
    {
        FolderHistory& h = FolderHistory::instance();
        QTRY_VERIFY(h.isLoaded());
        const auto before = h.pinnedBookmarks();
        auto restore = qScopeGuard([&] { h.setBookmarks(before); });
        h.setBookmarks({{"a", L()}, {"", L("sub")}});
        ServersDialog dlg(m_window.get());
        dlg.showBookmarks(true);
        BookmarksEditor* ed = dlg.bookmarks();
        ed->setCurrentFolder(R());
        QListWidget* list = ed->list();
        QCOMPARE(list->count(), 2);
        QCOMPARE(list->item(1)->data(Qt::UserRole).toString(), L("sub"));
        list->setCurrentRow(1);
        ed->keyEdit()->setText("s");  // a key for the one without
        QCOMPARE(list->item(1)->data(kCardBadgeRole).toString(), QString("s"));
        list->setCurrentRow(0);
        QCOMPARE(ed->keyEdit()->text(), QString("a"));
        ed->folderEdit()->setText(L("sub/deep"));  // another folder
        QCOMPARE(list->item(0)->text(), QString("deep"));
        for (auto* b : dlg.findChildren<QPushButton*>())
            if (b->text().remove('&') == "Add this folder")
                b->click();
        QCOMPARE(list->count(), 3);
        QCOMPARE(ed->folderEdit()->text(), R());
        ed->keyEdit()->setText("s");  // used twice: said so, free ones offered
        auto* note = dlg.findChild<QLabel*>("keyNote");
        QVERIFY(note->text().contains("sub"));
        QPushButton* free = nullptr;
        for (auto* b : note->parentWidget()->findChildren<QPushButton*>())
            if (!b->isHidden())
                free = b;
        QVERIFY(free);
        const QString suggested = free->text();
        free->click();
        QCOMPARE(ed->keyEdit()->text(), suggested);
        QVERIFY(note->text().startsWith("Free"));
        ed->keyEdit()->setText("s");  // used twice: not saved
        QVERIFY(!dlg.save());
        QCOMPARE(h.pinnedBookmarks(), QList<FolderHistory::Bookmark>({{"a", L()}, {"", L("sub")}}));
        ed->keyEdit()->setText("r");
        list->insertItem(0, list->takeItem(2));  // reordered, as by dragging
        QVERIFY(dlg.save());
        QCOMPARE(h.pinnedBookmarks(),
                 QList<FolderHistory::Bookmark>({{"r", R()}, {"a", L("sub/deep")}, {"s", L("sub")}}));
    }

    // The star by the path: ☆ bookmarks the folder, ★ (with its key) opens
    // the key popup under it; Ctrl+Shift+D opens the same.
    void starBookmarks()
    {
        FolderHistory& h = FolderHistory::instance();
        QTRY_VERIFY(h.isLoaded());
        auto cleanup = qScopeGuard([&] { h.setPinned(L(), false); });
        h.setPinned(L(), false);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        auto* star = qobject_cast<QToolButton*>(m_left->starButton());
        QVERIFY(star && star->isVisible());
        QTRY_COMPARE(star->text(), QString("☆"));
        star->click();
        QVERIFY(h.isPinned(L()));
        QTRY_COMPARE(star->text(), QString("★"));
        auto* chords = m_window->findChild<KeyChordPopup*>();
        star->click();
        QTRY_VERIFY(chords->isVisible());
        const QPoint below = star->mapTo(m_window.get(), QPoint(0, star->height()));
        QVERIFY(chords->y() >= below.y());  // under the star, not somewhere else
        QTest::keyClicks(chords, "lx");
        QTest::keyClick(chords, Qt::Key_Return);
        QTRY_COMPARE(star->text(), QString("★ lx"));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isVisible());
        QVERIFY(chords->y() >= below.y());
        QTest::keyClick(chords, Qt::Key_Delete);  // remove it
        QTRY_COMPARE(star->text(), QString("☆"));
        QVERIFY(!h.isPinned(L()));
    }

    void bookmarkChords()
    {
        FolderHistory& h = FolderHistory::instance();
        QTRY_VERIFY(h.isLoaded());
        h.setBookmark(L("sub"), "cp");
        h.setBookmark(L("sub/deep"), "cd");
        h.setBookmark(R(), "c");  // also a prefix of the two above
        // The one that shows: which popup comes first among the window's
        // children changes as they are raised.
        FuzzyPopup* popup = nullptr;
        auto visiblePopup = [&] {
            for (auto* f : m_window->findChildren<FuzzyPopup*>())
                if (f->isVisible())
                    return f;
            return static_cast<FuzzyPopup*>(nullptr);
        };
        auto* chords = m_window->findChild<KeyChordPopup*>();
        QVERIFY(chords);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        auto rows = [&] {
            QStringList keys;
            auto* view = popup->findChild<QListView*>();
            for (int r = 0; r < view->model()->rowCount(); ++r) {
                view->setCurrentIndex(view->model()->index(r, 0));
                keys << popup->currentItem()->chord;
            }
            view->setCurrentIndex(view->model()->index(0, 0));
            return keys;
        };

        // A chain: "c" waits and shows the three, the exact one first; "p" jumps.
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY((popup = visiblePopup()));
        QTest::keyClicks(QApplication::focusWidget(), "c");
        QCOMPARE(rows(), QStringList({"c", "cp", "cd"}));
        QTest::keyClicks(QApplication::focusWidget(), "p");
        QTRY_VERIFY(!popup->isVisible());
        QTRY_COMPARE(leftModel()->path(), L("sub"));

        // Enter takes the exact key even though longer ones start with it.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "c");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), R());

        // The key the hint names works from inside it.
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isVisible());
        QVERIFY(!popup->isVisible());
        QTest::keyClick(chords, Qt::Key_Escape);
        QTRY_VERIFY(!chords->isVisible());

        // The switch shows Key; Tab makes it Search, by name, keys or not.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QToolButton* mode = popup->findChild<QToolButton*>("mode");
        QVERIFY(mode && mode->isVisible());
        QCOMPARE(mode->text(), QString("Key"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
        QCOMPARE(mode->text(), QString("Search"));
        QTest::keyClicks(QApplication::focusWidget(), "c");  // a key, but searching: no jump
        QVERIFY(popup->isVisible());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backspace);
        QTest::keyClicks(QApplication::focusWidget(), "deep");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == L("sub/deep"));
        QVERIFY(popup->isVisible());  // no jump while searching
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));

        // Letters no key starts with search by themselves; the switch says so.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "rig");
        QCOMPARE(mode->text(), QString("Search"));
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == R());

        // Shift+Enter: the other panel; Ctrl+Enter: a new tab.
        const QString rightBefore = rightModel()->path();
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return, Qt::ShiftModifier);
        QTRY_VERIFY(!popup->isVisible());
        QTRY_COMPARE(rightModel()->path(), R());
        QCOMPARE(leftModel()->path(), L("sub/deep"));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
        QTest::keyClicks(QApplication::focusWidget(), "right");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == R());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L("sub/deep"), R()}));
        m_left->closeCurrentTab();
        QTRY_COMPARE(m_left->tabPaths(), QStringList({L("sub/deep")}));
        m_right->navigate(rightBefore);
        QTRY_COMPARE(rightModel()->path(), rightBefore);

        // Tab takes the free key the hint offers.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isVisible());
        for (int i = 0; i < 2; ++i)
            QTest::keyClick(chords, Qt::Key_Backspace);  // clear "cd"
        QStringList used;
        for (const auto& b : h.bookmarks())
            if (b.path != L("sub/deep"))
                used << b.key;
        QVERIFY(Keymap::instance().keysAfterBookmarkPrefix().contains("g"));  // g g: top
        used << Keymap::instance().keysAfterBookmarkPrefix();
        const QString suggested = FolderHistory::suggestKeys(L("sub/deep"), used).value(0);
        QVERIFY(!suggested.isEmpty());
        QTest::keyClick(chords, Qt::Key_Tab);
        QTest::keyClick(chords, Qt::Key_Return);
        QTRY_COMPARE(h.bookmarkKey(L("sub/deep")), suggested);

        // Assign a new chain to the current folder.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isVisible());
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(chords, Qt::Key_Backspace);  // clear the existing "cd"
        QTest::keyClicks(chords, "zz");
        QTest::keyClick(chords, Qt::Key_Return);
        QTRY_COMPARE(h.pathForKey("zz"), L("sub/deep"));

        // Vim: g + key.
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->setVimKeys(true);
        m_left->view()->setFocus();
        QTest::keyClicks(m_left->view(), "gz");
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "z");
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        // …and ' opens the list first, then the key.
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_left->view()->setFocus();
        QTest::keyClicks(m_left->view(), "'");
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "zz");
        QTRY_COMPARE(leftModel()->path(), L("sub/deep"));
        m_left->setVimKeys(false);

        // Regression: with the right panel focused, the jump goes to the right panel.
        h.setBookmark(L("sub"), "q");
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());
        const QString leftBefore = leftModel()->path();
        QTest::keyClick(m_right->view(), Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "q");
        QTRY_COMPARE(rightModel()->path(), L("sub"));
        QCOMPARE(leftModel()->path(), leftBefore);
        QVERIFY(m_right->isActive());
        // …and the same for the fuzzy jump.
        QTest::keyClick(m_right->view(), Qt::Key_J, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClicks(QApplication::focusWidget(), "sub dee");
        QTRY_VERIFY(popup->currentItem() && popup->currentItem()->key == L("sub/deep"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_COMPARE(rightModel()->path(), L("sub/deep"));
        QCOMPARE(leftModel()->path(), leftBefore);
        h.setPinned(L("sub"), false);
        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        m_left->view()->setFocus();

        // Regression: with more bookmarks than fit one row, every row of the
        // assign grid gets its full height (rows were squeezed, text cut off).
        h.setBookmark(L("sub"), "a");
        h.setBookmark(L(), "b");
        QTest::keyClick(m_left->view(), Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isVisible());
        QApplication::processEvents();
        for (QLabel* label : chords->findChildren<QLabel*>()) {
            if (!label->isVisible())
                continue;
            const int needed = label->hasHeightForWidth() ? label->heightForWidth(label->width()) : label->sizeHint().height();
            QVERIFY2(label->height() >= needed, qPrintable(label->text()));
            QVERIFY(chords->rect().contains(label->mapTo(chords, label->rect().bottomRight())));
        }
        QTest::keyClick(chords, Qt::Key_Escape);
        QTRY_VERIFY(!chords->isVisible());
        h.setPinned(L(), false);

        for (const QString& p : {L("sub"), L("sub/deep"), R()})
            h.setPinned(p, false);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void searchAsFolder()
    {
        QVERIFY(QDir().mkpath(L("srch/a/b")));
        writeFile(L("srch/a/report.txt"), "quarterly numbers");
        writeFile(L("srch/a/b/report-old.txt"), "old");
        writeFile(L("srch/other.md"), "numbers here too");
        m_left->navigate(L("srch"));
        QTRY_COMPARE(leftModel()->path(), L("srch"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        DirTab* folderTab = m_left->tab();

        // Alt+F7: the text in files; names are the filter's (Ctrl+Shift+F).
        QTest::keyClick(m_left->view(), Qt::Key_F7, Qt::AltModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QTest::keyClicks(QApplication::focusWidget(), "numbers");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(m_left->tab()->isSearch());
        DirTab* resultsTab = m_left->tab();
        QVERIFY(resultsTab != folderTab);  // results in a tab of their own
        QTRY_VERIFY(!m_left->tab()->isSearching());
        QTRY_VERIFY(leftModel()->rowOf("a/report.txt") >= 0);
        QVERIFY(leftModel()->rowOf("other.md") >= 0);
        QCOMPARE(leftModel()->rowOf("a/b/report-old.txt"), -1);

        // Results behave like files: the full path is right, delete works.
        moveCursorTo(m_left, "other.md");
        QCOMPARE(m_left->currentPath(), L("srch/other.md"));
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F8, Qt::ShiftModifier);
        QTRY_VERIFY(!QFile::exists(L("srch/other.md")));
        QTRY_COMPARE(leftModel()->rowOf("other.md"), -1);

        // Searching again reuses the tab.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_F7, Qt::AltModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QCOMPARE(qobject_cast<QLineEdit*>(QApplication::focusWidget())->text(), QString("numbers"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(QApplication::focusWidget(), "old");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(!m_left->tab()->isSearching());
        QTRY_COMPARE(m_left->tab()->searchFound(), 1);
        QCOMPARE(m_left->tab(), resultsTab);
        QVERIFY(leftModel()->rowOf("a/b/report-old.txt") >= 0);

        // Esc leaves the results, back in the folder searched.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_Escape);
        QTRY_COMPARE(m_left->tab(), folderTab);
        QCOMPARE(leftModel()->path(), L("srch"));
        QVERIFY(leftModel()->rowOf("a") >= 0);

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // Ctrl+Shift+F: the filter through all subfolders, live; Alt+S takes the
    // words to this folder only and back; marks stay while the words change.
    void deepFilter()
    {
        QVERIFY(QDir().mkpath(L("deep/photos/2024")));
        writeFile(L("deep/photos/2024/beach.raw"), "x");
        writeFile(L("deep/photos/2024/beach.jpg"), "x");
        writeFile(L("deep/notes.txt"), "x");
        m_left->navigate(L("deep"));
        QTRY_COMPARE(leftModel()->path(), L("deep"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();

        DirTab* folderTab = m_left->tab();
        const QStringList tabsBefore = m_left->tabPaths();
        QTest::keyClick(m_left->view(), Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(m_left->tab()->isLive());
        // The results get a tab of their own, left out of the saved tabs.
        QVERIFY(m_left->tab() != folderTab);
        QCOMPARE(folderTab->model()->path(), L("deep"));
        QCOMPARE(m_left->tabPaths(), tabsBefore);
        auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(edit);
        QTest::keyClicks(edit, "ph 24 raw");
        QTRY_COMPARE(leftModel()->rowOf("photos/2024/beach.raw") >= 0, true);
        QCOMPARE(leftModel()->rowOf("photos/2024/beach.jpg"), -1);
        QTRY_COMPARE(m_left->tab()->searchFound(), 1);

        // Into the list, mark it, change the words: the mark stays in view.
        QTest::keyClick(edit, Qt::Key_Down);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(m_left->view()));
        moveCursorTo(m_left, "photos/2024/beach.raw");
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        QTest::keyClick(m_left->view(), Qt::Key_Escape);  // back to the words
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(edit));
        edit->setText("notes");
        QTRY_VERIFY(leftModel()->rowOf("notes.txt") >= 0);
        QVERIFY(leftModel()->rowOf("photos/2024/beach.raw") >= 0);
        QCOMPARE(leftModel()->markedNames(), QStringList({"photos/2024/beach.raw"}));

        // Alt+S: this folder only, same words; and back.
        QTest::keyClick(edit, Qt::Key_S, Qt::AltModifier);
        QTRY_COMPARE(m_left->tab(), folderTab);
        QTRY_COMPARE(leftModel()->filter(), QString("notes"));
        QCOMPARE(leftModel()->rowOf("photos"), -1);
        QTest::keyClick(edit, Qt::Key_S, Qt::AltModifier);
        QTRY_VERIFY(m_left->tab()->isLive());
        QTRY_VERIFY(leftModel()->rowOf("notes.txt") >= 0);

        QVERIFY(m_left->tab() != folderTab);
        QVERIFY(folderTab->model()->filter().isEmpty());  // the words went along

        // Hidden files too, with a click; the words stay.
        writeFile(L("deep/.notes-hidden"), "x");
        auto* all = m_left->findChild<QCheckBox*>("filterAll");
        QVERIFY(all && all->isVisible());
        QTRY_VERIFY(!m_left->tab()->isSearching());
        QCOMPARE(leftModel()->rowOf(".notes-hidden"), -1);
        all->click();
        QTRY_VERIFY(leftModel()->rowOf(".notes-hidden") >= 0);
        QCOMPARE(edit->text(), QString("notes"));
        all->click();
        QTRY_COMPARE(leftModel()->rowOf(".notes-hidden"), -1);

        // Esc in the words closes the results, back in the folder's tab.
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_COMPARE(m_left->tab(), folderTab);
        QCOMPARE(m_left->tabPaths(), tabsBefore);
        QTRY_COMPARE(leftModel()->path(), L("deep"));
        QVERIFY(leftModel()->filter().isEmpty());
        QVERIFY(leftModel()->rowOf("photos") >= 0);

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    // More matches than the list takes: all are counted, and more words get to
    // any of them, however late the walk comes by it.
    void deepFilterManyMatches()
    {
        QVERIFY(QDir().mkpath(L("many/sub")));
        const int files = DirTab::kLiveShown + 200;
        for (int i = 0; i < files; ++i)
            writeFile(L(QStringLiteral("many/sub/item%1.txt").arg(i)), "");
        DirTab tab;
        tab.startLiveSearch(L("many"));
        QVERIFY(!tab.isSearching());
        tab.setLiveQuery("item");
        QTRY_COMPARE_WITH_TIMEOUT(tab.searchFound(), files, 10000);
        QTRY_VERIFY(!tab.isSearching());
        QCOMPARE(tab.model()->stats().files, DirTab::kLiveShown);

        for (const int i : {0, files / 2, files - 1}) {
            const QString name = QStringLiteral("sub/item%1.txt").arg(i);
            tab.setLiveQuery(name);
            QTRY_VERIFY(tab.model()->rowOf(name) >= 0 && tab.model()->stats().files == 1);
            QTRY_COMPARE(tab.searchFound(), 1);
        }

        // More letters narrow a complete list, fewer widen it again; nothing twice.
        tab.setLiveQuery("item519");
        QTRY_COMPARE(tab.model()->stats().files, 11);  // item519, item5190 … item5199
        QTRY_VERIFY(!tab.isSearching());
        tab.setLiveQuery("item5190");
        QTRY_COMPARE(tab.model()->stats().files, 1);
        QCOMPARE(tab.searchFound(), 1);
        tab.setLiveQuery("item519");
        QTRY_COMPARE(tab.model()->stats().files, 11);
        QTRY_COMPARE(tab.searchFound(), 11);
        // Deleted elsewhere: the next walk takes it off the list.
        QTRY_VERIFY(!tab.isSearching());
        QVERIFY(QFile::remove(L("many/sub/item5195.txt")));
        tab.setLiveQuery("item51");
        QTRY_VERIFY(!tab.isSearching() && tab.searchFound() == 110);  // 51, 510 … 519, 5100 … 5199 less one
        QCOMPARE(tab.model()->rowOf("sub/item5195.txt"), -1);
        // Another pattern adds matches.
        tab.setLiveQuery("*5190.txt");
        QTRY_COMPARE(tab.model()->stats().files, 1);
        QTRY_VERIFY(!tab.isSearching());
        tab.setLiveQuery("*5190.txt *5191.txt");
        QTRY_COMPARE(tab.model()->stats().files, 2);
        tab.setLiveQuery("");
        QTRY_COMPARE(tab.model()->stats().files, 0);
        QVERIFY(ioPool()->waitForDone(5000));
    }

    // Ctrl+Shift+F on a server: the walk goes through the backend, off the
    // UI thread; the matches from all subfolders copy flat into a local folder.
    void deepFilterOnServer()
    {
        QTemporaryDir serverDir;
        QVERIFY(QDir(serverDir.path()).mkpath("docs/a/b"));
        writeFile(serverDir.filePath("docs/a/report.pdf"), "r");
        writeFile(serverDir.filePath("docs/a/b/notes.pdf"), "n");
        writeFile(serverDir.filePath("docs/a/b/photo.jpg"), "p");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        registerBackend("test", backend);
        auto unregister = qScopeGuard([] { registerBackend("test", nullptr); });
        QVERIFY(QDir().mkpath(R("from-server")));
        m_right->navigate(R("from-server"));
        QTRY_COMPARE(rightModel()->path(), R("from-server"));
        m_left->navigate("test://srv/docs");
        QTRY_COMPARE(leftModel()->path(), QString("test://srv/docs"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        backend->uiThreadCalls = 0;

        QTest::keyClick(m_left->view(), Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(m_left->tab()->isLive());
        QVERIFY(m_left->isRemote());  // a delete there must not look for a trash
        auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(edit);
        QTest::keyClicks(edit, "*.pdf");
        QTRY_COMPARE(m_left->tab()->searchFound(), 2);
        QTRY_VERIFY(leftModel()->rowOf("a/b/notes.pdf") >= 0);
        QVERIFY(leftModel()->rowOf("a/report.pdf") >= 0);
        QCOMPARE(leftModel()->rowOf("a/b/photo.jpg"), -1);
        QCOMPARE(leftModel()->entry(leftModel()->rowOf("a/report.pdf"))->size, qint64(1));

        leftModel()->markAll(true);
        m_left->view()->setFocus();
        answerNextDialog([](QWidget* w) { acceptDialog(w); });  // the destination prompt
        QTest::keyClick(m_left->view(), Qt::Key_F5);
        QTRY_COMPARE_WITH_TIMEOUT(readFile(R("from-server/report.pdf")), QByteArray("r"), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(readFile(R("from-server/notes.pdf")), QByteArray("n"), 5000);
        QVERIFY(!QFile::exists(R("from-server/photo.jpg")));
        QCOMPARE(backend->uiThreadCalls.load(), 0);

        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(!m_left->tab()->isSearch());
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        QVERIFY(ioPool()->waitForDone(5000));
    }

    // Shelves: Ctrl+B and a digit puts the marked files on one (b1 with
    // modal keys); a chip shows it; Ctrl+Shift+B copies it here; the chip
    // opens it: Del takes one off, Ctrl+Del clears it.
    void pickWindow()
    {
        QVERIFY(QDir().mkpath(L("pick-src/sub")));
        writeFile(L("pick-src/old.txt"), "1");
        writeFile(L("pick-src/new.txt"), "2");
        const auto setTime = [&](const QString& path, qint64 secs) {
            const timespec t[2] = {{time_t(secs), 0}, {time_t(secs), 0}};
            QCOMPARE(utimensat(AT_FDCWD, QFile::encodeName(path).constData(), t, 0), 0);
        };
        setTime(L("pick-src/old.txt"), 1000);
        setTime(L("pick-src/sub"), 2000);
        setTime(L("pick-src/new.txt"), 3000);
        const QString gone = L("pick-src/gone.txt");
        Shelves::instance().clear(2);
        QCOMPARE(Shelves::instance().add(2, {L("pick-src/old.txt"), L("pick-src/sub"), gone}), 3);
        FolderHistory::instance().visit(L("pick-src"));

        PickWindow w;
        w.show();
        const auto row = [&](int r) { return static_cast<PopupModel*>(w.list()->model())->item(r); };
        const auto rowOf = [&](const QString& path) {
            for (int r = 0; r < w.list()->model()->rowCount(); ++r)
                if (row(r)->key == path)
                    return r;
            return -1;
        };
        // The shelf comes first; what's gone from disk drops out.
        QCOMPARE(row(0)->key, L("pick-src/old.txt"));
        QTRY_COMPARE(rowOf(gone), -1);
        QCOMPARE(w.dragPaths(), QStringList{L("pick-src/old.txt")});
        QTest::keyClick(w.edit(), Qt::Key_Right);  // a file can't be entered
        QCOMPARE(w.folder(), QString());
        QTest::keyClick(w.edit(), Qt::Key_Down);
        QTest::keyClick(w.edit(), Qt::Key_Right);
        QCOMPARE(w.folder(), L("pick-src/sub"));

        // Up again, on the folder we came from; the newest first.
        QTest::keyClick(w.edit(), Qt::Key_Left);
        QCOMPARE(w.folder(), L("pick-src"));
        QTRY_COMPARE(w.list()->model()->rowCount(), 3);
        QCOMPARE(row(0)->title, QStringLiteral("new.txt"));
        QCOMPARE(row(2)->title, QStringLiteral("old.txt"));
        QCOMPARE(w.list()->currentIndex().row(), 1);

        // Marks stay while filtering and leaving the folder; the footer badge shows the count.
        auto* markBadge = w.findChild<QLabel*>(QStringLiteral("pickMarkBadge"));
        QVERIFY(markBadge && !markBadge->isVisible());
        QTest::keyClicks(w.edit(), "old");
        QCOMPARE(w.list()->model()->rowCount(), 1);
        QTest::keyClick(w.edit(), Qt::Key_Insert);  // while searching, Space is typed
        w.edit()->clear();
        QTest::keyClick(w.edit(), Qt::Key_Space);
        QCOMPARE(w.marked(), QStringList({L("pick-src/old.txt"), L("pick-src/new.txt")}));
        QVERIFY(markBadge->isVisible());
        QCOMPARE(markBadge->text(), QStringLiteral("2 marked"));
        w.showPlaces();
        w.openFolder(L("pick-src"));
        QTRY_COMPARE(w.list()->model()->rowCount(), 3);

        // Dragging a marked row takes all marked ones; another one only itself.
        // Not dropped: the window is back. Dropped: it's done.
        QSignalSpy dropped(&w, &PickWindow::dropped);
        QSignalSpy closed(&w, &PickWindow::closed);
        QStringList given;
        bool accept = false;
        w.runDrag = [&](QMimeData* mime, const QPixmap&) {
            given = locationsOf(mime);
            delete mime;
            w.hide();
            return accept;
        };
        const auto dragRow = [&](int r) {
            const QPoint at = w.list()->visualRect(w.list()->model()->index(r, 0)).center();
            QWidget* v = w.list()->viewport();
            QTest::mousePress(v, Qt::LeftButton, {}, at);
            QMouseEvent move(QEvent::MouseMove, at + QPoint(60, 0), v->mapToGlobal(at + QPoint(60, 0)), Qt::NoButton,
                             Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(v, &move);
            QTest::mouseRelease(v, Qt::LeftButton, {}, at);
        };
        dragRow(1);
        QCOMPARE(given, QStringList{L("pick-src/sub")});
        QVERIFY(w.isVisible());
        QCOMPARE(dropped.size(), 0);
        accept = true;
        dragRow(0);
        QCOMPARE(given, w.marked());
        QCOMPARE(dropped.size(), 1);
        QVERIFY(!w.isVisible());
        QCOMPARE(closed.size(), 0);

        // A typed path lists its folder; the name after the last / filters it.
        writeFile(L("pick-src/my notes.txt"), "3");
        writeFile(L("pick-src/.hidden"), "4");
        PickWindow p;
        p.show();
        const int places = p.list()->model()->rowCount();
        const auto title = [&](int r) { return static_cast<PopupModel*>(p.list()->model())->item(r)->title; };
        QTest::keyClicks(p.edit(), L("pick-src") + "/");
        QTRY_COMPARE(p.list()->model()->rowCount(), 4);
        QVERIFY(!p.list()->currentIndex().isValid());
        QTest::keyClicks(p.edit(), "my n");  // the space belongs to the name
        QCOMPARE(p.list()->model()->rowCount(), 1);
        QCOMPARE(title(0), QStringLiteral("my notes.txt"));
        QCOMPARE(p.dragPaths(), QStringList{L("pick-src/my notes.txt")});
        p.edit()->setText(L("pick-src/.hi"));  // a dot shows hidden files
        QTRY_COMPARE(p.list()->model()->rowCount(), 1);
        QCOMPARE(title(0), QStringLiteral(".hidden"));
        p.edit()->clear();  // and back to the places
        QCOMPARE(p.list()->model()->rowCount(), places);
        p.edit()->setText(L("pick-src/su"));
        QTRY_COMPARE(p.list()->model()->rowCount(), 1);
        QTest::keyClick(p.edit(), Qt::Key_Return);
        QCOMPARE(p.folder(), L("pick-src/sub"));
        QVERIFY(p.edit()->text().isEmpty());
        p.edit()->setText(L("pick-src/"));  // Enter after the / opens it
        QTRY_COMPARE(p.list()->model()->rowCount(), 4);
        QTest::keyClick(p.edit(), Qt::Key_Return);
        QCOMPARE(p.folder(), L("pick-src"));
        p.edit()->setText(QStringLiteral("/no-such-folder-here/"));
        QTRY_COMPARE(p.list()->model()->rowCount(), 0);

        // Ctrl+D and a bookmark's key, as in the main window; a plain letter searches.
        FolderHistory::instance().setBookmark(L("pick-src/sub"), QStringLiteral("zq"));
        p.showPlaces();
        QTest::keyClicks(p.edit(), "zq");
        QCOMPARE(p.folder(), QString());
        p.edit()->clear();
        QTest::keyClick(p.edit(), Qt::Key_D, Qt::ControlModifier);
        auto* marks = p.findChild<FuzzyPopup*>();
        QVERIFY(marks && marks->isVisible());
        QTest::keyClicks(marks->findChild<QLineEdit*>(), "zq");
        QTRY_COMPARE(p.folder(), L("pick-src/sub"));
        QVERIFY(!marks->isVisible());
        // Esc closes the list only.
        QTest::keyClick(p.edit(), Qt::Key_D, Qt::ControlModifier);
        QTest::keyClick(marks->findChild<QLineEdit*>(), Qt::Key_Escape);
        QVERIFY(!marks->isVisible());
        QVERIFY(p.isVisible());
        FolderHistory::instance().setPinned(L("pick-src/sub"), false);

        // Tandem's sort keys: by name, again the other way round; remembered.
        // Not in the places, which say so.
        PickWindow s;
        s.show();
        QTest::keyClick(s.edit(), Qt::Key_F3, Qt::ControlModifier);
        QCOMPARE(s.sort(), (SortSpec{SortColumn::Time, true, false}));
        const auto labels = s.findChildren<QLabel*>();
        QVERIFY(std::any_of(labels.begin(), labels.end(), [](QLabel* l) {
            return l->isVisible() && l->text() == QStringLiteral("Open a folder to sort it");
        }));
        const auto sTitle = [&](int r) {  // empty while it lists again
            const PopupItem* it = static_cast<PopupModel*>(s.list()->model())->item(r);
            return it ? it->title : QString();
        };
        s.openFolder(L("pick-src"));
        QTRY_COMPARE(s.list()->model()->rowCount(), 4);
        QTest::keyClick(s.edit(), Qt::Key_F3, Qt::ControlModifier);
        QTRY_COMPARE(sTitle(1), QStringLiteral("my notes.txt"));
        QCOMPARE(sTitle(0), QStringLiteral("sub"));
        QTest::keyClick(s.edit(), Qt::Key_F3, Qt::ControlModifier);
        QTRY_COMPARE(sTitle(1), QStringLiteral("old.txt"));
        QCOMPARE(PickWindow().sort(), (SortSpec{SortColumn::Name, true, true}));
        // Ctrl+H shows hidden files; Ctrl+F5 back to the newest first.
        setTime(L("pick-src/.hidden"), QDateTime::currentSecsSinceEpoch() + 1000);
        QTest::keyClick(s.edit(), Qt::Key_H, Qt::ControlModifier);
        QTRY_COMPARE(s.list()->model()->rowCount(), 5);
        QTest::keyClick(s.edit(), Qt::Key_F5, Qt::ControlModifier);
        QTRY_COMPARE(sTitle(0), QStringLiteral(".hidden"));
        QCOMPARE(s.sort(), (SortSpec{SortColumn::Time, true, false}));

        // Ctrl+J: every visited folder, searched with what was typed.
        FolderHistory::instance().visit(L("pick-src/sub"));
        s.showPlaces();
        QTest::keyClicks(s.edit(), "pick-src/su");
        QTest::keyClick(s.edit(), Qt::Key_J, Qt::ControlModifier);
        auto* jump = s.findChild<FuzzyPopup*>();
        QVERIFY(jump && jump->isVisible());
        QCOMPARE(jump->query(), QStringLiteral("pick-src/su"));
        QCOMPARE(jump->currentItem()->key, L("pick-src/sub"));
        QTest::keyClick(jump->findChild<QLineEdit*>(), Qt::Key_Return);
        QTRY_COMPARE(s.folder(), L("pick-src/sub"));

        // Ctrl+Q: a preview beside the list that follows the cursor; remembered.
        PickWindow v;
        v.show();
        v.openFolder(L("pick-src"));
        QTRY_VERIFY(v.list()->currentIndex().isValid());
        const int narrow = v.width();
        QTest::keyClick(v.edit(), Qt::Key_Q, Qt::ControlModifier);
        QVERIFY(v.preview());
        QVERIFY(v.previewButton()->isChecked());
        QVERIFY(v.width() > narrow);
        QTRY_COMPARE(v.preview()->currentPath(), v.dragPaths().first());
        QTest::keyClick(v.edit(), Qt::Key_Down);
        QTRY_COMPARE(v.preview()->currentPath(), v.dragPaths().first());
        QVERIFY(PickWindow().preview());
        v.previewButton()->click();
        QVERIFY(!v.preview());
        QVERIFY(!v.previewButton()->isChecked());
        QCOMPARE(v.width(), narrow);

        // Started on a file (tandem-fm --pick some/file): its folder, on it.
        v.openFolder(L("pick-src/old.txt"));
        QTRY_COMPARE(v.folder(), L("pick-src"));
        QTRY_COMPARE(v.dragPaths(), QStringList{L("pick-src/old.txt")});

        // Copying hands the files to the clipboard; Esc just closes.
        PickWindow c;
        c.show();
        QSignalSpy copied(&c, &PickWindow::copied);
        QTest::keyClick(c.edit(), Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(copied.size(), 1);
        QCOMPARE(locationsOf(QApplication::clipboard()->mimeData()), QStringList{L("pick-src/old.txt")});
        PickWindow x;
        x.show();
        QSignalSpy xClosed(&x, &PickWindow::closed);
        QTest::keyClick(x.edit(), Qt::Key_Escape);
        QCOMPARE(xClosed.size(), 1);
        // --pick --shelf N puts shelf N first in Places, and updates live on shelf changes.
        Shelves::instance().clear(1);
        Shelves::instance().clear(3);
        Shelves::instance().add(1, {L("pick-src/old.txt")});
        Shelves::instance().add(3, {L("pick-src/new.txt")});
        PickRequest pref;
        pref.shelf = 3;
        PickWindow ps(pref);
        ps.show();
        const auto psRow = [&](int r) { return static_cast<PopupModel*>(ps.list()->model())->item(r); };
        QCOMPARE(psRow(0)->key, L("pick-src/new.txt"));
        QCOMPARE(psRow(0)->section, QStringLiteral("Shelf 3"));
        Shelves::instance().clear(3);
        QTRY_COMPARE(psRow(0)->key, L("pick-src/old.txt"));
        Shelves::instance().clear(1);
        Shelves::instance().clear(2);

        // Headless shelf CLI flags: --shelve, --shelves [--counts|N], --clear-shelves [N...].
        QTemporaryDir cliCfg;
        auto runCli = [&](const QStringList& args, QString* out = nullptr) {
            QProcess p;
            p.start(QStringLiteral(TANDEM_BIN), QStringList{QStringLiteral("--config-dir"), cliCfg.path()} + args);
            if (!p.waitForFinished(10000))
                return -1;
            if (out)
                *out = QString::fromUtf8(p.readAllStandardOutput());
            return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
        };
        QString out;
        QCOMPARE(runCli({QStringLiteral("--shelve"), QStringLiteral("--shelf"), QStringLiteral("2"), L("pick-src/old.txt")}, &out), 0);
        QCOMPARE(runCli({QStringLiteral("--shelve"), QStringLiteral("--shelf=4"), L("pick-src/new.txt")}, &out), 0);
        QCOMPARE(runCli({QStringLiteral("--shelves"), QStringLiteral("--counts")}, &out), 0);
        QCOMPARE(out, QStringLiteral("1\t0\n2\t1\n3\t0\n4\t1\n"));
        QCOMPARE(runCli({QStringLiteral("--shelves"), QStringLiteral("2")}, &out), 0);
        QCOMPARE(out.trimmed(), L("pick-src/old.txt"));
        QCOMPARE(runCli({QStringLiteral("--shelves")}, &out), 0);
        QCOMPARE(out, QStringLiteral("2\t%1\n4\t%2\n").arg(L("pick-src/old.txt"), L("pick-src/new.txt")));
        QCOMPARE(runCli({QStringLiteral("--clear-shelves"), QStringLiteral("2")}, &out), 0);
        QCOMPARE(runCli({QStringLiteral("--shelves"), QStringLiteral("--counts")}, &out), 0);
        QCOMPARE(out, QStringLiteral("1\t0\n2\t0\n3\t0\n4\t1\n"));
        QCOMPARE(runCli({QStringLiteral("--clear-shelves")}, &out), 0);
        QCOMPARE(runCli({QStringLiteral("--shelves")}, &out), 0);
        QVERIFY(out.isEmpty());
        QCOMPARE(runCli({QStringLiteral("--clear-shelves"), QStringLiteral("9")}), 2);
        QCOMPARE(runCli({QStringLiteral("--shelves"), QStringLiteral("9")}), 2);
        QCOMPARE(runCli({QStringLiteral("--pick"), QStringLiteral("--shelf"), QStringLiteral("9")}), 2);
    }

    // The picker as other apps' file dialog (tandem-fm --portal): Enter hands
    // back what was chosen; filters, folders only, saving with a name.
    void pickChooser()
    {
        const QString dir = L("chooser");
        QVERIFY(QDir().mkpath(dir + "/sub"));
        writeFile(dir + "/a.png", "1");
        writeFile(dir + "/b.txt", "2");
        const timespec old[2] = {{1000, 0}, {1000, 0}};
        QCOMPARE(utimensat(AT_FDCWD, QFile::encodeName(dir + "/sub").constData(), old, 0), 0);
        const auto rows = [](PickWindow& w) { return w.list()->model()->rowCount(); };
        const auto select = [](PickWindow& w, const QString& path) {
            auto* m = static_cast<PopupModel*>(w.list()->model());
            for (int r = 0; r < m->rowCount(); ++r)
                if (m->item(r)->key == path)
                    w.list()->setCurrentIndex(m->index(r));
        };

        // Opening: the filter's files and the folders; Ctrl+T the next filter.
        PickRequest open;
        open.kind = PickRequest::Kind::Open;
        open.folder = dir;
        open.filters = {{"Images", {"*.PNG"}, {}}, {"All", {"*"}, {}}};
        PickWindow o(open);
        o.show();
        QSignalSpy chosen(&o, &PickWindow::chosen);
        QTRY_COMPARE(rows(o), 2);
        QTest::keyClick(o.edit(), Qt::Key_T, Qt::ControlModifier);
        QTRY_COMPARE(rows(o), 3);
        QCOMPARE(o.filter(), 1);
        QTest::keyClick(o.edit(), Qt::Key_Space);  // one file only: a space is typed
        QCOMPARE(o.edit()->text(), QStringLiteral(" "));
        o.edit()->clear();
        select(o, dir + "/b.txt");
        QTest::keyClick(o.edit(), Qt::Key_Return);
        QCOMPARE(chosen.size(), 1);
        QCOMPARE(chosen[0][0].toStringList(), QStringList{dir + "/b.txt"});

        // Several: Space marks files, not folders; Enter on a folder opens it.
        open.multiple = true;
        open.filters.clear();
        PickWindow m(open);
        m.show();
        QSignalSpy mChosen(&m, &PickWindow::chosen);
        QTRY_COMPARE(rows(m), 3);
        select(m, dir + "/sub");
        QTest::keyClick(m.edit(), Qt::Key_Space);
        QVERIFY(m.marked().isEmpty());
        select(m, dir + "/a.png");
        QTest::keyClick(m.edit(), Qt::Key_Space);
        select(m, dir + "/b.txt");
        QTest::keyClick(m.edit(), Qt::Key_Space);
        QTest::keyClicks(m.edit(), QStringLiteral("x y"));  // while searching, Space types
        QCOMPARE(m.edit()->text(), QStringLiteral("x y"));
        QCOMPARE(m.marked().size(), 2);
        m.edit()->clear();
        QTRY_COMPARE(rows(m), 3);
        select(m, dir + "/sub");
        QTest::keyClick(m.edit(), Qt::Key_Return);
        QCOMPARE(m.folder(), dir + "/sub");
        m.accept();
        QCOMPARE(mChosen.size(), 1);
        QCOMPARE(mChosen[0][0].toStringList(), QStringList({dir + "/a.png", dir + "/b.txt"}));

        // A folder: only folders show; Enter takes the one under the cursor,
        // Ctrl+Enter the one listed.
        PickRequest folder;
        folder.kind = PickRequest::Kind::Folder;
        folder.folder = dir;
        PickWindow f(folder);
        f.show();
        QSignalSpy fChosen(&f, &PickWindow::chosen);
        QTRY_COMPARE(rows(f), 1);
        QTest::keyClick(f.edit(), Qt::Key_Return);
        QCOMPARE(fChosen[0][0].toStringList(), QStringList{dir + "/sub"});
        PickWindow here(folder);
        here.show();
        QSignalSpy hereChosen(&here, &PickWindow::chosen);
        QTRY_COMPARE(rows(here), 1);
        QTest::keyClick(here.edit(), Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(hereChosen[0][0].toStringList(), QStringList{dir});

        // Saving: the name with its stem selected; replacing asks once, inline.
        PickRequest save;
        save.kind = PickRequest::Kind::Save;
        save.folder = dir;
        save.name = QStringLiteral("b.txt");
        PickWindow sv(save);
        sv.show();
        QSignalSpy saved(&sv, &PickWindow::chosen);
        QCOMPARE(sv.nameEdit()->selectedText(), QStringLiteral("b"));
        QTest::keyClicks(sv.nameEdit(), QStringLiteral("my b"));
        QCOMPARE(sv.nameEdit()->text(), QStringLiteral("my b.txt"));
        sv.nameEdit()->setText(QStringLiteral("b.txt"));
        QTest::keyClick(sv.nameEdit(), Qt::Key_Return);
        const auto labels = [&] {
            QStringList out;
            for (QLabel* l : sv.findChildren<QLabel*>())
                if (l->isVisible())
                    out << l->text();
            return out;
        };
        QTRY_VERIFY(labels().contains(QStringLiteral("“b.txt” already exists. Enter again replaces it.")));
        QCOMPARE(saved.size(), 0);
        QTest::keyClick(sv.nameEdit(), Qt::Key_Return);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(saved[0][0].toStringList(), QStringList{dir + "/b.txt"});

        PickWindow sv2(save);
        sv2.show();
        QSignalSpy saved2(&sv2, &PickWindow::chosen);
        sv2.nameEdit()->setText(QStringLiteral("sub"));  // a folder's name opens it
        QTest::keyClick(sv2.nameEdit(), Qt::Key_Return);
        QTRY_COMPARE(sv2.folder(), dir + "/sub");
        sv2.nameEdit()->setText(QStringLiteral("nope/x.txt"));
        QTest::keyClick(sv2.nameEdit(), Qt::Key_Return);
        QTest::qWait(100);
        QCOMPARE(saved2.size(), 0);
        sv2.nameEdit()->setText(QStringLiteral("new.txt"));
        QTest::keyClick(sv2.nameEdit(), Qt::Key_Return);
        QTRY_COMPARE(saved2.size(), 1);
        QCOMPARE(saved2[0][0].toStringList(), QStringList{dir + "/sub/new.txt"});

        // Esc cancels.
        PickWindow c(save);
        c.show();
        QSignalSpy cancelled(&c, &PickWindow::closed);
        QTest::keyClick(c.nameEdit(), Qt::Key_Escape);
        QCOMPARE(cancelled.size(), 1);
    }

    // Picker basics: inline new folder, history and path navigation, live watch,
    // clickable filter/cancel/choose controls, and smooth save navigation.
    void pickBasics()
    {
        auto cleanup = qScopeGuard([] { QSettings().setValue(QStringLiteral("pick/preview"), false); });
        const QString dir = L("pick-basics");
        QVERIFY(QDir().mkpath(dir + "/sub/inner"));
        writeFile(dir + "/one.png", "1");
        writeFile(dir + "/two.txt", "2");
        const auto rows = [](PickWindow& w) { return w.list()->model()->rowCount(); };
        const auto visibleLabels = [](PickWindow& w) {
            QStringList out;
            for (QLabel* l : w.findChildren<QLabel*>())
                if (l->isVisible())
                    out << l->text();
            return out;
        };

        // Places includes Home; F7 on Places says to open a folder first.
        PickWindow p;
        p.show();
        QVERIFY(p.folder().isEmpty());
        QVERIFY(!p.canGoBack());
        QTest::keyClick(p.edit(), Qt::Key_F7);
        QVERIFY(!p.mkdirEdit()->isVisible());
        QVERIFY(visibleLabels(p).contains(QStringLiteral("Open a folder to create a subfolder")));
        bool hasHome = false;
        auto* pm = static_cast<PopupModel*>(p.list()->model());
        for (int r = 0; r < pm->rowCount(); ++r)
            if (pm->item(r)->key == QDir::homePath())
                hasHome = true;
        QVERIFY(hasHome);

        // Navigation: Back/Forward across folders and Places, Alt+Up, Home/Root,
        // Ctrl+L path edit (Esc cancels without closing), breadcrumb clicks, Tab completion.
        QSignalSpy pClosed(&p, &PickWindow::closed);
        p.openFolder(dir);
        QTRY_COMPARE(rows(p), 3);
        QVERIFY(p.canGoBack());
        QVERIFY(!p.canGoForward());
        p.openFolder(dir + "/sub");
        QTRY_COMPARE(p.folder(), dir + "/sub");
        QTest::keyClick(p.edit(), Qt::Key_Left, Qt::AltModifier);
        QCOMPARE(p.folder(), dir);
        QVERIFY(p.canGoForward());
        QTest::keyClick(p.edit(), Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(p.folder(), dir + "/sub");
        QTest::keyClick(p.edit(), Qt::Key_Up, Qt::AltModifier);
        QCOMPARE(p.folder(), dir);

        // Ctrl+L edits the path; Esc leaves edit mode without closing the picker.
        QTest::keyClick(p.edit(), Qt::Key_L, Qt::ControlModifier);
        QVERIFY(p.pathBar()->isEditing());
        auto* pathEdit = p.pathBar()->findChild<QLineEdit*>();
        QVERIFY(pathEdit);
        QTest::keyClick(pathEdit, Qt::Key_Escape);
        QVERIFY(!p.pathBar()->isEditing());
        QCOMPARE(pClosed.size(), 0);
        QTest::keyClick(p.edit(), Qt::Key_L, Qt::ControlModifier);
        pathEdit->setText(dir + "/sub/inner");
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QCOMPARE(p.folder(), dir + "/sub/inner");

        // Clicking a breadcrumb jumps to that ancestor folder.
        QTRY_VERIFY(!p.pathBar()->findChildren<QToolButton*>(QStringLiteral("crumb")).isEmpty());
        QToolButton* targetCrumb = nullptr;
        for (QToolButton* b : p.pathBar()->findChildren<QToolButton*>(QStringLiteral("crumb")))
            if (b->property("path").toString() == dir)
                targetCrumb = b;
        QVERIFY(targetCrumb);
        targetCrumb->click();
        QCOMPARE(p.folder(), dir);

        // Home and Root shortcuts.
        QTest::keyClick(p.edit(), Qt::Key_QuoteLeft, Qt::ControlModifier);
        QCOMPARE(p.folder(), QDir::homePath());
        QTest::keyClick(p.edit(), Qt::Key_Backslash, Qt::ControlModifier);
        QCOMPARE(p.folder(), QStringLiteral("/"));
        p.openFolder(dir);
        QTRY_COMPARE(rows(p), 3);

        // Tab completes a typed path in the search field.
        p.edit()->setText(dir + "/su");
        QTRY_COMPARE(rows(p), 1);
        QTest::keyClick(p.edit(), Qt::Key_Tab);
        QCOMPARE(p.edit()->text(), dir + "/sub/");
        p.edit()->clear();
        QTRY_COMPARE(rows(p), 3);

        // Live DirWatcher: an externally added file shows up automatically.
        writeFile(dir + "/watched.txt", "3");
        QTRY_COMPARE(rows(p), 4);
        QTest::keyClick(p.edit(), Qt::Key_R, Qt::ControlModifier);
        QTRY_COMPARE(rows(p), 4);

        // Inline new folder: F7 opens bar, Esc cancels without closing,
        // Ctrl+Shift+N creates nested folders and opens them, duplicate reports error.
        QTest::keyClick(p.edit(), Qt::Key_F7);
        QVERIFY(p.mkdirEdit()->isVisible());
        QTest::keyClick(p.mkdirEdit(), Qt::Key_Escape);
        QVERIFY(!p.mkdirEdit()->isVisible());
        QCOMPARE(pClosed.size(), 0);
        QTest::keyClick(p.edit(), Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(p.mkdirEdit()->isVisible());
        p.mkdirEdit()->setText(QStringLiteral("sub"));  // already exists
        QTest::keyClick(p.mkdirEdit(), Qt::Key_Return);
        QTRY_VERIFY(visibleLabels(p).contains(QStringLiteral("“sub” already exists")));
        QVERIFY(p.mkdirEdit()->isVisible());
        p.mkdirEdit()->setText(QStringLiteral("fresh/nested"));
        QTest::keyClick(p.mkdirEdit(), Qt::Key_Return);
        QTRY_COMPARE(p.folder(), dir + "/fresh/nested");
        QVERIFY(QFileInfo(dir + "/fresh/nested").isDir());
        QVERIFY(!p.mkdirEdit()->isVisible());

        // Folder mode: clicking Choose picks the currently open folder (not row 0).
        PickRequest folder;
        folder.kind = PickRequest::Kind::Folder;
        folder.folder = dir;
        PickWindow fld(folder);
        fld.show();
        QSignalSpy fldChosen(&fld, &PickWindow::chosen);
        QTRY_VERIFY(rows(fld) >= 2);
        fld.acceptButton()->click();
        QCOMPARE(fldChosen.size(), 1);
        QCOMPARE(fldChosen[0][0].toStringList(), QStringList{dir});

        // Open mode: clickable filter menu switches filters; Cancel button closes.
        PickRequest open;
        open.kind = PickRequest::Kind::Open;
        open.folder = dir;
        open.filters = {{"Images", {"*.png"}, {}}, {"All files", {"*"}, {}}};
        PickWindow op(open);
        op.show();
        QSignalSpy opClosed(&op, &PickWindow::closed);
        QVERIFY(op.filterButton());
        QVERIFY(op.filterButton()->menu());
        QTRY_COMPARE(rows(op), 3);  // sub, fresh, one.png
        op.filterButton()->menu()->actions().at(1)->trigger();
        QCOMPARE(op.filter(), 1);
        QTRY_COMPARE(rows(op), 5);  // sub, fresh, one.png, two.txt, watched.txt
        op.cancelButton()->click();
        QCOMPARE(opClosed.size(), 1);

        // Save mode: Down from name field navigates the list; F7 creates a folder
        // and returns focus to the name field so Enter saves inside it right away;
        // preview does not steal focus from the name field.
        PickRequest save;
        save.kind = PickRequest::Kind::Save;
        save.folder = dir;
        save.name = QStringLiteral("report.txt");
        PickWindow sv(save);
        sv.show();
        QSignalSpy saved(&sv, &PickWindow::chosen);
        QTRY_VERIFY(rows(sv) >= 3);
        sv.setPreview(true);
        sv.nameEdit()->setFocus();
        QTest::qWait(180);
        QVERIFY(sv.nameEdit()->hasFocus());
        QTest::keyClick(sv.nameEdit(), Qt::Key_Down);
        QVERIFY(sv.edit()->hasFocus());
        QTest::keyClick(sv.edit(), Qt::Key_Tab);
        QVERIFY(sv.nameEdit()->hasFocus());
        QTest::keyClick(sv.nameEdit(), Qt::Key_F7);
        QVERIFY(sv.mkdirEdit()->isVisible());
        sv.mkdirEdit()->setText(QStringLiteral("out"));
        QTest::keyClick(sv.mkdirEdit(), Qt::Key_Return);
        QTRY_COMPARE(sv.folder(), dir + "/out");
        QVERIFY(sv.nameEdit()->hasFocus());
        QCOMPARE(sv.nameEdit()->text(), QStringLiteral("report.txt"));
        QTest::keyClick(sv.nameEdit(), Qt::Key_Return);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(saved[0][0].toStringList(), QStringList{dir + "/out/report.txt"});
    }

    void shelves()
    {
        auto cleanup = qScopeGuard([this] {
            for (int n = 1; n <= Shelves::kCount; ++n)
                Shelves::instance().clear(n);
            m_left->setVimKeys(false);
        });
        auto* chords = m_window->findChild<KeyChordPopup*>();
        QVERIFY(chords);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QVERIFY(QDir().mkpath(L("shelf-src")));
        writeFile(L("shelf-src/one.txt"), "1");
        writeFile(L("shelf-src/two.txt"), "2");
        writeFile(L("shelf-src/zz-pic.jpg"), "p");
        m_left->navigate(L("shelf-src"));
        QTRY_COMPARE(leftModel()->path(), L("shelf-src"));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "one.txt");
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        QTest::keyClick(m_left->view(), Qt::Key_Insert);
        // Ctrl+B shows the shelves by number, like the bookmark keys; the digit puts them there.
        QTest::keyClick(m_left->view(), Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(chords->isChoosing());
        QCOMPARE(QApplication::focusWidget(), chords);
        QTest::keyClick(chords, Qt::Key_3);
        QTRY_COMPARE(Shelves::instance().items(3), QStringList({L("shelf-src/one.txt"), L("shelf-src/two.txt")}));
        QVERIFY(leftModel()->markedNames().isEmpty());  // ready for the next ones
        QVERIFY(!chords->isVisible());
        QVERIFY(m_left->view()->hasFocus());
        QTRY_VERIFY(m_window->findChild<QToolButton*>("shelf-3"));

        // Only four shelves: 5 does nothing, Esc closes.
        moveCursorTo(m_left, "zz-pic.jpg");
        QTest::keyClick(m_left->view(), Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_5);
        QVERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_Escape);
        QVERIFY(!chords->isVisible());
        QCOMPARE(Shelves::instance().used(), QList<int>({3}));

        // Modal keys: b opens the same picker, then the shelf's number.
        m_left->setVimKeys(true);
        moveCursorTo(m_left, "zz-pic.jpg");
        QTest::keyClick(m_left->view(), Qt::Key_B);
        QTRY_VERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_1);
        QTRY_COMPARE(Shelves::instance().items(1), QStringList({L("shelf-src/zz-pic.jpg")}));
        m_left->setVimKeys(false);

        // Copy shelf 3 into another folder: Ctrl+Shift+B, then its digit.
        // An empty shelf can't be picked; the picker stays.
        QVERIFY(QDir().mkpath(L("shelved")));
        m_left->navigate(L("shelved"));
        QTRY_COMPARE(leftModel()->path(), L("shelved"));
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_2);
        QVERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_3);
        QVERIFY(!chords->isVisible());
        QVERIFY(m_left->view()->hasFocus());
        QTRY_VERIFY(QFile::exists(L("shelved/one.txt")));
        QTRY_VERIFY(QFile::exists(L("shelved/two.txt")));
        QVERIFY(QFile::exists(L("shelf-src/one.txt")));  // copied, not moved
        QVERIFY(Shelves::instance().items(3).isEmpty());  // like a clipboard: pasted, gone
        QTRY_VERIFY(!m_window->findChild<QToolButton*>("shelf-3"));
        Shelves::instance().add(3, {L("shelf-src/one.txt"), L("shelf-src/two.txt")});
        Shelves::instance().add(1, {});  // shelf 1 stays the one used last

        // Space looks inside: the shelf panel, on the last used shelf (1), with the keys.
        auto* panel = m_window->findChild<ShelfPanel*>();
        QTest::keyClick(m_left->view(), Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_Space);
        QTRY_VERIFY(panel->isVisible());
        QCOMPARE(panel->shelf(), 1);
        QTRY_VERIFY(panel->list()->hasFocus());
        QTest::keyClick(panel->list(), Qt::Key_3);
        QCOMPARE(panel->shelf(), 3);
        QTest::keyClick(panel->list(), Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());

        // Look in it: the chip opens the shelf in the corner, where it stays
        // while the panels have the keys. Files dropped on it go on the
        // shelf; Del takes one off (the file stays); Clear empties it.
        m_window->findChild<QToolButton*>("shelf-3")->click();
        QTRY_VERIFY(panel->isVisible());
        QCOMPARE(panel->list()->count(), 2);
        m_left->view()->setFocus();
        QTest::qWait(50);
        QVERIFY(panel->isVisible());

        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(L("shelf-src/zz-pic.jpg"))});
        QDragEnterEvent enter(QPoint(20, 10), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(panel->list()->viewport(), &enter);
        QDropEvent drop(QPointF(20, 10), Qt::CopyAction | Qt::LinkAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(panel->list()->viewport(), &drop);
        QTRY_COMPARE(Shelves::instance().items(3).size(), 3);
        QTRY_COMPARE(panel->list()->count(), 3);

        panel->list()->setFocus();
        panel->list()->setCurrentRow(0);
        QTest::keyClick(panel->list(), Qt::Key_Delete);
        QTRY_COMPARE(Shelves::instance().items(3), QStringList({L("shelf-src/two.txt"), L("shelf-src/zz-pic.jpg")}));
        QVERIFY(QFile::exists(L("shelf-src/one.txt")));
        panel->findChild<QToolButton*>("shelfClear")->click();
        QTRY_VERIFY(Shelves::instance().items(3).isEmpty());
        QTRY_VERIFY(!panel->isVisible());
        QTRY_VERIFY(!m_window->findChild<QToolButton*>("shelf-3"));

        // Shift with the digit moves; that empties the shelf too.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(chords->isChoosing());
        QTest::keyClick(chords, Qt::Key_1, Qt::ShiftModifier);
        QTRY_VERIFY(QFile::exists(L("shelved/zz-pic.jpg")));
        QTRY_VERIFY(!QFile::exists(L("shelf-src/zz-pic.jpg")));
        QVERIFY(Shelves::instance().items(1).isEmpty());

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void runCommandOnSelection()
    {
        CommandContext ctx;
        ctx.selection = {"/a b/it's.txt", "/c"};
        ctx.current = "/a b/it's.txt";
        ctx.dir = "/a b";
        ctx.otherDir = "/x";
        QCOMPARE(expandCommand("cp %s %D", ctx), QString(R"(cp '/a b/it'\''s.txt' '/c' '/x')"));
        QCOMPARE(expandCommand("echo %n in %d, 100%%", ctx), QString(R"(echo 'it'\''s.txt' in '/a b', 100%)"));
        QCOMPARE(expandCommand("ls", ctx), QString("ls"));

        QVERIFY(QDir().mkpath(L("cmd")));
        QVERIFY(QDir().mkpath(R("cmd-target")));
        writeFile(L("cmd/one file.txt"), "1");
        writeFile(L("cmd/it's.txt"), "2");
        m_left->navigate(L("cmd"));
        m_right->navigate(R("cmd-target"));
        QTRY_COMPARE(leftModel()->path(), L("cmd"));
        QTRY_COMPARE(rightModel()->path(), R("cmd-target"));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        leftModel()->markAll(true);

        QTest::keyClick(m_left->view(), Qt::Key_Semicolon, Qt::ControlModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QTest::keyClicks(QApplication::focusWidget(), "cp %s %D");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(QFile::exists(R("cmd-target/one file.txt")));
        QTRY_VERIFY(QFile::exists(R("cmd-target/it's.txt")));
        QTRY_VERIFY(rightModel()->rowOf("it's.txt") >= 0);  // panels update by themselves
        leftModel()->markAll(false);

        // Output goes to a window.
        m_left->view()->setFocus();
        QTest::keyClick(m_left->view(), Qt::Key_Semicolon, Qt::ControlModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));
        QTest::keyClicks(QApplication::focusWidget(), "echo hello from %d");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QPlainTextEdit* out = nullptr;
        QTRY_VERIFY([&] {
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto* t = w->findChild<QPlainTextEdit*>(); t && w->isVisible() && t->toPlainText().startsWith("hello"))
                    out = t;
            return out != nullptr;
        }());
        QCOMPARE(out->toPlainText().trimmed(), QString("hello from ") + L("cmd"));
        out->window()->close();

        m_left->navigate(L());
        m_right->navigate(R());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void compareAndSync()
    {
        auto at = [](const QString& p, qint64 secs) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::ReadWrite));
            QVERIFY(f.setFileTime(QDateTime::fromSecsSinceEpoch(secs), QFileDevice::FileModificationTime));
        };
        QVERIFY(QDir().mkpath(L("cmp/sub")));
        QVERIFY(QDir().mkpath(R("cmp")));
        writeFile(L("cmp/same.txt"), "same");    writeFile(R("cmp/same.txt"), "same");
        writeFile(L("cmp/newer.txt"), "new!");   writeFile(R("cmp/newer.txt"), "old");
        writeFile(L("cmp/sub/deep.txt"), "deep");
        writeFile(R("cmp/rightonly.txt"), "r");
        at(L("cmp/same.txt"), 4000);  at(R("cmp/same.txt"), 4000);
        at(L("cmp/newer.txt"), 9000); at(R("cmp/newer.txt"), 3000);
        m_left->navigate(L("cmp"));
        m_right->navigate(R("cmp"));
        QTRY_COMPARE(leftModel()->path(), L("cmp"));
        QTRY_COMPARE(rightModel()->path(), R("cmp"));
        QTRY_VERIFY(leftModel()->rowOf("newer.txt") >= 0 && rightModel()->rowOf("rightonly.txt") >= 0);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();

        // Shift+F2 marks what is newer or missing on the other side.
        QTest::keyClick(m_left->view(), Qt::Key_F2, Qt::ShiftModifier);
        QCOMPARE(QSet<QString>(leftModel()->markedSet()), QSet<QString>({"newer.txt", "sub"}));
        QCOMPARE(QSet<QString>(rightModel()->markedSet()), QSet<QString>({"rightonly.txt"}));
        leftModel()->markAll(false);
        rightModel()->markAll(false);

        // Ctrl+Shift+S: the sync dialog.
        QTest::keyClick(m_left->view(), Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
        SyncDialog* dlg = nullptr;
        QTRY_VERIFY((dlg = m_window->findChild<SyncDialog*>()) != nullptr);
        QTRY_VERIFY(!dlg->isComparing());
        SyncModel* m = dlg->model();
        QCOMPARE(m->rowCount(), 3);  // equal files hidden by default
        QCOMPARE(m->action(m->rowOf("newer.txt")), SyncAction::ToRight);
        QCOMPARE(m->action(m->rowOf("sub")), SyncAction::ToRight);
        QCOMPARE(m->action(m->rowOf("rightonly.txt")), SyncAction::ToLeft);

        // Keys change directions: Space leaves "rightonly.txt" alone.
        dlg->view()->setCurrentIndex(m->index(m->rowOf("rightonly.txt"), 0));
        QTest::keyClick(dlg->view(), Qt::Key_Space);
        QCOMPARE(m->action(m->rowOf("rightonly.txt")), SyncAction::None);
        QTest::keyClick(dlg->view(), Qt::Key_Left);
        QCOMPARE(m->action(m->rowOf("rightonly.txt")), SyncAction::ToLeft);
        QTest::keyClick(dlg->view(), Qt::Key_Right);  // impossible: nothing on the left
        QCOMPARE(m->action(m->rowOf("rightonly.txt")), SyncAction::ToLeft);

        QTest::keyClick(dlg->view(), Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(readFile(R("cmp/newer.txt")), QByteArray("new!"));
        QTRY_COMPARE(readFile(R("cmp/sub/deep.txt")), QByteArray("deep"));
        QTRY_COMPARE(readFile(L("cmp/rightonly.txt")), QByteArray("r"));
        // It compares again afterwards: nothing left to do.
        QTRY_VERIFY(!dlg->isComparing() && m->rowCount() == 0);
        QTRY_VERIFY(rightModel()->rowOf("sub") >= 0);

        // Mirror right → left removes what the right side doesn't have.
        writeFile(L("cmp/extra.txt"), "x");
        dlg->setMode(SyncMode::MirrorToLeft);
        dlg->compare();
        QTRY_VERIFY(!dlg->isComparing() && m->rowOf("extra.txt") >= 0);
        QCOMPARE(m->action(m->rowOf("extra.txt")), SyncAction::DeleteLeft);
        answerNextDialog(acceptDialog);
        dlg->synchronize();
        QTRY_VERIFY(!QFile::exists(L("cmp/extra.txt")));
        dlg->setMode(SyncMode::TwoWay);
        dlg->close();

        m_left->navigate(L());
        m_right->navigate(R());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void networkMount()
    {
        if (!Network::available() || QStandardPaths::findExecutable("gvfsd-localtest", {"/usr/lib", "/usr/libexec", "/usr/lib/gvfs"}).isEmpty())
            QSKIP("GVfs localtest backend not available");
        QVERIFY(QDir().mkpath(L("net")));
        writeFile(R("tocopy.txt"), "over gvfs");
        m_right->navigate(R());
        QTRY_VERIFY(rightModel()->rowOf("tocopy.txt") >= 0);

        // What the path bar does with "sftp://…": mount through GVfs, then open.
        m_left->connectTo("localtest://" + L("net"));
        const QString viaGvfs = gvfsDirectory() + "/localtest:" + L("net");
        if (!QTest::qWaitFor([&] { return m_left->path() == viaGvfs; }, 15000))
            QSKIP("localtest mount failed in this session");
        QVERIFY(isRemotePath(m_left->path()));
        QVERIFY(Network::instance().canUnmount(m_left->path()));
        QVERIFY(Network::instance().recentServers().contains("localtest://" + L("net")));
        // The path bar shows a readable root instead of the GVfs folder name.
        auto labelled = [&] {
            for (auto* b : m_left->findChild<PathBar*>()->findChildren<QToolButton*>())
                if (b->isVisibleTo(m_left) && b->text().startsWith(QString::fromUtf8("⇄ localtest")))
                    return true;
            return false;
        };
        QTRY_VERIFY(labelled());

        // Copy into the remote folder with F5 (the normal job engine).
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        moveCursorTo(m_right, "tocopy.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_right->view(), Qt::Key_F5);
        QTRY_COMPARE(readFile(L("net/tocopy.txt")), QByteArray("over gvfs"));
        QTRY_VERIFY(leftModel()->rowOf("tocopy.txt") >= 0);

        // Disconnect: the panel steps out, the mount goes away.
        m_left->disconnectMount(remoteRootOf(m_left->path())->root);
        QTRY_COMPARE(m_left->path(), QDir::homePath());
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(viaGvfs), 10000);
        Network::instance().forgetServer("localtest://" + L("net"));

        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());
    }

    void serverVideoPlaysWithoutDownload()
    {
        if (!QFileInfo::exists("/dev/fuse") || QStandardPaths::findExecutable("fusermount3").isEmpty())
            QSKIP("needs FUSE");
        QTemporaryDir serverDir, runtime;
        const QByteArray oldRuntime = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
        auto restore = qScopeGuard([&] {
            ServerFiles::stop(3000);
            qputenv("XDG_RUNTIME_DIR", oldRuntime);
        });
        writeFile(serverDir.filePath("film.mkv"), QByteArray(4096, 'v'));
        writeFile(serverDir.filePath("notes.html"), "<h1>hi</h1>");
        auto backend = std::make_shared<TestBackend>(serverDir.path());
        backend->randomReads = true;
        registerBackend("test", backend);
        m_right->navigate("test://srv/");
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/"));
        QTRY_VERIFY(rightModel()->rowOf("film.mkv") >= 0);

        QString shown;
        auto viewAndClose = [&](const QString& name) {
            shown.clear();
            m_window->activateWindow();  // the closed viewer had the focus
            QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
            m_right->view()->setFocus();
            moveCursorTo(m_right, name);
            QTest::keyClick(m_right->view(), Qt::Key_F3);
            ViewerWindow* viewer = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT([&] {
                for (QWidget* w : QApplication::topLevelWidgets())
                    if (auto* v = qobject_cast<ViewerWindow*>(w); v && v->isVisible() && !v->currentPath().isEmpty())
                        viewer = v;
                return viewer != nullptr;
            }(), 5000);
            shown = viewer->currentPath();
            viewer->close();
            delete viewer;
        };
        // Media streams from the mount; other files keep the cached copy.
        viewAndClose("film.mkv");
        QVERIFY2(shown.startsWith(runtime.path()), qPrintable(shown));
        viewAndClose("notes.html");
        QCOMPARE(shown, remoteCachePath("test://srv/notes.html"));
        QVERIFY(backend->uiThreadCalls == 0);
        m_right->navigate(L());
        QTRY_COMPARE(rightModel()->path(), L());
    }

    void serverLocation()
    {
        QTemporaryDir serverDir;
        const QString srv = serverDir.path();
        QVERIFY(QDir().mkpath(srv + "/www"));
        writeFile(srv + "/www/index.html", "<h1>hi</h1>");
        writeFile(L("upload.txt"), "to the server");
        auto backend = std::make_shared<TestBackend>(srv);
        registerBackend("test", backend);
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());

        // Typed into the path bar like any folder.
        m_right->focusPathEdit();
        auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(edit);
        edit->setText("test://srv/www/");
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/www"));
        QVERIFY(m_right->isRemote());
        QVERIFY(rightModel()->rowOf("index.html") >= 0);
        auto crumbs = [&] {
            QStringList t;
            for (auto* b : m_right->findChild<PathBar*>()->findChildren<QToolButton*>())
                if (b->isVisibleTo(m_right))
                    t << b->text();
            return t;
        };
        QTRY_VERIFY(crumbs().contains(QString::fromUtf8("⇄ test://srv")));
        QCOMPARE(m_right->tab()->title(), QString("www"));

        // F5 from local to the server panel; the panel updates without inotify.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "upload.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F5);
        QTRY_COMPARE(readFile(srv + "/www/upload.txt"), QByteArray("to the server"));
        QTRY_VERIFY(rightModel()->rowOf("upload.txt") >= 0);

        // F7 and rename on the server.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        answerNextDialog([](QWidget* w) {
            if (auto* d = qobject_cast<QInputDialog*>(w)) {
                d->setTextValue("assets/css");
                d->accept();
            }
        });
        QTest::keyClick(m_right->view(), Qt::Key_F7);
        QTRY_VERIFY(QFileInfo(srv + "/www/assets/css").isDir());
        QTRY_VERIFY(rightModel()->rowOf("assets") >= 0);
        m_right->doRename("upload.txt", "renamed.txt");
        QTRY_VERIFY(QFile::exists(srv + "/www/renamed.txt"));
        QTRY_VERIFY(rightModel()->rowOf("renamed.txt") >= 0);

        // F3: downloaded to the cache, then shown.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        moveCursorTo(m_right, "index.html");
        QTest::keyClick(m_right->view(), Qt::Key_F3);
        ViewerWindow* viewer = nullptr;
        QTRY_VERIFY([&] {
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto* v = qobject_cast<ViewerWindow*>(w); v && v->isVisible())
                    viewer = v;
            return viewer != nullptr;
        }());
        QTRY_COMPARE(viewer->currentPath(), remoteCachePath("test://srv/www/index.html"));
        QCOMPARE(readFile(viewer->currentPath()), QByteArray("<h1>hi</h1>"));
        viewer->close();

        // F4: edit a copy; saving uploads it again.
        const QString editorScript = serverDir.filePath("fake-editor.sh");
        writeFile(editorScript, "#!/bin/sh\nprintf edited > \"$1\"\n");
        QFile::setPermissions(editorScript, QFile::permissions(editorScript) | QFile::ExeOwner);
        QSettings().setValue("tools/editor", editorScript);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        moveCursorTo(m_right, "renamed.txt");
        QTest::keyClick(m_right->view(), Qt::Key_F4);
        QTRY_COMPARE_WITH_TIMEOUT(readFile(srv + "/www/renamed.txt"), QByteArray("edited"), 10000);
        QSettings().remove("tools/editor");

        // F8 on a server: permanent (no trash), says so; Enter alone keeps it.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QString info;
        bool enterKeeps = false;
        answerNextDialog([&](QWidget* w) {
            if (auto* box = qobject_cast<QMessageBox*>(w)) {
                info = box->informativeText();
                // Yes getting the focus doesn't take Enter over.
                QFocusEvent focusIn(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
                QApplication::sendEvent(box->button(QMessageBox::Yes), &focusIn);
                enterKeeps = static_cast<QPushButton*>(box->button(QMessageBox::No))->isDefault()
                             && !static_cast<QPushButton*>(box->button(QMessageBox::Yes))->isDefault();
                box->button(QMessageBox::Yes)->click();
            }
        });
        m_right->view()->setFocus();
        moveCursorTo(m_right, "assets");
        QTest::keyClick(m_right->view(), Qt::Key_F8);
        QTRY_VERIFY(!QFile::exists(srv + "/www/assets"));
        QVERIFY(info.contains("no trash"));
        QVERIFY(enterKeeps);
        QTRY_COMPARE(rightModel()->rowOf("assets"), -1);

        // Up to the server root, which can't go further.
        m_right->goUp();
        QTRY_COMPARE(rightModel()->path(), QString("test://srv/"));
        m_right->goUp();
        QTest::qWait(100);
        QCOMPARE(rightModel()->path(), QString("test://srv/"));

        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
        // A poll can still be reading the mock server after navigation completes.
        QVERIFY(ioPool()->waitForDone(5000));
        registerBackend("test", nullptr);
    }

    // A login asks user and password in one dialog.
    void loginDialog()
    {
        std::optional<QString> answer;
        std::thread asker([&] {
            AuthQuestion q;
            q.kind = AuthQuestion::Kind::Login;
            q.location = QStringLiteral("smb://nas/");
            q.message = QStringLiteral("Log in to nas");
            q.user = QStringLiteral("bob");
            answer = askAuth(q);
        });
        QDialog* dlg = nullptr;
        QTRY_VERIFY([&] {
            for (QWidget* w : QApplication::allWidgets())
                if (w->objectName() == QLatin1String("authDialog") && w->isVisible())
                    dlg = qobject_cast<QDialog*>(w);
            return dlg != nullptr;
        }());
        const QList<QLineEdit*> edits = dlg->findChildren<QLineEdit*>();
        QCOMPARE(edits.size(), 2);
        QCOMPARE(edits[0]->text(), QStringLiteral("bob"));
        QCOMPARE(edits[1]->echoMode(), QLineEdit::Password);
        edits[0]->setText(QStringLiteral(" WORK\\alice "));
        edits[1]->setText(QStringLiteral("se cret"));
        dlg->accept();
        asker.join();
        QCOMPARE(answer, std::optional<QString>(QStringLiteral("WORK\\alice\nse cret")));
    }

    // "Remember in the keyring": offered with a keyring, and reported to the asker.
    void loginDialogRemembers()
    {
        setKeyringHooksForTests({[](const QString&, const QString&, const QString&) { return std::optional<StoredLogin>{}; },
                                 [](const QString&, const QString&, const StoredLogin&) { return true; }});
        std::optional<QString> answer;
        bool remembered = false;
        std::thread asker([&] {
            AuthQuestion q;
            q.kind = AuthQuestion::Kind::Login;
            q.location = QStringLiteral("smb://nas/");
            q.user = QStringLiteral("bob");
            q.offerRemember = true;
            answer = askAuth(q);
            remembered = lastAnswerRemember();
        });
        QDialog* dlg = nullptr;
        QTRY_VERIFY([&] {
            for (QWidget* w : QApplication::allWidgets())
                if (w->objectName() == QLatin1String("authDialog") && w->isVisible())
                    dlg = qobject_cast<QDialog*>(w);
            return dlg != nullptr;
        }());
        auto* box = dlg->findChild<QCheckBox*>();
        QVERIFY(box);
        box->setChecked(true);
        dlg->findChildren<QLineEdit*>().at(1)->setText("pw");
        dlg->accept();
        asker.join();
        QCOMPARE(answer, std::optional<QString>(QStringLiteral("bob\npw")));  // no marker left in it
        QVERIFY(remembered);
        setKeyringHooksForTests({});
    }

    void sftpInPanel()
    {
        if (!hasBackend("sftp"))
            QSKIP("built without libssh");
        SshServer server;
        if (!server.start())
            QSKIP("could not start a test sshd");
        QVERIFY(QDir().mkpath(L("remote/docs")));
        writeFile(L("remote/readme.txt"), "served over sftp");
        writeFile(L("toupload.txt"), "uploaded");
        m_left->navigate(L());
        QTRY_COMPARE(leftModel()->path(), L());

        // Typed address; the unknown host key is asked in a dialog.
        QString question;
        answerNextDialog([&](QWidget* w) {
            question = w->windowTitle();
            for (auto* b : w->findChildren<QPushButton*>())
                if (b->text() == QObject::tr("Trust and connect"))
                    b->click();
        });
        m_right->focusPathEdit();
        auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(edit);
        const QString loc = server.location(L("remote"));
        edit->setText(loc);
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE_WITH_TIMEOUT(rightModel()->path(), loc, 10000);
        QCOMPARE(question, QObject::tr("Unknown server"));
        QVERIFY(m_right->isRemote());
        QVERIFY(rightModel()->rowOf("docs") >= 0);
        QVERIFY(rightModel()->rowOf("readme.txt") >= 0);

        // F5 upload into the sftp panel.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();
        moveCursorTo(m_left, "toupload.txt");
        answerNextDialog(acceptDialog);
        QTest::keyClick(m_left->view(), Qt::Key_F5);
        QTRY_COMPARE(readFile(L("remote/toupload.txt")), QByteArray("uploaded"));
        QTRY_VERIFY(rightModel()->rowOf("toupload.txt") >= 0);

        // The preview of a folder on the server: its contents, then the total.
        writeFile(L("remote/docs/a.txt"), "1234");
        QVERIFY(QDir().mkpath(L("remote/docs/deeper")));
        writeFile(L("remote/docs/deeper/b.txt"), "123456");
        QSettings().setValue("view/previewPosition", "each");
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        QTRY_VERIFY(m_right->isActive());
        moveCursorTo(m_right, "docs");
        QTest::keyClick(m_right->view(), Qt::Key_Q, Qt::ControlModifier);
        ViewerWindow* pv = nullptr;
        QTRY_VERIFY((pv = m_window->findChild<ViewerWindow*>("quickViewRight")) != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(pv->currentPath(), loc + "/docs", 10000);
        QTRY_COMPARE_WITH_TIMEOUT(pv->contentsList()->topLevelItemCount(), 2, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(pv->richInfo().contains("10 B"), 10000);  // 4 + 6 bytes, in one request
        QTest::keyClick(m_right->view(), Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(m_window->findChild<ViewerWindow*>("quickViewRight") == nullptr);
        QSettings().setValue("view/preview", false);

#ifndef Q_OS_MACOS
        // This block requires GNU stat/getfacl on the local test server.
        // Alt+A on the server: its own permissions tools, its users.
        ::chmod(QFile::encodeName(L("remote/readme.txt")).constData(), 0600);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_right->view()->setFocus();
        m_right->refresh();
        QTRY_VERIFY(rightModel()->rowOf("readme.txt") >= 0);
        moveCursorTo(m_right, "readme.txt");
        auto permsChecked = std::make_shared<bool>(false);
        answerNextDialog([permsChecked](QWidget* w) {
            auto* dlg = qobject_cast<PermissionsDialog*>(w);
            QVERIFY(dlg);
            QCOMPARE(dlg->octalEdit()->text(), QString("600"));
            QVERIFY(dlg->addEdit());  // extra people and groups: the server has getfacl
            dlg->bitBox(1, 1)->click();  // group may write
            *permsChecked = true;
            dlg->applyButton()->click();
        });
        QTest::keyClick(m_right->view(), Qt::Key_A, Qt::AltModifier);
        QTRY_VERIFY_WITH_TIMEOUT(*permsChecked, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(readPermissions(L("remote/readme.txt")).mode, 0620u, 10000);

#endif
        // A bare address opens the login's home folder.
        m_right->connectTo(server.location().chopped(1));
        QTRY_COMPARE_WITH_TIMEOUT(rightModel()->path(), server.location(QDir::homePath()), 10000);

        m_right->navigate(R());
        QTRY_COMPARE(rightModel()->path(), R());
    }

    // Ctrl+L path editing: typing previews matching folders asynchronously,
    // Tab completes common prefix or highlighted folder, Down/Up + Enter navigates,
    // dot prefix includes hidden folders, Esc dismisses cleanly.
    void pathBarAutocomplete()
    {
        QTemporaryDir td;
        QVERIFY(td.isValid());
        const QString base = td.path();
        QVERIFY(QDir().mkpath(base + "/proj-alpha/inner"));
        QVERIFY(QDir().mkpath(base + "/proj-beta/nested"));
        QVERIFY(QDir().mkpath(base + "/.private"));
        writeFile(base + "/project-file.txt", "file");

        const QString orig = m_left->path();
        auto restore = qScopeGuard([&] {
            m_left->navigate(orig);
            QTRY_COMPARE(leftModel()->path(), orig);
        });

        m_left->navigate(base);
        QTRY_COMPARE(leftModel()->path(), base);
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_left->view()->setFocus();

        auto* bar = m_left->findChild<PathBar*>();
        auto* edit = bar->findChild<QLineEdit*>();
        QVERIFY(bar && edit);
        auto visiblePopup = [&]() -> QFrame* {
            for (auto* f : m_window->findChildren<QFrame*>("pathComplete"))
                if (f->isVisible())
                    return f;
            return nullptr;
        };

        // Ctrl+L selects the path without opening the popup yet.
        QTest::keyClick(m_left->view(), Qt::Key_L, Qt::ControlModifier);
        QVERIFY(bar->isEditing());
        QVERIFY(!visiblePopup());

        // Typing a prefix lists only matching non-hidden folders (not files, not dot-folders).
        QTest::keyClicks(edit, base + "/pr");
        QFrame* popup = nullptr;
        QTRY_VERIFY((popup = visiblePopup()) != nullptr);
        auto* list = popup->findChild<QListView*>();
        QVERIFY(list && list->model());
        QTRY_COMPARE(list->model()->rowCount(), 2);
        QCOMPARE(list->model()->index(0, 0).data().toString(), QString("proj-alpha"));
        QCOMPARE(list->model()->index(1, 0).data().toString(), QString("proj-beta"));

        // First Tab completes the longest common prefix ("proj-").
        QTest::keyClick(edit, Qt::Key_Tab);
        QCOMPARE(edit->text(), base + "/proj-");
        QCOMPARE(list->model()->rowCount(), 2);

        // Down, Down picks proj-beta; Tab enters it and previews its child folder.
        QTest::keyClick(edit, Qt::Key_Down);
        QCOMPARE(list->currentIndex().row(), 0);
        QTest::keyClick(edit, Qt::Key_Down);
        QCOMPARE(list->currentIndex().row(), 1);
        QTest::keyClick(edit, Qt::Key_Tab);
        QCOMPARE(edit->text(), base + "/proj-beta/");
        QTRY_COMPARE(list->model()->rowCount(), 1);
        QCOMPARE(list->model()->index(0, 0).data().toString(), QString("nested"));

        // Down + Enter navigates to the selected suggestion and closes the popup.
        QTest::keyClick(edit, Qt::Key_Down);
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), base + "/proj-beta/nested");
        QVERIFY(!bar->isEditing());
        QVERIFY(!visiblePopup());

        // A leading dot shows hidden folders; Esc dismisses popup and editing.
        QTest::keyClick(m_left->view(), Qt::Key_L, Qt::ControlModifier);
        QVERIFY(bar->isEditing());
        QTest::keyClicks(edit, base + "/.");
        QTRY_VERIFY((popup = visiblePopup()) != nullptr);
        list = popup->findChild<QListView*>();
        QTRY_COMPARE(list->model()->rowCount(), 1);
        QCOMPARE(list->model()->index(0, 0).data().toString(), QString(".private"));
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(!bar->isEditing());
        QVERIFY(!visiblePopup());

        // Enter without arrow-selecting navigates to the exact typed path even if longer matches exist.
        QVERIFY(QDir().mkpath(base + "/proj"));
        QTest::keyClick(m_left->view(), Qt::Key_L, Qt::ControlModifier);
        QTest::keyClicks(edit, base + "/proj");
        QTRY_VERIFY(visiblePopup() != nullptr);
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(leftModel()->path(), base + "/proj");

        // Relative path completion and clicking a match in the popup.
        m_left->navigate(base);
        QTRY_COMPARE(leftModel()->path(), base);
        QTest::keyClick(m_left->view(), Qt::Key_L, Qt::ControlModifier);
        QTest::keyClicks(edit, "proj-");
        QTRY_VERIFY((popup = visiblePopup()) != nullptr);
        list = popup->findChild<QListView*>();
        QTRY_COMPARE(list->model()->rowCount(), 2);
        const QRect row0 = list->visualRect(list->model()->index(0, 0));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, row0.center());
        QTRY_COMPARE(leftModel()->path(), base + "/proj-alpha");
        QVERIFY(!visiblePopup());

        // Tilde + Tab expands to "~/".
        QTest::keyClick(m_left->view(), Qt::Key_L, Qt::ControlModifier);
        QTest::keyClicks(edit, "~");
        QTest::keyClick(edit, Qt::Key_Tab);
        QCOMPARE(edit->text(), QString("~/"));
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(!bar->isEditing());
    }

    // xdg-desktop-portal starts Tandem's file dialog and waits for it. Qt's portal
    // theme must not wait for the portal in turn: both hung for 25 seconds. At
    // login the portal is still starting, for later dialogs it already runs.
    void portalStartsWhilePortalWaits_data()
    {
        QTest::addColumn<bool>("running");
        QTest::newRow("portal still starting") << false;
        QTest::newRow("portal already running") << true;
    }

    void portalStartsWhilePortalWaits()
    {
        QFETCH(bool, running);
        const QString daemon = QStandardPaths::findExecutable("dbus-daemon");
        const QString send = QStandardPaths::findExecutable("dbus-send");
        if (daemon.isEmpty() || send.isEmpty())
            QSKIP("dbus-daemon and dbus-send are needed");
        const QString testTool = QStandardPaths::findExecutable("dbus-test-tool");
        if (running && testTool.isEmpty())
            QSKIP("dbus-test-tool is needed");
        QTemporaryDir dir;
        // A portal that never gets ready.
        QVERIFY(QDir().mkpath(dir.filePath("data/dbus-1/services")));
        QFile service(dir.filePath("data/dbus-1/services/org.freedesktop.portal.Desktop.service"));
        QVERIFY(service.open(QIODevice::WriteOnly));
        service.write("[D-BUS Service]\nName=org.freedesktop.portal.Desktop\nExec=/bin/sleep 20\n");
        service.close();

        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("XDG_DATA_HOME", dir.filePath("data"));
        env.insert("QT_QPA_PLATFORMTHEME", "xdgdesktopportal");
        QProcess bus;
        bus.setProcessEnvironment(env);
        bus.start(daemon, {"--session", "--nofork", "--print-address"});
        QVERIFY(bus.waitForReadyRead(5000));
        const QString address = QString::fromUtf8(bus.readLine()).trimmed();
        env.insert("DBUS_SESSION_BUS_ADDRESS", address);

        auto hasOwner = [&](const QString& service) {
            QProcess p;
            p.start(send, {"--bus=" + address, "--print-reply=literal", "--dest=org.freedesktop.DBus", "/",
                           "org.freedesktop.DBus.NameHasOwner", "string:" + service});
            return p.waitForFinished(2000) && p.readAllStandardOutput().contains("true");
        };
        QProcess portal;  // takes calls, never answers them
        portal.setProcessEnvironment(env);
        bool portalUp = true;
        if (running) {
            portal.start(testTool, {"black-hole", "--session", "--name=org.freedesktop.portal.Desktop"});
            portalUp = QTest::qWaitFor([&] { return hasOwner("org.freedesktop.portal.Desktop"); }, 5000);
        }

        QProcess tandem;
        tandem.setProcessEnvironment(env);
        tandem.start(QStringLiteral(TANDEM_BIN), {"--config-dir", dir.filePath("config"), "--portal"});
        const bool inTime = QTest::qWaitFor([&] { return hasOwner("org.freedesktop.impl.portal.desktop.tandem"); }, 8000);
        tandem.kill();
        tandem.waitForFinished(2000);
        portal.kill();
        portal.waitForFinished(2000);
        bus.terminate();
        bus.waitForFinished(2000);
        QVERIFY(portalUp);
        QVERIFY(inTime);
    }

    // Settings -> Behaviour -> Other apps: copy the desktop's portals.conf and
    // toggle Tandem as the xdg-desktop-portal FileChooser backend.
    void portalFileChooserSetting()
    {
        if (!portalConfigSupported())
            QSKIP("Linux desktop portal only");

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString configHome = root.filePath("config");
        const QString dataHome = root.filePath("local-share");
        const QString dataDir = root.filePath("usr-share");
        QVERIFY(QDir().mkpath(configHome));
        QVERIFY(QDir().mkpath(dataHome));
        QVERIFY(QDir().mkpath(dataDir + "/xdg-desktop-portal"));

        struct ResetPortalEnv {
            ~ResetPortalEnv() { setPortalTestEnv(nullptr); }
        } resetEnv;

        int restarts = 0;
        bool restartOk = true;
        PortalTestEnv env;
        env.configHome = configHome;
        env.dataHome = dataHome;
        env.dataDirs = {dataDir};
        env.desktops = {"niri"};
        env.restartPortal = [&] {
            ++restarts;
            return restartOk;
        };
        setPortalTestEnv(&env);

        const QString sysNiri = dataDir + "/xdg-desktop-portal/niri-portals.conf";
        const QByteArray niriTemplate =
            "# Desktop defaults\n"
            "[preferred]\n"
            "default=gnome;gtk;\n"
            "org.freedesktop.impl.portal.Access=gtk;\n"
            "org.freedesktop.impl.portal.Secret=gnome-keyring;\n";
        writeFile(sysNiri, niriTemplate);

        // Before tandem.portal / D-Bus service are installed, the checkbox stays disabled.
        {
            const PortalStatus st = readPortalStatus();
            QVERIFY(!st.installed);
            QVERIFY(!st.enabled);
            QCOMPARE(st.templateFile, sysNiri);
            QCOMPARE(st.targetFile, configHome + "/xdg-desktop-portal/niri-portals.conf");

            SettingsDialog dlg(m_window.get());
            dlg.showPage(1);
            auto* box = dlg.findChild<QCheckBox*>("portalFileChooser");
            auto* help = dlg.findChild<QLabel*>("portalHelp");
            QVERIFY(box);
            QVERIFY(help);
            QTRY_VERIFY(help->text().contains("Install Tandem first"));
            QVERIFY(!box->isEnabled());
            QVERIFY(!box->isChecked());
        }

        // Install the portal and D-Bus service files into the fake /usr/share.
        QVERIFY(QDir().mkpath(dataDir + "/xdg-desktop-portal/portals"));
        QVERIFY(QDir().mkpath(dataDir + "/dbus-1/services"));
        writeFile(dataDir + "/xdg-desktop-portal/portals/tandem.portal",
                  "[portal]\nDBusName=org.freedesktop.impl.portal.desktop.tandem\n");
        writeFile(dataDir + "/dbus-1/services/org.freedesktop.impl.portal.desktop.tandem.service",
                  "[D-BUS Service]\nName=org.freedesktop.impl.portal.desktop.tandem\n");

        const QString userNiri = configHome + "/xdg-desktop-portal/niri-portals.conf";

        // Toggle on and off through SettingsDialog: copies niri-portals.conf, then
        // removes the copy when disabling brings it back to the system template.
        {
            SettingsDialog dlg(m_window.get());
            dlg.showPage(1);
            auto* box = dlg.findChild<QCheckBox*>("portalFileChooser");
            auto* help = dlg.findChild<QLabel*>("portalHelp");
            QTRY_VERIFY(box->isEnabled());
            QVERIFY(!box->isChecked());
            QVERIFY(help->text().contains("niri-portals.conf"));

            box->click();
            QTRY_VERIFY(box->isEnabled() && box->isChecked());
            QCOMPARE(restarts, 1);
            QVERIFY(QFileInfo::exists(userNiri));
            const QByteArray enabledText = readFile(userNiri);
            QVERIFY(enabledText.contains("# Desktop defaults\n"));
            QVERIFY(enabledText.contains("default=gnome;gtk;\n"));
            QVERIFY(enabledText.contains("org.freedesktop.impl.portal.Secret=gnome-keyring;\n"));
            QVERIFY(enabledText.contains("org.freedesktop.impl.portal.FileChooser=tandem\n"));
            QVERIFY(help->text().contains("Active in"));

            // Disable: file matches system template again, so the user copy is removed.
            box->click();
            QTRY_VERIFY(box->isEnabled() && !box->isChecked());
            QCOMPARE(restarts, 2);
            QVERIFY(!QFileInfo::exists(userNiri));
            QVERIFY(!readPortalStatus().enabled);
        }

        // Custom user config with an existing FileChooser fallback: prepend tandem on
        // enable, restore the fallback and keep the file on disable.
        const QByteArray customConf =
            "[preferred]\n"
            "default=gnome;gtk;\n"
            "org.freedesktop.impl.portal.ScreenCast=wlr;\n"
            "org.freedesktop.impl.portal.FileChooser=gtk;\n";
        QVERIFY(QDir().mkpath(configHome + "/xdg-desktop-portal"));
        writeFile(userNiri, customConf);
        QVERIFY(!readPortalStatus().enabled);

        const PortalApplyResult customOn = setPortalEnabled(true);
        QVERIFY(customOn.ok);
        QVERIFY(customOn.restarted);
        QVERIFY(readPortalStatus().enabled);
        QVERIFY(readFile(userNiri).contains("org.freedesktop.impl.portal.FileChooser=tandem;gtk;\n"));
        QVERIFY(readFile(userNiri).contains("org.freedesktop.impl.portal.ScreenCast=wlr;\n"));

        const PortalApplyResult customOff = setPortalEnabled(false);
        QVERIFY(customOff.ok);
        QVERIFY(!readPortalStatus().enabled);
        QVERIFY(QFileInfo::exists(userNiri));
        QCOMPARE(readFile(userNiri), customConf);
        QVERIFY(QFile::remove(userNiri));

        // Desktop with no system template: creates a minimal file with default=* and
        // deletes it again on disable.
        env.desktops = {"sway"};
        setPortalTestEnv(&env);
        const QString userSway = configHome + "/xdg-desktop-portal/sway-portals.conf";
        QVERIFY(setPortalEnabled(true).ok);
        QCOMPARE(readFile(userSway),
                 QByteArray("[preferred]\ndefault=*\norg.freedesktop.impl.portal.FileChooser=tandem\n"));
        QVERIFY(readPortalStatus().enabled);
        QVERIFY(setPortalEnabled(false).ok);
        QVERIFY(!QFileInfo::exists(userSway));

        // Multi-desktop XDG_CURRENT_DESKTOP picks the matching template filename.
        writeFile(dataDir + "/xdg-desktop-portal/gnome-portals.conf", "[preferred]\ndefault=gnome;gtk;\n");
        env.desktops = {"ubuntu", "GNOME"};
        setPortalTestEnv(&env);
        const PortalStatus multi = readPortalStatus();
        QCOMPARE(multi.templateFile, dataDir + "/xdg-desktop-portal/gnome-portals.conf");
        QCOMPARE(multi.targetFile, configHome + "/xdg-desktop-portal/gnome-portals.conf");

        // Without systemd restart, SettingsDialog tells the user to restart the portal.
        restartOk = false;
        setPortalTestEnv(&env);
        {
            SettingsDialog dlg(m_window.get());
            dlg.showPage(1);
            auto* box = dlg.findChild<QCheckBox*>("portalFileChooser");
            auto* help = dlg.findChild<QLabel*>("portalHelp");
            QTRY_VERIFY(box->isEnabled());
            box->click();
            QTRY_VERIFY(box->isEnabled() && box->isChecked());
            QVERIFY(help->text().contains("Restart xdg-desktop-portal"));
        }
    }

    void cleanupTestCase()
    {
        // What the tests moved to a trash (/tmp has its own .Trash-<uid>) goes for good.
        QList<TrashItem> ours;
        for (const TrashItem& it : listTrash())
            if (it.originalPath.startsWith(m_tmp.path() + '/'))
                ours << it;
        deleteTrashItems(ours);
        m_window->close();
        m_window.reset();
    }
};

QTEST_MAIN(TestUi)
#include "test_ui.moc"
