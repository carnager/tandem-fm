#include "core/Spreadsheet.h"
#include "core/OfficeArchive.h"

#include <QBitArray>
#include <QDate>
#include <QDir>
#include <QXmlStreamReader>
#include <iterator>
#include <utility>

namespace tandem {
namespace {

using namespace Qt::StringLiterals;

QString attr(const QXmlStreamReader& x, QStringView name)
{
    for (const auto& a : x.attributes())
        if (a.name() == name)
            return a.value().left(4096).toString();
    return {};
}

QString formatted(QString value, int format, bool epoch1904)
{
    bool ok;
    const double n = value.toDouble(&ok);
    if (!ok || !qIsFinite(n))
        return value;
    switch (format) {
    case 2:
    case 4:
        return QString::number(n, 'f', 2);
    case 9:
    case 10:
        return QString::number(n * 100, 'f', format == 9 ? 0 : 2) + '%';
    default:
        break;
    }
    if (format < 14 || format > 22 || n < 0 || n > 3000000)
        return value;
    const auto date = (epoch1904 ? QDate(1904, 1, 1) : QDate(1899, 12, n < 60 ? 31 : 30)).addDays(int(n));
    const auto time = QTime(0, 0).addSecs(qRound((n - int(n)) * 86400)).toString(Qt::ISODate);
    if (format == 22)
        return date.toString(Qt::ISODate) + ' ' + time;
    return format < 18 ? date.toString(Qt::ISODate) : time;
}

struct Reader {
    const OfficeArchive& doc;
    const std::atomic<bool>* cancel = nullptr;
    QString query;
    Qt::CaseSensitivity cs = Qt::CaseSensitive;
    bool found = false;
    Spreadsheet book;
    int cellsLeft = 100000;
    int charsLeft = 4000000;
    int widthsLeft = 16384;
    QStringList strings;
    QBitArray searched;
    QVector<int> formats;
    bool epoch1904 = false;

    explicit Reader(const OfficeArchive& archive) : doc(archive) {}

    template <class F> bool scan(const QString& part, F visit)
    {
        QXmlStreamReader x(doc.parts.value(part));
        int depth = 0;
        while (!x.atEnd()) {
            if (found || (cancel && cancel->load()))
                return false;
            x.readNext();
            if (x.isDTD() || (x.isStartElement() && ++depth > 64))
                return false;
            if (x.isEndElement())
                --depth;
            visit(x, x.name());
        }
        return !x.hasError();
    }

    void cell(int row, int col, const QString& value, int rows = 1, int cols = 1, bool text = false)
    {
        if (value.isEmpty())
            return;
        if (!query.isEmpty()) {
            found = value.contains(query, cs);
            return;
        }
        auto& sheet = book.sheets.last();
        for (int i = 0; i < rows; ++i) {
            for (int j = 0; j < cols; ++j) {
                if (row + i >= 1048576 || col + j >= 16384 || cellsLeft <= 0 || charsLeft < value.size()) {
                    book.truncated = true;
                    return;
                }
                --cellsLeft;
                charsLeft -= value.size();
                sheet.cells.insert({row + i, col + j}, Spreadsheet::Cell{value, text});
                sheet.rows = qMax(sheet.rows, row + i + 1);
                sheet.columns = qMax(sheet.columns, col + j + 1);
            }
        }
    }

    void width(int col, int count, double size)
    {
        if (!qIsFinite(size) || size < 0 || !query.isEmpty())
            return;
        for (int i = 0; i < count && widthsLeft > 0 && col + i < 16384; ++i, --widthsLeft)
            book.sheets.last().widths.insert(col + i, qMin(size, 255.));
    }

