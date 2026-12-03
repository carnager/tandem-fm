#include "core/Launch.h"
#include "core/Backend.h"
#include "core/ConfigDir.h"
#include "core/FolderHistory.h"
#include "core/DirWatcher.h"
#include "core/ServerFiles.h"
#include "core/Shelves.h"
#include "core/Util.h"
#include "core/TomlSettings.h"
#include "ui/Activation.h"
#include "ui/AuthDialogs.h"
#include "ui/DialogKeys.h"
#include "ui/Keymap.h"
#include "ui/Network.h"
#include "ui/MainWindow.h"
#include "ui/PickWindow.h"
#include "ui/Portal.h"
#ifdef Q_OS_MACOS
#include "ui/MacAccessory.h"
#endif
#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

namespace {

// tandem-fm --shelve [--shelf N] PATH…: puts files on a shelf without a window,
// for scripts and drop zones. A running Tandem shows them at once.
int runShelve(QStringList args)
{
    int shelf = tandem::Shelves::instance().lastUsed();
    const int at = int(args.indexOf(QStringLiteral("--shelf")));
    if (at >= 0) {
        bool ok = false;
        shelf = args.value(at + 1).toInt(&ok);
        if (!ok || shelf < 1 || shelf > tandem::Shelves::kCount) {
            std::fprintf(stderr, "tandem-fm: --shelf takes 1 to %d\n", tandem::Shelves::kCount);
            return 2;
        }
        args.remove(at, 2);
    }
    QStringList paths;
    for (const QString& a : std::as_const(args)) {
        const QFileInfo fi(a);
        if (!fi.exists() && !fi.isSymLink()) {
            std::fprintf(stderr, "tandem-fm: %s: no such file\n", qPrintable(a));
            continue;
        }
        paths << QDir::cleanPath(fi.absoluteFilePath());
    }
    if (paths.isEmpty()) {
        std::fprintf(stderr, "usage: tandem-fm --shelve [--shelf 1-%d] PATH...\n", tandem::Shelves::kCount);
        return 2;
    }
    const int added = tandem::Shelves::instance().add(shelf, paths);
    std::printf("shelf %d: %d added, %d on it\n", shelf, added, int(tandem::Shelves::instance().items(shelf).size()));
    return 0;
}

// tandem-fm --pick: a small window to drag files from, instead of the panels.
// A folder given starts it there.
int runPick(QApplication& app, const QStringList& paths)
{
    // Its own name, so window rules for Tandem don't apply to it.
    QGuiApplication::setDesktopFileName(QStringLiteral("tandem-fm-pick"));
    QApplication::setQuitOnLastWindowClosed(false);  // it hides while dragging
    tandem::FolderHistory::instance().loadAsync();
    tandem::Keymap::instance().load();
    tandem::PickWindow w;
    if (!paths.isEmpty())
        w.openFolder(QDir::cleanPath(QDir::current().absoluteFilePath(tandem::expandUserPath(paths.first()))));
    QObject::connect(&w, &tandem::PickWindow::closed, &app, &QCoreApplication::quit);
    // Apps may read what was dropped a little later.
    QObject::connect(&w, &tandem::PickWindow::dropped, &app, [&app] {
        QTimer::singleShot(30000, &app, &QCoreApplication::quit);
    });
    // On Linux a copy is gone with its process: stay until something else is
    // copied. macOS keeps it.
    QObject::connect(&w, &tandem::PickWindow::copied, &app, [&app] {
#ifdef Q_OS_MACOS
        QTimer::singleShot(1000, &app, &QCoreApplication::quit);
#else
        QObject::connect(QApplication::clipboard(), &QClipboard::dataChanged, &app, [] {
            if (!QApplication::clipboard()->ownsClipboard())
                QCoreApplication::quit();
        });
#endif
    });
    w.show();
#ifdef Q_OS_MACOS
    tandem::macBecomeAccessory();  // not a second Tandem in the Dock
#endif
    const QString shot = qEnvironmentVariable("TANDEM_SCREENSHOT");
    if (!shot.isEmpty())
        QTimer::singleShot(qEnvironmentVariableIntValue("TANDEM_SCREENSHOT_DELAY") ?: 1200, &w, [&w, shot] {
            w.grab().save(shot);
            QApplication::exit(0);
        });
    return app.exec();
}

}  // namespace

