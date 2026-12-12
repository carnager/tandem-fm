#pragma once

#include "core/Servers.h"

#include <QDialog>
#include <QStringList>

#include <functional>

class QButtonGroup;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QWidget;

namespace tandem {

class BookmarksEditor;

// Locations: bookmarks and saved servers, one tab each. Saved servers (servers.toml): add, edit, remove, import from ~/.ssh/config.
// Nothing is written until Save; passwords then go to the keyring.
class ServersDialog : public QDialog {
    Q_OBJECT
public:
    // uri: show that saved server, or start a new one made from the address.
    explicit ServersDialog(QWidget* parent, const QString& uri = {});

    // Connect (saves first) calls this with the server's address.
    std::function<void(const QString& uri)> onConnect;

    QListWidget* list() const { return m_list; }
    BookmarksEditor* bookmarks() const { return m_bookmarks; }
    void showBookmarks(bool on);  // the Bookmarks tab, or Servers
    QList<SavedServer> servers() const { return m_servers; }
    // Hosts offered by "Import from SSH config" (tests point it elsewhere).
    QString sshConfigPath;

    bool save();
    void importFromSsh();

private:
    void addServer(const SavedServer& s);
    void removeCurrent();
    void showServer(int row);
    void formChanged();
    void updateRow(int row);
    void connectCurrent();
    void updateHeading();
    void fillJumpHosts(int row);

    QList<SavedServer> m_servers;
    QStringList m_passwords;  // per row: typed, stored in the keyring on Save
    bool m_loading = false;
    QListWidget* m_list;
    QWidget* m_form;
    QFormLayout* m_fields;
    QLabel* m_error;
    QLineEdit* m_name;
    QButtonGroup* m_type;
    QLineEdit* m_host;
    QLineEdit* m_port;
    QLineEdit* m_user;
    QLineEdit* m_domain;
    QLineEdit* m_keyFile;
    QWidget* m_keyRow;
    QLineEdit* m_password;
    QLineEdit* m_folder;
    QWidget* m_routeLabel;
    QComboBox* m_jump;
    QLineEdit* m_jumpAddress;
    QWidget* m_directRow;
    QLineEdit* m_directIn;
    QPushButton* m_useNetwork;
    QLabel* m_address;
    QLabel* m_heading;
    QLabel* m_empty;
    QPushButton* m_remove;
    QPushButton* m_connect;
    QPushButton* m_save;
    QLabel* m_where;
    QStackedWidget* m_pages;
    QList<QToolButton*> m_tabs;
    BookmarksEditor* m_bookmarks;
    QSplitter* m_split;  // the server list beside its form
    bool m_serversBroken = false;  // servers.toml can't be read: never overwritten
};

}  // namespace tandem
