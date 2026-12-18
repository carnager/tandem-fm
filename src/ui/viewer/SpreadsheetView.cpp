#include "ui/viewer/SpreadsheetView.h"

#include "core/OfficeArchive.h"
#include "core/Spreadsheet.h"
#include "ui/Theme.h"
#include "ui/viewer/Previewers.h"

#include <QHeaderView>
#include <QPaintEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTableView>
#include <QVBoxLayout>
#include <iterator>

namespace tandem {

RichPreview spreadsheetPreview(const QString& path)
{
    RichPreview result;
    auto book = std::make_shared<Spreadsheet>(readSpreadsheet(OfficeArchive::read(path, OfficeArchive::Preview)));
    if (book->sheets.isEmpty())
        result.error = QObject::tr("Cannot preview this document. It may be damaged, encrypted or too large.");
    else {
        if (book->truncated)
            result.info = QObject::tr("Only part of this workbook is shown.");
        result.spreadsheet = std::move(book);
    }
    return result;
}

class SpreadsheetView::Model : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;
    std::shared_ptr<const Spreadsheet> book;
    const Spreadsheet::Sheet* sheet = nullptr;

    void select(const Spreadsheet::Sheet* next)
    {
        beginResetModel();
        sheet = next;
        endResetModel();
    }

    int rowCount(const QModelIndex& = {}) const override { return sheet ? sheet->rows : 0; }
    int columnCount(const QModelIndex& = {}) const override { return sheet ? sheet->columns : 0; }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!sheet || (role != Qt::DisplayRole && role != Qt::ToolTipRole && role != Qt::UserRole))
            return {};
        const auto it = sheet->cells.constFind({index.row(), index.column()});
        if (it == sheet->cells.cend())
            return {};
        if (role == Qt::UserRole)
            return it->text;
        return it->value;
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Vertical)
            return section + 1;
        QString label;
        for (int i = section + 1; i; i = (i - 1) / 26)
            label.prepend(QChar('A' + (i - 1) % 26));
        return label;
    }
};

namespace {

// The table still owns selection, focus and cell boundaries. Draw text after
// the grid so that empty neighbours don't paint over the end of a label.
class CellDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (index.data(Qt::UserRole).toBool())
            option->text.clear();
    }
};

} // namespace

class SpreadsheetView::Grid : public QTableView {
public:
    Grid(Model* model, QWidget* parent) : QTableView(parent), data(model)
    {
        setModel(model);
        setItemDelegate(new CellDelegate(this));
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QTableView::paintEvent(event);
        const QRect dirty = event->rect();
        const int first = columnAt(dirty.left());
        if (!data->sheet || !data->sheet->baseWidth || first < 0)
            return;
        const auto& cells = data->sheet->cells;
        QPainter painter(viewport());
        painter.setPen(palette().text().color());
        const auto metrics = fontMetrics();
        for (int row = rowAt(dirty.top()); row >= 0 && row < data->sheet->rows; ++row) {
            const int y = rowViewportPosition(row);
            if (y > dirty.bottom())
                break;
            // Include the last occupied cell before the viewport when scrolled.
            auto it = cells.upperBound({row, first});
            if (it != cells.cbegin() && std::prev(it).key().first == row)
                --it;
            for (; it != cells.cend() && it.key().first == row; ++it) {
                const int col = it.key().second;
                const int x = columnViewportPosition(col);
                if (x > dirty.right())
                    break;
                if (!it->text || isColumnHidden(col))
                    continue;
                const auto next = std::next(it);
                const int end = next != cells.cend() && next.key().first == row
                    ? columnViewportPosition(next.key().second) : viewport()->width();
                if (end <= dirty.left())
                    continue;
                const QString label = it->value.left(Spreadsheet::Cell::PreviewLength);
                const int right = qMin(end - 3, x + 3 + metrics.horizontalAdvance(label));
                const QRect area(x + 3, y, right - x - 3, rowHeight(row) - 1);
                if (area.isEmpty())
                    continue;
                // Remove only the crossed grid lines. Empty cells can still be selected.
                for (int i = qMax(first, col); i < data->sheet->columns; ++i) {
                    const int edge = columnViewportPosition(i) + columnWidth(i) - 1;
                    if (edge >= right || edge > dirty.right())
                        break;
                    painter.fillRect(QRect(edge, y, 1, area.height()), palette().base());
                }
                painter.drawText(area, Qt::AlignVCenter | Qt::TextSingleLine, label);
            }
        }
    }

private:
    Model* data;
};

SpreadsheetView::SpreadsheetView(QWidget* parent)
    : QWidget(parent), model(new Model(this)), grid(new Grid(model, this)), tabs(new QTabBar(this))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(grid);
    layout->addWidget(tabs);
    setThemeStyle(grid, QStringLiteral("QTableView { background: @imageBackground; color: @documentText; }"));
    grid->setWordWrap(false);
    grid->setTabKeyNavigation(false);  // Tab reaches the sheet tabs.
    grid->setFrameShape(QFrame::NoFrame);
    grid->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    tabs->setExpanding(false);
    tabs->setElideMode(Qt::ElideRight);
    setFocusProxy(grid);
    connect(tabs, &QTabBar::currentChanged, this, &SpreadsheetView::selectSheet);
}

void SpreadsheetView::selectSheet(int index)
{
    model->select(nullptr);
    model->select(&model->book->sheets[index]);
    auto* header = grid->horizontalHeader();
    const auto& sheet = *model->sheet;
    const auto metrics = grid->fontMetrics();
    int unit = metrics.averageCharWidth();
    int defaultSize = 14 * unit;
    if (sheet.baseWidth) {
        // XLSX widths include padding, except for baseColWidth.
        unit = 1;
        for (auto ch : QStringLiteral("0123456789"))
            unit = qMax(unit, metrics.horizontalAdvance(ch));
        defaultSize = sheet.defaultWidth > 0 ? qRound(sheet.defaultWidth * unit) : sheet.baseWidth * unit + 5;
    }
    header->setMinimumSectionSize(1);
    header->setDefaultSectionSize(qMax(1, defaultSize));
    for (auto [col, size] : sheet.widths.asKeyValueRange()) {
        if (col >= sheet.columns)
            continue;
        if (size == 0)
            header->hideSection(col);
        else
            header->resizeSection(col, qMax(1, qRound(size * unit) + (sheet.baseWidth ? 0 : 12)));
    }
    grid->scrollToTop();
    if (model->sheet->rows)
        grid->setCurrentIndex(model->index(0, 0));
}

void SpreadsheetView::showPreview(std::shared_ptr<const Spreadsheet> book)
{
    const QSignalBlocker blocker(tabs);
    while (tabs->count())
        tabs->removeTab(0);
    model->select(nullptr);
    model->book = std::move(book);
    for (const auto& sheet : model->book->sheets)
        tabs->addTab(QString(sheet.name).replace('&', QStringLiteral("&&")));
    selectSheet(0);
}
} // namespace tandem
