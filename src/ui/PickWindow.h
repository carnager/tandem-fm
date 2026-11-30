#pragma once

#include "ui/FuzzyPopup.h"

#include <QSet>
#include <QStringList>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMimeData;

namespace tandem {

class PickList;

// `tandem-fm --pick`: a small window over whatever you are in, to drag files
// from into it. Starts with the shelves, bookmarks and visited folders; inside
// a folder the newest come first. Steps aside while dragging, as it usually
// covers the window the files are for, and is done once they were dropped.
// Its size is fixed: tiling compositors let such windows float.
class PickWindow : public QWidget {
    Q_OBJECT
public:
    PickWindow();

    void showPlaces();
    void openFolder(const QString& path);
    QString folder() const { return m_folder; }  // empty: the places
    QStringList marked() const { return m_marked; }
    QStringList dragPaths() const;  // the marked ones, else the current row's
    QLineEdit* edit() const { return m_edit; }
    QListView* list() const;

    // Every drag goes through here (tests replace it). True once dropped.
    std::function<bool(QMimeData*, const QPixmap&)> runDrag;

signals:
    // No more to do, but what was handed out may still be read: the process
    // has to stay for a while.
    void dropped();
    void copied();
    void closed();

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    void fillPlaces();
    void setItems(QList<PopupItem> items, const QString& selectPath = {});
    void refilter();
    void toggleMark(int row);
    void enterRow(int row);
    void goUp();
    void copy();
    void drag();
    void showMarks();
    bool dragOut(QMimeData* mime, const QPixmap& pixmap);

    QLineEdit* m_edit;
    QLabel* m_path;
    QLabel* m_message;
    QLabel* m_footer;
    PickList* m_list;
    PopupModel* m_model;
    QList<PopupItem> m_items;
    QSet<QString> m_files;  // rows that can't be entered
    QString m_folder;
    QStringList m_marked;  // in the order they were marked, across folders
    QString m_keep;        // the row to stay on when the list is filled again
    quint64 m_gen = 0;     // drops answers for a place already left
    bool m_done = false;
};

}  // namespace tandem
