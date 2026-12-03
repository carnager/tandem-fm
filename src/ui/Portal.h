#pragma once

class QApplication;

namespace tandem {

// tandem-fm --portal: the file dialog for other apps, as a backend of
// xdg-desktop-portal (org.freedesktop.impl.portal.FileChooser). D-Bus starts
// it for a request; it quits once no dialog is left. Linux only.
int runPortal(QApplication& app);

}  // namespace tandem
