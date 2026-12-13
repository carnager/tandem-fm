#pragma once

#include <QString>
#include <QStringList>

#include <functional>

class QApplication;

namespace tandem {

// tandem-fm --portal: the file dialog for other apps, as a backend of
// xdg-desktop-portal (org.freedesktop.impl.portal.FileChooser). D-Bus starts
// it for a request; it quits once no dialog is left. Linux only.
int runPortal(QApplication& app);

// Whether this platform supports configuring xdg-desktop-portal (Linux only).
bool portalConfigSupported();

struct PortalStatus {
    bool installed = false;   // tandem.portal and D-Bus service files found
    bool enabled = false;     // active portals.conf prefers tandem for FileChooser
    QString activeFile;       // file currently governing xdg-desktop-portal (may be empty)
    QString targetFile;       // user file in ~/.config/xdg-desktop-portal/ to edit/create
    QString templateFile;     // system/default file to copy on enable (may be empty)
};

struct PortalApplyResult {
    bool ok = false;
    bool restarted = false;   // xdg-desktop-portal was restarted (false e.g. without systemd)
    QString targetFile;       // user file written or removed
    QString error;            // non-empty on failure
};

// Blocking filesystem / process work: call from ioPool(), never the UI thread.
PortalStatus readPortalStatus();
PortalApplyResult setPortalEnabled(bool enable);

// Test hooks: keep tests off the user's real ~/.config, /usr/share and systemd.
struct PortalTestEnv {
    QString configHome;
    QStringList configDirs;
    QString dataHome;
    QStringList dataDirs;
    QStringList desktops;
    std::function<bool()> restartPortal;
};
void setPortalTestEnv(const PortalTestEnv* env);

}  // namespace tandem