    bool worksheet(const QString& name)
    {
        int row = -1, col = -1, style = 0;
        QString type, value;
        bool reading = false, inCell = false;
        struct Range {
            int first, last;
            double size;
        };
        QVector<Range> ranges;
        const bool ok = scan(name, [&](const QXmlStreamReader& x, QStringView n) {
            if (x.isStartElement()) {
                if (n == u"sheetFormatPr") {
                    auto& sheet = book.sheets.last();
                    const int base = attr(x, u"baseColWidth").toInt();
                    if (base > 0)
                        sheet.baseWidth = qMin(base, 255);
                    const double size = attr(x, u"defaultColWidth").toDouble();
                    if (size > 0 && qIsFinite(size))
                        sheet.defaultWidth = qMin(size, 255.);
                } else if (n == u"col") {
                    const int first = attr(x, u"min").toInt();
                    const int last = qMin(16384, attr(x, u"max").toInt());
                    if (first < 1 || first > last)
                        return;
                    const auto hidden = attr(x, u"hidden");
                    bool valid;
                    double size = attr(x, u"width").toDouble(&valid);
                    if (hidden == u"1" || hidden == u"true") {
                        size = 0;
                        valid = true;
                    }
                    if (valid && query.isEmpty() && ranges.size() < 16384)
                        ranges.append({first - 1, last, size});
                } else if (n == u"row") {
                    const int r = attr(x, u"r").toInt();
                    row = r > 0 ? qMin(r - 1, 1048576) : qMin(row + 1, 1048576);
                    col = -1;
                } else if (n == u"c") {
                    inCell = true;
                    int index = 0;
                    for (auto ch : attr(x, u"r").toUpper()) {
                        if (ch < 'A' || ch > 'Z' || index > 16384)
                            break;
                        index = index * 26 + ch.unicode() - 'A' + 1;
                    }
                    col = index ? index - 1 : col + 1;
                    type = attr(x, u"t");
                    style = attr(x, u"s").toInt();
                    value.clear();
                } else if (inCell && (n == u"v" || n == u"t"))
                    reading = true;
            } else if (x.isCharacters() && reading) {
                value += x.text();
            } else if (x.isEndElement()) {
                if (n == u"v" || n == u"t")
                    reading = false;
                if (n != u"c" || row < 0)
                    return;
                inCell = false;
                if (type == u"s") {
                    bool ok;
                    const int id = value.toInt(&ok);
                    if (!ok || id < 0 || id >= strings.size())
                        return;
                    // Repeated references must not rescan a long string for every cell.
                    if (!query.isEmpty()) {
                        if (searched.testBit(id))
                            return;
                        searched.setBit(id);
                    }
                    value = strings[id];
                } else if (type == u"b" && !value.isEmpty())
                    value = value == u"1" ? u"TRUE"_s : u"FALSE"_s;
                else if (type.isEmpty() || type == u"n")
                    value = formatted(value, formats.value(style), epoch1904);
                cell(row, col, value, 1, 1, type == u"s" || type == u"inlineStr" || type == u"str");
            }
        });
        if (!ok || !query.isEmpty())
            return ok;

        // A single width range can cover the entire unused tail of a sheet.
        // Expand only the columns we show, including room for trailing text.
        auto& sheet = book.sheets.last();
        constexpr int extraColumns = 256;
        widthsLeft = 16384;
        for (const auto& range : ranges)
            width(range.first, qMin(range.last, sheet.columns + extraColumns) - range.first, range.size);

        if (sheet.defaultWidth == 0) {
            // Keep dates and ordinary labels readable when the writer left widths unset.
            // Estimate on the worker so opening a sheet never measures every cell in Qt.
            const auto saved = sheet.widths;
            for (auto [position, entry] : std::as_const(sheet.cells).asKeyValueRange()) {
                const int column = position.second;
                if (saved.contains(column))
                    continue;
                const double needed = qMin<qsizetype>(40, entry.value.size() + 1);
                if (needed > sheet.baseWidth && needed > sheet.widths.value(column))
                    sheet.widths.insert(column, needed);
            }
        }

        const double fallback = sheet.defaultWidth > 0 ? sheet.defaultWidth : sheet.baseWidth;

        for (auto it = sheet.cells.cbegin(); it != sheet.cells.cend(); ++it) {
            if (!it->text)
                continue;
            const auto next = std::next(it);
            if (next != sheet.cells.cend() && next.key().first == it.key().first)
                continue;
            int column = it.key().second;
            if (sheet.widths.value(column, fallback) == 0)
                continue;
            const int limit = qMin(16384, column + extraColumns);
            double remaining = qMin(Spreadsheet::Cell::PreviewLength, it->value.size()) + 1;
            while (remaining > 0 && column < limit)
                remaining -= sheet.widths.value(column++, fallback);
            sheet.columns = qMax(sheet.columns, column);
        }
        return true;
    }

