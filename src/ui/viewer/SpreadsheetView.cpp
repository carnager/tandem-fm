#include "ui/viewer/SpreadsheetView.h"

#include "core/OfficeArchive.h"
#include "core/Spreadsheet.h"
#include "ui/Theme.h"
#include "ui/viewer/Previewers.h"

#include <QHeaderView>
#include <QTabBar>
#include <QTableView>
#include <QVBoxLayout>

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
        if (!sheet || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
            return {};
        return sheet->cells.value({index.row(), index.column()});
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

SpreadsheetView::SpreadsheetView(QWidget* parent)
    : QWidget(parent), model(new Model(this)), grid(new QTableView(this)), tabs(new QTabBar(this))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(grid);
    layout->addWidget(tabs);
    grid->setModel(model);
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
