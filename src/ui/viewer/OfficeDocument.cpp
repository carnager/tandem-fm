#include "ui/viewer/OfficeDocument.h"

#include "ui/Theme.h"

#include <QTextCursor>
#include <QTextDocument>
#include <QTextList>
#include <QTextTable>

namespace tandem {

namespace {

using Cell = OfficeDocument::Cell;

void formatCells(QTextTable* table, const OfficeDocument::Table& grid, qreal scale)
{
    // Word marks each continuation separately. ODT gives the full span on the first cell.
    QHash<int, int> starts;
    auto cells = grid.cells;
    for (int i = 0; i < cells.size(); ++i) {
        Cell& cell = cells[i];
        if (cell.continuation && starts.contains(cell.column)) {
            auto& first = cells[starts.value(cell.column)];
            if (first.row + first.rows == cell.row && first.columns == cell.columns) {
                ++first.rows;
                first.edges[Cell::Bottom] = cell.edges[Cell::Bottom];
            }
        } else if (cell.verticalStart) {
            starts.insert(cell.column, i);
        } else {
            starts.remove(cell.column);
        }
    }

    for (const Cell& cell : std::as_const(cells)) {
        const int row = cell.row, col = cell.column;
        if (row < 0 || col < 0 || row >= grid.rows || col >= grid.columns)
            continue;
        const int rows = qMin(cell.rows, grid.rows - row);
        const int cols = qMin(cell.columns, grid.columns - col);
        auto target = table->cellAt(row, col);
        if (target.row() != row || target.column() != col)
            continue;
        if (rows > 1 || cols > 1) {
            table->mergeCells(row, col, rows, cols);
            target = table->cellAt(row, col);
        }
        auto format = target.format().toTableCellFormat();
        format.setVerticalAlignment(cell.alignment);
        if (cell.fill.isValid())
            format.setBackground(cell.fill);
        const bool outer[] = {row == 0, row + rows == grid.rows, col == 0, col + cols == grid.columns};
        for (int i = 0; i < 4; ++i) {
            const auto& inside = i < 2 ? grid.horizontal : grid.vertical;
            const auto& border = cell.edges[i].width >= 0 ? cell.edges[i] : outer[i] ? grid.defaults.edges[i] : inside;
            const qreal padding = cell.padding[i] >= 0 ? cell.padding[i] : grid.defaults.padding[i];
            if (padding >= 0)
                format.setProperty(QTextFormat::TableCellTopPadding + i, padding * scale);
            if (border.width <= 0)
                continue;
            // Qt groups each of these properties in top, bottom, left, right order.
            format.setProperty(QTextFormat::TableCellTopBorder + i, qMax(1., border.width * scale));
            format.setProperty(QTextFormat::TableCellTopBorderStyle + i, int(border.style));
            format.setProperty(QTextFormat::TableCellTopBorderBrush + i,
                               QBrush(border.color.isValid() ? border.color : theme().dimText));
        }
        target.setFormat(format);
    }
}

void fontFallback(QTextCharFormat& f)
{
    // Keep the requested face first. Qt picks the next installed family.
    static const QHash<QString, QString> substitutes = {
        {QStringLiteral("Calibri"), QStringLiteral("Carlito")},
        {QStringLiteral("Cambria"), QStringLiteral("Caladea")},
        {QStringLiteral("Arial"), QStringLiteral("Liberation Sans")},
        {QStringLiteral("Times New Roman"), QStringLiteral("Liberation Serif")},
        {QStringLiteral("Courier New"), QStringLiteral("Liberation Mono")},
    };
    QStringList families = f.property(QTextFormat::FontFamilies).toStringList();
    if (families.size() == 1 && substitutes.contains(families.first())) {
        families.append(substitutes.value(families.first()));
        f.setFontFamilies(families);
    }
}

}  // namespace

bool OfficeDocument::externalLink(const QUrl& url)
{
    if (!url.isValid())
        return false;
    const auto scheme = url.scheme();
    return ((scheme == u"https" || scheme == u"http") && !url.host().isEmpty()) ||
           (scheme == u"mailto" && !url.path().isEmpty());
}

void OfficeDocument::render(QTextDocument* document, qreal dpi, qreal zoom, bool embedded) const
{
    const qreal scale = dpi / 72 * zoom;
    document->setLayoutEnabled(false);
    document->clear();
    document->setDocumentMargin(embedded ? 12 : 0);
    auto* root = document->rootFrame();
    QTextFrameFormat frame = root->frameFormat();
    if (!embedded) {
        frame.setLeftMargin(margins.left() * scale);
        frame.setRightMargin(margins.right() * scale);
        frame.setTopMargin(margins.top() * scale);
        frame.setBottomMargin(margins.bottom() * scale);
    }
    root->setFrameFormat(frame);

    QTextCursor cursor(document);
    cursor.beginEditBlock();
    QTextTable* table = nullptr;
    struct List {
        QString id;
        QTextList* items = nullptr;
    };
    QVector<List> lists;
    document->setIndentWidth((embedded ? 14 : 22) * scale);
    const Paragraph* previous = nullptr;
    for (const Paragraph& p : paragraphs) {
        bool newBlock = previous;
        if (!previous || p.table != previous->table) {
            if (table) {
                cursor = table->lastCursorPosition();
                cursor.movePosition(QTextCursor::NextBlock);
                table = nullptr;
                newBlock = false;
            }
            if (p.table >= 0) {
                const Table& grid = tables.at(p.table);
                QTextTableFormat format;
                format.setWidth(QTextLength(QTextLength::PercentageLength, 99.5));  // Allow for rounded cell widths.
                format.setCellPadding(3 * scale);
                format.setCellSpacing(0);
                format.setBorder(0);
                format.setBorderCollapse(true);
                if (grid.widths.size() == grid.columns) {
                    qreal total = 0;
                    for (qreal width : grid.widths)
                        total += width;
                    QList<QTextLength> widths;
                    for (qreal width : grid.widths)
                        widths.append(QTextLength(QTextLength::PercentageLength, 100 * width / total));
                    format.setColumnWidthConstraints(widths);
                }
                table = cursor.insertTable(grid.rows, grid.columns, format);
                formatCells(table, grid, scale);
            }
        }
        if (table && (!previous || previous->table != p.table || previous->row != p.row || previous->column != p.column)) {
            const auto cell = table->cellAt(p.row, p.column);
            if (cell.row() != p.row || cell.column() != p.column)
                continue;
            cursor = cell.firstCursorPosition();
            newBlock = false;
        }
        QTextBlockFormat block = p.format;
        const qreal indent = embedded ? qMin(scale, 0.5) : scale;
        auto tabs = block.tabPositions();
        for (auto& tab : tabs)
            tab.position *= indent;
        block.setTabPositions(tabs);
        block.setLeftMargin(block.leftMargin() * indent);
        block.setRightMargin(block.rightMargin() * indent);
        block.setTextIndent(block.textIndent() * indent);
        block.setTopMargin(block.topMargin() * scale);
        block.setBottomMargin(block.bottomMargin() * scale);
        if (previous && !table && (block.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore) ||
                                   previous->format.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysAfter))) {
            block.setPageBreakPolicy(block.pageBreakPolicy() | QTextFormat::PageBreak_AlwaysBefore);
            block.setTopMargin(qMax(block.topMargin(), embedded ? 24. : 48 * scale));
        }
        const QBrush fill = table ? table->cellAt(p.row, p.column).format().background() : QBrush();
        const QColor paper = fill.style() == Qt::NoBrush ? theme().imageBackground : fill.color();
        if (block.lineHeightType() == QTextBlockFormat::FixedHeight)
            block.setLineHeight(block.lineHeight() * scale, embedded ? QTextBlockFormat::MinimumHeight
                                                                     : QTextBlockFormat::FixedHeight);
        auto font = [&](QTextCharFormat f) {
            fontFallback(f);
            const int heading = block.headingLevel();
            qreal points = f.fontPointSize();
            if (points <= 0)
                points = heading ? qMax(12, 24 - 2 * heading) : 11;
            if (heading && !f.hasProperty(QTextFormat::FontWeight))
                f.setFontWeight(QFont::Bold);
            if (f.hasProperty(BaselinePoints))
                f.setBaselineOffset(qBound(-100., 100 * f.doubleProperty(BaselinePoints) / points, 100.));
            f.setFontPointSize(embedded ? qBound(9., points, 24.) : points * zoom);
            const auto background = f.background().style() == Qt::NoBrush ? paper : f.background().color();
            const auto contrast = [&](QColor color) { return qAbs(qGray(color.rgb()) - qGray(background.rgb())); };
            if (f.isAnchor() && !f.anchorHref().isEmpty()) {
                f.setFontUnderline(true);
                if (contrast(theme().accent) >= 70)
                    f.setForeground(theme().accent);
            }
            if (f.hasProperty(QTextFormat::ForegroundBrush) && contrast(f.foreground().color()) < 70)
                f.clearForeground();
            if (background != theme().imageBackground && !f.hasProperty(QTextFormat::ForegroundBrush))
                f.setForeground(contrast(theme().text) >= contrast(theme().base) ? theme().text : theme().base);
            return f;
        };
        if (newBlock)
            cursor.insertBlock(block, font(p.font));
        else {
            cursor.setBlockFormat(block);
            // The first block in a table cell also carries its column span.
            cursor.mergeBlockCharFormat(font(p.font));
        }
        if (p.list.isEmpty()) {
            lists.clear();
        } else {
            lists.resize(p.numbering.indent());
            auto& current = lists.last();
            if (newBlock && current.items && current.id == p.list && !p.numbering.boolProperty(RestartList))
                current.items->add(cursor.block());
            else
                current = {p.list, cursor.createList(p.numbering)};
        }
        for (const Run& run : p.runs) {
            if (run.image.isEmpty()) {
                cursor.insertText(run.text, font(run.format));
            } else {
                QTextImageFormat image;
                image.setName(run.image);
                if (run.imageWidth > 0)
                    image.setWidth(run.imageWidth * scale);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                image.setMaximumWidth(QTextLength(QTextLength::PercentageLength, 100));
#endif
                cursor.insertImage(image);
            }
        }
        previous = &p;
    }
    cursor.endEditBlock();
    document->setLayoutEnabled(true);
}

}  // namespace tandem
