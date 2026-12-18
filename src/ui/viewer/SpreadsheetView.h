#pragma once

#include <QWidget>
#include <memory>

class QTabBar;
class QTableView;

namespace tandem {
struct RichPreview;
struct Spreadsheet;

RichPreview spreadsheetPreview(const QString& path);

class SpreadsheetView : public QWidget {
public:
    explicit SpreadsheetView(QWidget* parent);
    void showPreview(std::shared_ptr<const Spreadsheet> book);

private:
    class Grid;
    class Model;
    Model* model;
    QTableView* grid;
    QTabBar* tabs;
    void selectSheet(int index);
};
} // namespace tandem