int main(int argc, char** argv)
{
#ifdef Q_OS_MACOS
    // Apps started from Finder don't get Homebrew's folders (fd, rg, ffmpeg).
    QByteArray path = qgetenv("PATH");
    for (const QByteArray& dir : {QByteArray("/opt/homebrew/bin"), QByteArray("/usr/local/bin")})
        if (!path.split(':').contains(dir))
            path += ':' + dir;
    qputenv("PATH", path);
#endif
    QCoreApplication::setApplicationName(QStringLiteral("tandem-fm"));
    QCoreApplication::setOrganizationName(QStringLiteral("tandem-fm"));
    QStringList paths;
    for (int i = 1; i < argc; ++i)
        paths << QString::fromLocal8Bit(argv[i]);
    if (paths.contains(QStringLiteral("--help")) || paths.contains(QStringLiteral("-h"))) {
        std::fputs("Usage: tandem-fm [FOLDER...]\n"
                   "  FOLDER...                    start in these folders\n"
                   "  --pick [FOLDER|FILE]         a small window to drag files from\n"
                   "  --shelve [--shelf N] PATH... put files on a shelf, without a window\n"
                   "  --portal                     the open/save dialog for other apps (started by D-Bus)\n"
                   "  --config-dir DIR             settings in DIR instead of ~/.config/tandem-fm\n",
                   stdout);
        return 0;
    }
    tandem::setupConfigDir(paths);  // before anything reads settings
    const bool pick = paths.removeAll(QStringLiteral("--pick")) > 0;
    const bool portal = paths.removeAll(QStringLiteral("--portal")) > 0;
    const bool shelve = paths.removeAll(QStringLiteral("--shelve")) > 0;
    // Older versions kept everything in one INI file (a plist on macOS).
    QVariantMap oldKeys;
    tandem::migrateOldSettings(tandem::configDir().isEmpty() ? QSettings::NativeFormat : QSettings::IniFormat,
                               QString(), &oldKeys);
    if (shelve)
        return runShelve(paths);

    QApplication app(argc, argv);
    QApplication::setApplicationDisplayName(QStringLiteral("Tandem"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QGuiApplication::setDesktopFileName(QStringLiteral("tandem-fm"));

    // UI language: TANDEM_LANG=de, else View > Language, else the system's.
    QString lang = qEnvironmentVariable("TANDEM_LANG");
    if (lang.isEmpty())
        lang = QSettings().value(QStringLiteral("view/language")).toString();
    const QLocale locale = lang.isEmpty() ? QLocale() : QLocale(lang);
    QTranslator qtTranslator, appTranslator;
    if (qtTranslator.load(locale, QStringLiteral("qtbase"), QStringLiteral("_"),
                          QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QApplication::installTranslator(&qtTranslator);
    if (appTranslator.load(locale, QStringLiteral("tandem-fm"), QStringLiteral("_"), QStringLiteral(":/i18n")))
        QApplication::installTranslator(&appTranslator);

    tandem::applyTheme(app);
#ifdef Q_OS_MACOS
    tandem::installDialogKeys(&app);  // underlined letters on buttons
    // No window icon: on macOS it replaces the app's Dock icon from the bundle.
#else
    QApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("tandem-fm"), QIcon(QStringLiteral(":/icons/tandem-fm.svg"))));
#endif
    if (portal)
        return tandem::runPortal(app);
    if (pick)
        return runPick(app, paths);
    tandem::DirWatcher::instance();  // must be created on the UI thread
    tandem::registerBuiltinBackends();
    tandem::setActivationTokenProvider(tandem::requestActivationToken);  // started apps get the focus (Wayland)
    tandem::installAuthDialogs();
    tandem::Network::instance().recentServers();  // drops passwords older versions stored

    tandem::Keymap::instance().setPendingImport(oldKeys);
    tandem::MainWindow w(paths);
    w.show();

    // Developer hook: TANDEM_SCREENSHOT=/path.png renders the window and quits
    // (handy with QT_QPA_PLATFORM=offscreen for visual checks).
    const QString shot = qEnvironmentVariable("TANDEM_SCREENSHOT");
    if (!shot.isEmpty()) {
        QTimer::singleShot(qEnvironmentVariableIntValue("TANDEM_SCREENSHOT_DELAY") ?: 1200, &w, [&w, shot] {
            w.grab().save(shot);
            QApplication::exit(0);
        });
    }
    const int result = app.exec();
    // A video from a server keeps playing after Tandem's window closed.
    if (tandem::ServerFiles::whenUnused([] { tandem::postToUi([] { QCoreApplication::quit(); }); }))
        app.exec();
    if (!tandem::ServerFiles::stop(3000))
        std::quick_exit(result);
    return result;
}