    bool xlsx()
    {
        QHash<QString, QString> targets;
        if (!scan(doc.relationships(), [&](const QXmlStreamReader& x, QStringView n) {
                if (x.isStartElement() && n == u"Relationship" && attr(x, u"TargetMode") != u"External") {
                    const auto t = attr(x, u"Target");
                    targets.insert(attr(x, u"Id"), QDir::cleanPath(t.startsWith('/') ? t.mid(1) : doc.folder() + t));
                }
            }))
            return false;
        bool text = false;
        scan(doc.folder() + u"sharedStrings.xml", [&](const QXmlStreamReader& x, QStringView n) {
            if (x.isStartElement() && n == u"si")
                strings.append(QString());
            if (n == u"t")
                text = x.isStartElement();
            if (text && x.isCharacters() && !strings.isEmpty())
                strings.last() += x.text();
        });
        if (!query.isEmpty())
            searched.resize(strings.size());
        QHash<int, int> customFormats;
        bool xf = false;
        scan(doc.folder() + u"styles.xml", [&](const QXmlStreamReader& x, QStringView n) {
            if (n == u"cellXfs")
                xf = x.isStartElement();
            if (!x.isStartElement() || (n != u"numFmt" && n != u"xf"))
                return;
            const int id = attr(x, u"numFmtId").toInt();
            if (n == u"numFmt") {
                // Many writers give even plain dates a custom format id.
                const auto code = attr(x, u"formatCode").toLower();
                if (code.contains('y') && code.contains('d') && !code.contains('"'))
                    customFormats.insert(id, code.contains('h') ? 22 : 14);
            } else if (xf) {
                formats.append(customFormats.value(id, id));
            }
        });
        QStringList parts, names;
        if (!scan(doc.name, [&](const QXmlStreamReader& x, QStringView n) {
                if (!x.isStartElement())
                    return;
                if (n == u"workbookPr")
                    epoch1904 = attr(x, u"date1904") == u"1" || attr(x, u"date1904") == u"true";
                if (n == u"sheet") {
                    const auto part = targets.value(attr(x, u"id"));
                    if (!doc.parts.contains(part) || parts.size() >= 256 || parts.contains(part)) {
                        book.truncated = true;
                        return;
                    }
                    parts.append(part);
                    names.append(attr(x, u"name"));
                }
            }))
            return false;
        for (int i = 0; i < parts.size(); ++i) {
            auto& sheet = book.sheets.emplaceBack();
            sheet.name = names[i];
            sheet.baseWidth = 8;
            if (!worksheet(parts[i]))
                return false;
        }
        return true;
    }

    bool ods()
    {
        int row = 0, col = 0, rows = 1, cols = 1, column = 0;
        bool table = false, inCell = false, paragraph = false;
        QString value, fallback, style;
        QHash<QString, int> widths;
        return scan(doc.name, [&](const QXmlStreamReader& x, QStringView n) {
            if (x.isStartElement()) {
                if (n == u"style")
                    style = attr(x, u"name");
                if (n == u"table-column-properties") {
                    auto w = attr(x, u"column-width");
                    double factor = w.endsWith(u"cm") ? 4.7 : w.endsWith(u"mm") ? .47 : w.endsWith(u"in") ? 12 : .16;
                    widths.insert(style,
                                  qRound(qBound(0., w.chopped(qMin(2, int(w.size()))).toDouble() * factor, 80.)));
                }
                if (n == u"table") {
                    table = book.sheets.size() < 256;
                    if (!table) {
                        book.truncated = true;
                        return;
                    }
                    book.sheets.emplaceBack().name = attr(x, u"name");
                    row = column = 0;
                }
                if (!table)
                    return;
                if (n == u"table-column") {
                    int count = qBound(1, attr(x, u"number-columns-repeated").toInt(), 16384);
                    const int size = widths.value(attr(x, u"style-name"));
                    if (size > 0)
                        width(column, count, qMax(3, size));
                    column = qMin(16384, column + count);
                } else if (n == u"table-row") {
                    col = 0;
                    rows = qBound(1, attr(x, u"number-rows-repeated").toInt(), 1048576);
                } else if (n == u"table-cell" || n == u"covered-table-cell") {
                    inCell = true;
                    cols = qBound(1, attr(x, u"number-columns-repeated").toInt(), 16384);
                    value.clear();
                    fallback = attr(x, u"value");
                    for (auto key : {u"string-value", u"date-value", u"time-value", u"boolean-value"})
                        if (fallback.isEmpty())
                            fallback = attr(x, key);
                } else if (inCell && n == u"p") {
                    paragraph = true;
                    if (!value.isEmpty())
                        value += '\n';
                } else if (paragraph && n == u"s")
                    value += QString(qBound(1, attr(x, u"c").toInt(), 64), ' ');
                else if (paragraph && n == u"line-break")
                    value += '\n';
            } else if (table && x.isCharacters() && paragraph)
                value += x.text();
            else if (table && x.isEndElement()) {
                if (n == u"p")
                    paragraph = false;
                if (n == u"table-cell" || n == u"covered-table-cell") {
                    cell(row, col, value.isEmpty() ? fallback : value, rows, cols);
                    col = qMin(16384, col + cols);
                    inCell = false;
                }
                if (n == u"table-row")
                    row = qMin(1048576, row + rows);
                if (n == u"table")
                    table = false;
            }
        });
    }
};
} // namespace

Spreadsheet readSpreadsheet(const OfficeArchive& archive)
{
    Reader reader(archive);
    if (!(archive.xlsx ? reader.xlsx() : reader.ods()))
        return {};
    return std::move(reader.book);
}

bool spreadsheetContains(const OfficeArchive& archive, const QString& query, Qt::CaseSensitivity cs,
                         const std::atomic<bool>* cancel)
{
    Reader reader(archive);
    reader.cancel = cancel;
    reader.query = query;
    reader.cs = cs;
    if (archive.xlsx)
        reader.xlsx();
    else
        reader.ods();
    return reader.found;
}

} // namespace tandem
