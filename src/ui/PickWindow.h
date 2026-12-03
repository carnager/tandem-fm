#pragma once

#include "core/Sorting.h"
#include "ui/FuzzyPopup.h"

#include <QKeySequence>
#include <QSet>
#include <QStringList>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMimeData;
class QKeyEvent;
class QTimer;

namespace tandem {

class PickList;
class ViewerWindow;

// What an app asks for when the picker is its file dialog (tandem-fm --portal).
struct PickRequest {
    enum class Kind { Drag, Open, Folder, Save };
    Kind kind = Kind::Drag;
    bool multiple = false;
    QString title;
    QString acceptLabel;
    QString folder;  // where to start; empty: the places (saving: home)
    QString name;    // saving: the name suggested
    struct Filter {
        QString name;
        QStringList globs;      // "*.png"
        QStringList mimeTypes;  // "image/png"
    };
    QList<Filter> filters;  // which files show; folders always do
    int filter = 0;
};

// `tandem-fm --pick`: a small window over whatever you are in, to drag files
// from into it. Starts with the shelves, bookmarks and visited folders; inside
// a folder the newest come first. Steps aside while dragging, as it usually
// covers the window the files are for, and is done once they were dropped.
// A path typed instead of a name (/… or ~…) lists that folder as you type.
// Tandem's keys for the bookmarks, the folder jump, sorting, hidden files
// and the preview work here too. Its size is fixed: tiling compositors let
// such windows float. As a file dialog it hands back what was chosen.
class PickWindow : public QWidget {
    Q_OBJECT
public:
    explicit PickWindow(const PickRequest& request = {});

    void showPlaces();
    void openFolder(const QString& path);
    QString folder() const { return m_folder; }  // empty: the places
    QStringList marked() const { return m_marked; }
    QStringList dragPaths() const;  // the marked ones, else the current row's
    QLineEdit* edit() const { return m_edit; }
    QListView* list() const;
    SortSpec sort() const { return m_sort; }
    ViewerWindow* preview() const { return m_preview; }  // null: none shown
    void setPreview(bool on);
    QLineEdit* nameEdit() const { return m_name; }  // saving only
    int filter() const { return m_filter; }
    void accept();  // the file dialog's button: what is chosen goes back

    // Every drag goes through here (tests replace it). True once dropped.
    std::function<bool(QMimeData*, const QPixmap&)> runDrag;

signals:
    // No more to do, but what was handed out may still be read: the process
    // has to stay for a while.
    void dropped();
    void copied();
    void closed();
    // As a file dialog: these were chosen (saving: the one to write).
    void chosen(const QStringList& paths);

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    void fillPlaces();
    void load(const QString& path, bool hidden);
    void textChanged();
    bool typingPath() const;
    QString typedName() const;  // what's typed after the path's last /
    void setItems(QList<PopupItem> items, const QString& selectPath = {});
    void refilter();
    void toggleMark(int row);
    void enterRow(int row);
    void goUp();
    void openBookmarks();
    void jumpToFolder();
    void sortBy(SortColumn column);
    void toggleHidden();
    void reload();
    void showSort();
    void updatePreview();
    bool commonKey(QKeyEvent* ke);  // Tandem's keys, from either field
    bool chooser() const { return m_request.kind != PickRequest::Kind::Drag; }
    void finish(const QStringList& paths);
    void save();
    void takeName(const QString& name);
    void nextFilter();
    void copy();
    void drag();
    void showMarks();
    bool dragOut(QMimeData* mime, const QPixmap& pixmap);

    PickRequest m_request;
    int m_filter = 0;
    QString m_confirm;  // saving: the file Enter again replaces
    QLineEdit* m_edit;
    QLineEdit* m_name = nullptr;
    QWidget* m_pathRow;
    QLabel* m_path;
    QLabel* m_sortLabel;
    QLabel* m_message;
    QLabel* m_footer;
    PickList* m_list;
    PopupModel* m_model;
    FuzzyPopup* m_popup;  // bookmarks or the folder jump
    // Tandem's own keys for these commands.
    QList<QKeySequence> m_bookmarkKeys, m_jumpKeys, m_hiddenKeys, m_previewKeys, m_detailsKeys;
    QList<std::pair<QKeySequence, SortColumn>> m_sortKeys;
    SortSpec m_sort;
    bool m_hidden = false;
    ViewerWindow* m_preview = nullptr;
    QTimer* m_previewTimer;
    QList<PopupItem> m_items;
    QSet<QString> m_files;  // rows that can't be entered
    QString m_folder;
    QString m_typed;       // the folder listed for a typed path, empty: none
    bool m_typedHidden = false;
    QStringList m_marked;  // in the order they were marked, across folders
    QString m_keep;        // the row to stay on when the list is filled again
    quint64 m_gen = 0;     // drops answers for a place already left
    bool m_done = false;
};

}  // namespace tandem
