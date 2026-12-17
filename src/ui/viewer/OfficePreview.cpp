#include "ui/viewer/Previewers.h"
#include "ui/viewer/OfficeDocument.h"

#include "core/Util.h"

#include <QBuffer>
#include <QDir>
#include <QImageReader>
#include <QTextOption>
#include <QXmlStreamReader>

#include <archive.h>
#include <archive_entry.h>

namespace tandem {
namespace {

using namespace Qt::StringLiterals;
using Parts = QHash<QString, QByteArray>;

// Read only document parts and small raster pictures. Nothing leaves memory.
Parts readParts(const QString& path, const QSet<QString>& xmlNames, const QString& media)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> zip(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(zip.get());
    if (archive_read_open_filename(zip.get(), toNative(path).constData(), 65536) != ARCHIVE_OK)
        return {};

    const bool word = media.endsWith(u"media/");
    const QString folder = word ? media.chopped(QStringView(u"media/").size()) : QString();
    const QString header = folder + u"header";
    const QString footer = folder + u"footer";
    Parts parts;
    int xmlLeft = 8 * 1024 * 1024;
    int imagesLeft = 12 * 1024 * 1024;
    archive_entry* entry;
    for (int i = 0; i < 4096 && archive_read_next_header(zip.get(), &entry) == ARCHIVE_OK; ++i) {
        const QString name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        const bool picture = name.startsWith(media);
        const bool pageText = word && name.endsWith(u".xml") && (name.startsWith(header) || name.startsWith(footer));
        if ((!picture && !pageText && !xmlNames.contains(name)) || archive_entry_filetype(entry) != AE_IFREG)
            continue;
        const auto size = archive_entry_size(entry);
        int& left = picture ? imagesLeft : xmlLeft;
        if (size <= 0 || size > left)
            continue;
        left -= int(size);
        QByteArray data(size, Qt::Uninitialized);
        if (archive_read_data(zip.get(), data.data(), size) == size)
            parts.insert(name, std::move(data));
    }
    return parts;
}

QString attr(const QXmlStreamReader& xml, QStringView name)
{
    const auto attributes = xml.attributes();
    for (const auto& a : attributes)
        if (a.name() == name)
            return a.value().left(1024).toString();
    return {};
}

// Bound both XML work and the amount of layout Qt will have to do.
bool parse(const QByteArray& data, auto visit)
{
    QXmlStreamReader xml(data);
    int depth = 0;
    for (int i = 0; i < 250000 && !xml.atEnd(); ++i) {
        xml.readNext();
        if (xml.isDTD() || (xml.isStartElement() && ++depth > 64))
            return false;
        if (xml.isEndElement())
            --depth;
        visit(xml);
    }
    return xml.atEnd() && !xml.hasError();
}

using Cell = OfficeDocument::Cell;
using Edge = OfficeDocument::Edge;

int side(QStringView name)
{
    if (name == u"left" || name == u"start")
        return Cell::Left;
    if (name == u"right" || name == u"end")
        return Cell::Right;
    if (name == u"top")
        return Cell::Top;
    if (name == u"bottom")
        return Cell::Bottom;
    return -1;
}

QColor documentColor(QString value)
{
    if (value.size() == 6)
        value.prepend('#');
    return value.size() == 7 && value.startsWith('#') ? QColor(value) : QColor();
}

Edge edge(QStringView style, qreal width, const QString& color)
{
    Edge result;
    result.width = style == u"none" || style == u"nil" ? 0 : qBound(0.25, width, 8.);
    result.color = documentColor(color);
    if (style == u"dotted")
        result.style = QTextFrameFormat::BorderStyle_Dotted;
    else if (style == u"dashed")
        result.style = QTextFrameFormat::BorderStyle_Dashed;
    else if (style == u"double")
        result.style = QTextFrameFormat::BorderStyle_Double;
    return result;
}

void addTab(QTextBlockFormat& block, qreal position, QStringView type, bool dotted)
{
    auto tabs = block.tabPositions();
    if (position <= 0 || tabs.size() >= 64)
        return;
    QTextOption::Tab tab;
    tab.position = position;
    if (type == u"right" || type == u"end")
        tab.type = QTextOption::RightTab;
    else if (type == u"center")
        tab.type = QTextOption::CenterTab;
    else if (type == u"decimal" || type == u"char") {
        tab.type = QTextOption::DelimiterTab;
        tab.delimiter = '.';
    }
    tabs.append(tab);
    block.setTabPositions(tabs);
    if (dotted)
        block.setProperty(OfficeDocument::DotLeaders, block.property(OfficeDocument::DotLeaders).toULongLong()
                          | (qulonglong(1) << (tabs.size() - 1)));
}

struct Style {
    QTextBlockFormat block;
    QTextCharFormat font;
    QString parent;

    void merge(const Style& other)
    {
        block.merge(other.block);
        font.merge(other.font);
    }

    void align(QStringView value)
    {
        if (value == u"center")
            block.setAlignment(Qt::AlignHCenter);
        else if (value == u"right" || value == u"end")
            block.setAlignment(Qt::AlignRight);
        else if (value == u"both" || value == u"justify")
            block.setAlignment(Qt::AlignJustify);
        else if (value == u"left" || value == u"start")
            block.setAlignment(Qt::AlignLeft);
    }

    void color(QString value)
    {
        const QColor c = documentColor(value);
        if (c.isValid())
            font.setForeground(c);
    }
};

struct Styles {
    QHash<QString, Style> named;
    Style defaults;
    QString normal;

    Style resolve(QString name, bool paragraph) const
    {
        Style result;
        if (paragraph) {
            result = defaults;
            if (name.isEmpty())
                name = normal;
        }
        // Parents can be defined later. Bound broken or circular chains.
        QList<const Style*> chain;
        while (!name.isEmpty() && chain.size() < 24) {
            const auto it = named.constFind(name);
            if (it == named.cend() || chain.contains(&it.value()))
                break;
            chain.prepend(&it.value());
            name = it->parent;
        }
        for (const Style* s : chain)
            result.merge(*s);
        return result;
    }
};

struct Document {
    const Parts& parts;
    RichPreview result;
    QHash<QString, QString> sources;
    std::shared_ptr<OfficeDocument> model = std::make_shared<OfficeDocument>();
    int pixelsLeft = 1000000;
    int remaining = 128000;
    int cells = 0;
    int gridBudget = 2000;
    int depth = 0;
    int row = -1, column = -1, span = 1;
    bool truncated = false;
    QString cellGroup;
    QHash<QString, Cell> cellStyles;

    explicit Document(const Parts& parts) : parts(parts) {}

    QString image(const QString& path)
    {
        if (sources.contains(path))
            return sources.value(path);
        if (pixelsLeft <= 0 || sources.size() >= 32 || !parts.contains(path))
            return {};
        QString& source = sources[path];
        QBuffer buffer;
        buffer.setData(parts.value(path));
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        const QByteArray format = reader.format();
        if (format != "png" && format != "jpeg" && format != "webp" && format != "gif")
            return {};
        const QSize size = reader.size();
        if (size.isEmpty() || qint64(size.width()) * size.height() > 16000000)
            return {};
        QSize target = size;
        if (target.width() > 800 || target.height() > 800)
            target.scale(800, 800, Qt::KeepAspectRatio);
        if (target.isEmpty() || target.width() * target.height() > pixelsLeft)
            return {};
        reader.setScaledSize(target);
        QImage picture = reader.read();
        if (picture.isNull())
            return {};
        pixelsLeft -= picture.width() * picture.height();
        const QString url = QStringLiteral("office:%1").arg(sources.size());
        result.pictures.insert(QUrl(url), picture);
        source = url;
        return source;
    }

    void table(const QXmlStreamReader& x)
    {
        const auto n = x.name();
        if (n == u"tbl" || n == u"table") {
            if (x.isStartElement()) {
                if (++depth == 1) {
                    model->tables.emplaceBack();
                    row = column = -1;
                    span = 1;
                    cellGroup.clear();
                }
            } else if (depth > 0 && --depth == 0) {
                const auto& grid = model->tables.last();
                gridBudget -= grid.columns * grid.rows;
            }
        }
        if (depth != 1)
            return;
        if (n == u"tblBorders" || n == u"tcBorders" || n == u"tblCellMar" || n == u"tcMar") {
            cellGroup = x.isStartElement() ? n.toString() : QString();
            return;
        }
        if (!x.isStartElement())
            return;
        auto& grid = model->tables.last();
        if (n == u"gridCol" && grid.widths.size() < 64)
            grid.widths.append(qBound(1., attr(x, u"w").toDouble(), 50000.));
        if (n == u"tr" || n == u"table-row") {
            ++row;
            column = -1;
            span = 1;
        } else if (n == u"covered-table-cell") {
            // ODT includes placeholders under and beside spanning cells.
            ++column;
            span = 1;
        } else if (n == u"tc" || n == u"table-cell") {
            column = column < 0 ? 0 : column + span;
            span = qBound(1, attr(x, u"number-columns-spanned").toInt(), 64);
            ++cells;
            Cell& cell = grid.cells.emplaceBack(cellStyles.value(attr(x, u"style-name")));
            cell.row = row;
            cell.column = column;
            cell.columns = span;
            cell.rows = qBound(1, attr(x, u"number-rows-spanned").toInt(), 500);
        } else if (!cellGroup.isEmpty()) {
            const int index = side(n);
            Cell& target = cellGroup.startsWith(u"tbl") || grid.cells.isEmpty() ? grid.defaults : grid.cells.last();
            if (cellGroup.endsWith(u"Mar")) {
                if (index >= 0)
                    target.padding[index] = qBound(0., attr(x, u"w").toDouble() / 20, 72.);
            } else {
                const Edge border = edge(attr(x, u"val"), attr(x, u"sz").toDouble() / 8, attr(x, u"color"));
                if (index >= 0)
                    target.edges[index] = border;
                else if (n == u"insideH")
                    grid.horizontal = border;
                else if (n == u"insideV")
                    grid.vertical = border;
            }
        } else if (column >= 0 && !grid.cells.isEmpty()) {
            Cell& cell = grid.cells.last();
            if (n == u"gridSpan") {
                span = qBound(1, attr(x, u"val").toInt(), 64);
                cell.columns = span;
            } else if (n == u"vMerge") {
                cell.verticalStart = attr(x, u"val") == u"restart";
                cell.continuation = !cell.verticalStart;
            } else if (n == u"shd") {
                cell.fill = documentColor(attr(x, u"fill"));
            } else if (n == u"vAlign") {
                cell.alignment = attr(x, u"val") == u"center" ? QTextCharFormat::AlignMiddle :
                                 attr(x, u"val") == u"bottom" ? QTextCharFormat::AlignBottom : QTextCharFormat::AlignTop;
            }
        }
        // Qt allocates a rectangular grid even for sparse rows.
        const int columns = column >= 0 ? qMax(grid.columns, column + span) : grid.columns;
        if (cells > 500 || columns > 64 || row >= 500 || columns * (row + 1) > gridBudget) {
            truncated = true;
        } else {
            grid.rows = row + 1;
            grid.columns = columns;
        }
    }

    OfficeDocument::Paragraph& paragraph(const Style& s)
    {
        auto& p = model->paragraphs.emplaceBack();
        p.format = s.block;
        p.font = s.font;
        if (depth > 0 && row >= 0 && column >= 0) {
            p.table = model->tables.size() - 1;
            p.row = row;
            p.column = column;
        }
        remaining -= 8;
        if (remaining <= 0 || model->paragraphs.size() >= 2000)
            truncated = true;
        return p;
    }

    void append(QStringView text, const QTextCharFormat& font, const QString& image = {}, qreal width = 0)
    {
        if (truncated || model->paragraphs.isEmpty() || (text.isEmpty() && image.isEmpty()))
            return;
        const QString value = text.left(qMin(remaining, 16000)).toString();
        remaining -= value.size() + 8;
        model->paragraphs.last().runs.append({value, font, image, width});
        if (remaining <= 0 || text.size() > value.size())
            truncated = true;
    }

    void page(QSizeF size, QMarginsF margins)
    {
        if (size.width() >= 144 && size.width() <= 1800 && size.height() >= 144 && size.height() <= 2400)
            model->page = size;
        if (margins.left() + margins.right() < model->page.width() * 0.8 &&
            margins.top() + margins.bottom() < model->page.height() * 0.8)
            model->margins = margins;
    }
};

void setLink(QTextCharFormat& font, const QString& href)
{
    if (!href.startsWith('#') && !OfficeDocument::externalLink(QUrl(href)))
        return;
    font.setAnchor(true);
    font.setAnchorHref(href);
    font.setFontUnderline(true);
}

QTextListFormat::Style listStyleFor(QStringView type)
{
    if (type == u"bullet")
        return QTextListFormat::ListDisc;
    if (type == u"lowerLetter" || type == u"a")
        return QTextListFormat::ListLowerAlpha;
    if (type == u"upperLetter" || type == u"A")
        return QTextListFormat::ListUpperAlpha;
    if (type == u"lowerRoman" || type == u"i")
        return QTextListFormat::ListLowerRoman;
    if (type == u"upperRoman" || type == u"I")
        return QTextListFormat::ListUpperRoman;
    return QTextListFormat::ListDecimal;
}

void listStart(auto& format, int value)
{
    if constexpr (requires { format.setStart(1); })
        format.setStart(qBound(1, value, 9999));
}

struct Notes {
    QVector<OfficeDocument::Paragraph> entries;
    int remaining = 12000;

    void reference(Document& doc, const QString& text, QString label = {})
    {
        if (doc.truncated || text.isEmpty() || remaining <= 0 || entries.size() >= 256)
            return;
        const QString number = QString::number(entries.size() + 1);
        label = label.isEmpty() ? number : label.left(32);
        const QString anchor = u"note-" + number;
        const QString source = u"reference-" + number;
        QTextCharFormat ref;
        setLink(ref, '#' + anchor);
        ref.setAnchorNames({source});
        ref.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
        doc.append(label, ref);

        auto& entry = entries.emplaceBack();
        entry.format.setTopMargin(entries.size() == 1 ? 18 : 3);
        QTextCharFormat font;
        font.setFontPointSize(9);
        entry.font = font;
        const QString body = text.left(remaining);
        remaining -= body.size();
        entry.runs.append({u"  " + body, font, {}});
        setLink(font, '#' + source);
        font.setAnchorNames({anchor});
        entry.runs.prepend(OfficeDocument::Run{label, font, {}});
    }
};

// Read stored note text only. Separators and field instructions are not notes.
QHash<QString, QString> wordNotes(const QByteArray& data, QStringView tag)
{
    QHash<QString, QString> notes;
    QString id, content;
    bool text = false;
    int remaining = 24000;
    parse(data, [&](const QXmlStreamReader& x) {
        if (remaining <= 0 || notes.size() >= 512)
            return;
        if (x.name() == tag) {
            if (x.isStartElement()) {
                const QString type = attr(x, u"type");
                id = type.isEmpty() || type == u"normal" ? attr(x, u"id") : QString();
                content.clear();
            } else if (!id.isEmpty()) {
                notes.insert(id, content.simplified());
                remaining -= content.size();
                id.clear();
            }
        } else if (x.name() == u"t") {
            text = x.isStartElement();
        } else if (text && x.isCharacters() && content.size() < 4096) {
            content += x.text().left(4096 - content.size());
        } else if (x.isEndElement() && x.name() == u"p" && content.size() < 4096) {
            content += ' ';
        }
    });
    return notes;
}

struct WordPart {
    QString name;
    QString folder() const { return name.left(name.lastIndexOf('/') + 1); }
    QString relationships() const { return folder() + u"_rels/" + name.mid(folder().size()) + u".rels"; }

    Parts read(const QString& path) const
    {
        const QSet<QString> xml = {u"_rels/.rels"_s, name, relationships(), folder() + u"styles.xml",
                                   folder() + u"numbering.xml", folder() + u"footnotes.xml",
                                   folder() + u"endnotes.xml"};
        return readParts(path, xml, folder() + u"media/");
    }
};

qreal twips(const QXmlStreamReader& x, QStringView name)
{
    return qBound(0., attr(x, name).toDouble() / 20, 2400.);
}

void wordProperty(Style& s, const QXmlStreamReader& x)
{
    const auto n = x.name();
    const QString val = attr(x, u"val");
    const bool enabled = val != u"0" && val != u"false" && val != u"none" && val != u"off";
    if (n == u"tab" && !attr(x, u"pos").isEmpty())
        addTab(s.block, twips(x, u"pos"), val, attr(x, u"leader") == u"dot");
    else if (n == u"pageBreakBefore")
        s.block.setPageBreakPolicy(enabled ? QTextFormat::PageBreak_AlwaysBefore : QTextFormat::PageBreak_Auto);
    else if (n == u"b")
        s.font.setFontWeight(enabled ? QFont::Bold : QFont::Normal);
    else if (n == u"i")
        s.font.setFontItalic(enabled);
    else if (n == u"u")
        s.font.setFontUnderline(enabled);
    else if (n == u"strike")
        s.font.setFontStrikeOut(enabled);
    else if (n == u"position")
        s.font.setProperty(OfficeDocument::BaselinePoints, val.toDouble() / 2);
    else if (n == u"vertAlign")
        s.font.setVerticalAlignment(val == u"superscript" ? QTextCharFormat::AlignSuperScript :
                                    val == u"subscript" ? QTextCharFormat::AlignSubScript : QTextCharFormat::AlignNormal);
    else if (n == u"highlight" || n == u"shd") {
        const QColor fill = n == u"highlight" ? QColor(val) : documentColor(attr(x, u"fill"));
        if (fill.isValid())
            s.font.setBackground(fill);
        else if (val == u"none")
            s.font.setBackground(Qt::NoBrush);
    } else if (n == u"color")
        s.color(val);
    else if (n == u"sz")
        s.font.setFontPointSize(qBound(1., val.toDouble() / 2, 96.));
    else if (n == u"rFonts") {
        QString family = attr(x, u"ascii");
        if (family.isEmpty())
            family = attr(x, u"hAnsi");
        if (!family.isEmpty())
            s.font.setFontFamilies({family});
    } else if (n == u"jc")
        s.align(val);
    else if (n == u"outlineLvl" && val.toInt() < 9)
        s.block.setHeadingLevel(qBound(0, val.toInt(), 5) + 1);
    else if (n == u"ind") {
        for (const auto& a : x.attributes()) {
            const qreal points = qBound(-144., a.value().toDouble() / 20, 288.);
            if (a.name() == u"left" || a.name() == u"start")
                s.block.setLeftMargin(points);
            else if (a.name() == u"right" || a.name() == u"end")
                s.block.setRightMargin(points);
            else if (a.name() == u"firstLine" || a.name() == u"hanging")
                s.block.setTextIndent(a.name() == u"hanging" ? -points : points);
        }
    } else if (n == u"spacing") {
        if (!attr(x, u"before").isEmpty())
            s.block.setTopMargin(twips(x, u"before"));
        if (!attr(x, u"after").isEmpty())
            s.block.setBottomMargin(twips(x, u"after"));
        const qreal line = attr(x, u"line").toDouble();
        if (line > 0) {
            if (attr(x, u"lineRule") == u"exact")
                s.block.setLineHeight(qBound(2., line / 20, 144.), QTextBlockFormat::FixedHeight);
            else if (attr(x, u"lineRule") != u"atLeast")
                s.block.setLineHeight(qBound(50., line / 2.4, 400.), QTextBlockFormat::ProportionalHeight);
        }
    }
}

Styles wordStyles(const QByteArray& data)
{
    Styles styles;
    Style* current = nullptr;
    parse(data, [&](const QXmlStreamReader& x) {
        const auto n = x.name();
        if (x.isEndElement() && (n == u"style" || n == u"docDefaults"))
            current = nullptr;
        if (!x.isStartElement())
            return;
        if (n == u"docDefaults")
            current = &styles.defaults;
        else if (n == u"style") {
            const QString name = attr(x, u"styleId");
            current = &styles.named[name];
            if (attr(x, u"type") == u"paragraph" && attr(x, u"default") == u"1")
                styles.normal = name;
        } else if (current && n == u"basedOn")
            current->parent = attr(x, u"val");
        else if (current)
            wordProperty(*current, x);
    });
    return styles;
}

// A continuous preview has one header and footer. Use the first applicable
// pair and only display stored text, never field instructions.
void addPageText(Document& doc, const Styles& styles, const QByteArray& data, bool header, bool word)
{
    if (data.isEmpty() || doc.truncated)
        return;
    const QString tag = word ? (header ? u"hdr"_s : u"ftr"_s) : (header ? u"header"_s : u"footer"_s);
    QVector<OfficeDocument::Paragraph> lines;
    bool inside = false, done = false, inParagraph = false, text = false;
    int left = 4096;
    if (!parse(data, [&](const QXmlStreamReader& x) {
        if (done || left <= 0)
            return;
        const auto n = x.name();
        if (n == tag) {
            inside = x.isStartElement();
            done = !inside;
        } else if (inside && n == u"p") {
            inParagraph = x.isStartElement();
            if (inParagraph) {
                if (lines.size() == 32) {
                    done = true;
                    return;
                }
                auto& p = lines.emplaceBack();
                const Style style = styles.resolve(attr(x, u"style-name"), true);
                p.format = style.block;
                p.font = style.font;
            }
        } else if (inParagraph && !lines.isEmpty()) {
            auto& p = lines.last();
            if (word && n == u"t")
                text = x.isStartElement();
            else if (word && n == u"pStyle" && x.isStartElement()) {
                const Style style = styles.resolve(attr(x, u"val"), true);
                p.format = style.block;
                p.font = style.font;
            } else if (word && n == u"jc" && x.isStartElement()) {
                Style style;
                style.align(attr(x, u"val"));
                p.format.merge(style.block);
            } else if (x.isCharacters() && (!word || text)) {
                const QString value = x.text().left(left).toString();
                p.runs.append({value, p.font, {}});
                left -= value.size() + 1;
            } else if (x.isStartElement() && (n == u"tab" || n == u"br" || n == u"line-break")) {
                p.runs.append({n == u"tab" ? u"\t"_s : u"\u2028"_s, p.font, {}});
                --left;
            }
        }
    }))
        return;
    lines.removeIf([](const auto& p) { return p.runs.isEmpty(); });
    if (lines.isEmpty())
        return;
    if (header) {
        lines.last().format.setBottomMargin(12);
        doc.model->paragraphs = lines + doc.model->paragraphs;
    } else {
        lines.first().format.setTopMargin(12);
        doc.model->paragraphs += lines;
    }
}

bool readWord(Document& doc, const WordPart& part)
{
    QHash<QString, QString> targets, definitions, links;
    QHash<QString, QTextListFormat> levels;
    const auto footnotes = wordNotes(doc.parts.value(part.folder() + u"footnotes.xml"), u"footnote");
    const auto endnotes = wordNotes(doc.parts.value(part.folder() + u"endnotes.xml"), u"endnote");
    Notes notes;
    QString href;
    parse(doc.parts.value(part.relationships()), [&](const QXmlStreamReader& x) {
        if (!x.isStartElement() || x.name() != u"Relationship")
            return;
        const QString target = attr(x, u"Target");
        if (attr(x, u"Type").endsWith(u"/hyperlink")) {
            if (OfficeDocument::externalLink(QUrl(target)))
                links.insert(attr(x, u"Id"), target);
        } else if (attr(x, u"TargetMode") != u"External") {
            targets.insert(attr(x, u"Id"), target.startsWith('/') ? target.mid(1) : QDir::cleanPath(part.folder() + target));
        }
    });
    QString id, abstract, levelKey;
    int level = 0;
    parse(doc.parts.value(part.folder() + u"numbering.xml"), [&](const QXmlStreamReader& x) {
        if (!x.isStartElement())
            return;
        if (x.name() == u"abstractNum")
            abstract = attr(x, u"abstractNumId");
        else if (x.name() == u"lvl") {
            level = qBound(0, attr(x, u"ilvl").toInt(), 8);
            levelKey = abstract + '/' + QString::number(level);
        } else if (x.name() == u"numFmt") {
            levels[levelKey].setStyle(listStyleFor(attr(x, u"val")));
        } else if (x.name() == u"start") {
            listStart(levels[levelKey], attr(x, u"val").toInt());
        } else if (x.name() == u"lvlText") {
            const QString pattern = attr(x, u"val");
            const int pos = pattern.indexOf('%');
            if (pos >= 0) {
                levels[levelKey].setNumberPrefix(pattern.left(pos).left(32));
                levels[levelKey].setNumberSuffix(pattern.mid(pattern.lastIndexOf('%') + 2, 32));
            }
        } else if (x.name() == u"num")
            id = attr(x, u"numId");
        else if (x.name() == u"abstractNumId")
            definitions.insert(id, attr(x, u"val"));
    });

    QHash<QString, QString> headers, footers;
    bool titlePage = false;
    const Styles styles = wordStyles(doc.parts.value(part.folder() + u"styles.xml"));
    Style paragraph, run, paragraphMark;
    QString number;
    qreal imageWidth = 0;
    bool body = false, found = false, text = false, inRun = false, inParagraph = false, mark = false;
    auto beginText = [&] {
        auto& p = doc.paragraph(paragraph);
        p.list = number;
        if (!number.isEmpty()) {
            p.numbering = levels.value(definitions.value(number) + '/' + QString::number(level));
            p.numbering.setIndent(level + 1);
            if (!p.numbering.hasProperty(QTextFormat::ListStyle))
                p.numbering.setStyle(number.startsWith(u"ListBullet") ? QTextListFormat::ListDisc : QTextListFormat::ListDecimal);
        }
    };
    bool started = false, horizontal = false, alignImage = false;
    const bool ok = parse(doc.parts.value(part.name), [&](const QXmlStreamReader& x) {
        if (doc.truncated)
            return;
        const auto n = x.name();
        const bool start = x.isStartElement();
        if (n == u"body") {
            body = start;
            found |= body;
        } else if (!body) {
            return;
        } else if (x.isCharacters() && text) {
            auto font = run.font;
            if (!href.isEmpty())
                setLink(font, href);
            doc.append(x.text(), font);
        } else if (x.isCharacters() && alignImage && !doc.model->paragraphs.isEmpty()) {
            Style position;
            position.align(x.text());
            doc.model->paragraphs.last().format.merge(position.block);
        } else if (!start && !x.isEndElement()) {
            return;
        } else if (n == u"p") {
            inParagraph = start;
            if (start) {
                paragraph = styles.resolve({}, true);
                paragraphMark = {};
                started = false;
                number.clear();
                level = 0;
            } else if (!started) {
                paragraph.font.merge(paragraphMark.font);
                beginText();
            }
        } else if (n == u"hyperlink") {
            href = start ? links.value(attr(x, u"id")) : QString();
        } else if (n == u"positionH") {
            horizontal = start;
        } else if (n == u"align" && horizontal) {
            alignImage = start;
        } else if (n == u"r" && inParagraph) {
            inRun = start;
            if (start) {
                if (!started)
                    beginText();
                started = true;
                run = paragraph;
                imageWidth = 0;
            }
        } else if (n == u"rPr" && !inRun) {
            // Paragraph mark formatting only applies to an empty paragraph.
            mark = start;
        } else if (n == u"t" && inRun) {
            text = start;
        } else if (start && (n == u"headerReference" || n == u"footerReference")) {
            auto& references = n == u"headerReference" ? headers : footers;
            references.insert(attr(x, u"type"), targets.value(attr(x, u"id")));
        } else if (start && n == u"titlePg") {
            titlePage = attr(x, u"val") != u"0";
        } else if (start && n == u"pgSz") {
            doc.page({twips(x, u"w"), twips(x, u"h")}, doc.model->margins);
        } else if (start && n == u"pgMar") {
            doc.page(doc.model->page, {twips(x, u"left"), twips(x, u"top"), twips(x, u"right"), twips(x, u"bottom")});
        } else if (!inParagraph) {
            doc.table(x);
        } else if (start && mark) {
            wordProperty(paragraphMark, x);
        } else if (start) {
            const QString val = attr(x, u"val");
            if (n == u"pStyle") {
                paragraph = styles.resolve(val, true);
                if (val.startsWith(u"Heading", Qt::CaseInsensitive))
                    paragraph.block.setHeadingLevel(qBound(0, val.mid(7).toInt(), 6));
                if (val.startsWith(u"ListBullet") || val.startsWith(u"ListNumber"))
                    number = val;
            } else if (n == u"rStyle")
                run.merge(styles.resolve(val, false));
            else if (n == u"numId")
                number = val == u"0" ? QString() : val;
            else if (n == u"ilvl")
                level = qBound(0, val.toInt(), 8);
            else if (inRun && n == u"footnoteReference")
                notes.reference(doc, footnotes.value(attr(x, u"id")));
            else if (inRun && n == u"endnoteReference")
                notes.reference(doc, endnotes.value(attr(x, u"id")));
            else if (inRun && n == u"br" && attr(x, u"type") == u"page") {
                auto& next = doc.paragraph(paragraph);
                next.format.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
            } else if (inRun && n == u"br")
                doc.append(u"\u2028", run.font);
            else if (inRun && n == u"tab")
                doc.append(u"\t", run.font);
            else if (inRun && n == u"extent")
                imageWidth = qBound(0., attr(x, u"cx").toDouble() / 12700, 1800.);
            else if (inRun && n == u"blip")
                doc.append({}, run.font, doc.image(targets.value(attr(x, u"embed"))), imageWidth);
            else
                wordProperty(inRun ? run : paragraph, x);
        }
    });
    if (ok && found) {
        const auto pageText = [&](const QHash<QString, QString>& refs) {
            const QString regular = refs.value(u"default"_s, refs.value(QString()));
            return doc.parts.value(titlePage ? refs.value(u"first"_s, regular) : regular);
        };
        addPageText(doc, styles, pageText(headers), true, true);
        doc.model->paragraphs += notes.entries;
        addPageText(doc, styles, pageText(footers), false, true);
    }
    return ok && found;
}

qreal length(QStringView value)
{
    if (value.size() < 3)
        return 0;
    const auto unit = value.right(2);
    const qreal factor = unit == u"cm" ? 72 / 2.54 : unit == u"mm" ? 72 / 25.4 : unit == u"in" ? 72 :
                         unit == u"pt" ? 1 : unit == u"px" ? 0.75 : 0;
    return qBound(-144., value.chopped(2).toDouble() * factor, 2400.);
}

void odtCell(Cell& cell, const QXmlStreamReader& x)
{
    for (const auto& a : x.attributes()) {
        const auto key = a.name();
        const auto value = a.value();
        if (key == u"background-color")
            cell.fill = documentColor(value.toString());
        else if (key == u"vertical-align")
            cell.alignment = value == u"middle" ? QTextCharFormat::AlignMiddle :
                             value == u"bottom" ? QTextCharFormat::AlignBottom : QTextCharFormat::AlignTop;
        else if (key == u"padding" || key.startsWith(u"padding-")) {
            const qreal points = qBound(0., length(value), 72.);
            if (key == u"padding")
                cell.padding.fill(points);
            else if (const int index = side(key.mid(8)); index >= 0)
                cell.padding[index] = points;
        } else if (key == u"border" || key.startsWith(u"border-")) {
            const auto parts = value.toString().simplified().split(' ');
            Edge border = edge(parts.value(1, u"none"_s), length(parts.value(0)), parts.value(2));
            if (key == u"border")
                cell.edges.fill(border);
            else if (const int index = side(key.mid(7)); index >= 0)
                cell.edges[index] = border;
        }
    }
}

bool readOdt(Document& doc)
{
    Styles styles;
    QHash<QString, QString> fonts;
    QHash<QString, QTextListFormat> levels;
    QHash<QString, QString> imagePositions;
    QString listStyle, styleName;
    Style* current = nullptr;
    bool pageFound = false;
    auto readStyle = [&](const QXmlStreamReader& x) {
        const auto n = x.name();
        if (x.isEndElement() && (n == u"style" || n == u"default-style"))
            current = nullptr;
        if (!x.isStartElement())
            return;
        if (n == u"style") {
            styleName = attr(x, u"name");
            current = &styles.named[styleName];
            current->parent = attr(x, u"parent-style-name");
        } else if (n == u"default-style" && attr(x, u"family") == u"paragraph") {
            current = &styles.defaults;
        } else if (n == u"font-face") {
            fonts.insert(attr(x, u"name"), attr(x, u"font-family").remove('\''));
        } else if (n == u"page-layout-properties" && !pageFound) {
            pageFound = true;
            const auto margin = [&](QStringView side) {
                const QString value = attr(x, side);
                return value.isEmpty() ? 72. : qMax(0., length(value));
            };
            doc.page({length(attr(x, u"page-width")), length(attr(x, u"page-height"))},
                     {margin(u"margin-left"), margin(u"margin-top"), margin(u"margin-right"), margin(u"margin-bottom")});
        } else if (n == u"graphic-properties" && current) {
            imagePositions.insert(styleName, attr(x, u"horizontal-pos"));
        } else if (n == u"table-cell-properties" && current) {
            odtCell(doc.cellStyles[styleName], x);
        } else if (n == u"tab-stop" && current) {
            addTab(current->block, length(attr(x, u"position")), attr(x, u"type"),
                   attr(x, u"leader-style") == u"dotted" || attr(x, u"leader-text") == u".");
        } else if (n == u"paragraph-properties" && current) {
            current->align(attr(x, u"text-align"));
            auto& block = current->block;
            for (const auto& a : x.attributes()) {
                const auto key = a.name();
                const auto value = a.value();
                if (key == u"break-before" && value == u"page")
                    block.setPageBreakPolicy(block.pageBreakPolicy() | QTextFormat::PageBreak_AlwaysBefore);
                else if (key == u"break-after" && value == u"page")
                    block.setPageBreakPolicy(block.pageBreakPolicy() | QTextFormat::PageBreak_AlwaysAfter);
                else if (key == u"margin-left")
                    block.setLeftMargin(length(value));
                else if (key == u"margin-right")
                    block.setRightMargin(length(value));
                else if (key == u"margin-top")
                    block.setTopMargin(length(value));
                else if (key == u"margin-bottom")
                    block.setBottomMargin(length(value));
                else if (key == u"text-indent")
                    block.setTextIndent(length(value));
                else if (key == u"line-height" && value.endsWith('%'))
                    block.setLineHeight(qBound(50., value.chopped(1).toDouble(), 400.), QTextBlockFormat::ProportionalHeight);
                else if (key == u"line-height" && length(value) > 0)
                    block.setLineHeight(qMin(144., length(value)), QTextBlockFormat::FixedHeight);
            }
        } else if (n == u"text-properties" && current) {
            auto& font = current->font;
            const QString family = attr(x, u"font-name");
            if (!family.isEmpty())
                font.setFontFamilies({fonts.value(family, family)});
            else if (!attr(x, u"font-family").isEmpty())
                font.setFontFamilies({attr(x, u"font-family").remove('\'')});
            const qreal size = length(attr(x, u"font-size"));
            if (size > 0)
                font.setFontPointSize(qBound(1., size, 96.));
            current->color(attr(x, u"color"));
            const QColor fill = documentColor(attr(x, u"background-color"));
            if (fill.isValid())
                font.setBackground(fill);
            const auto position = attr(x, u"text-position").section(' ', 0, 0);
            if (!position.isEmpty()) {
                const qreal shift = position.endsWith('%') ? position.chopped(1).toDouble() : 0;
                font.setVerticalAlignment(position == u"super" || shift > 0 ? QTextCharFormat::AlignSuperScript :
                                          position == u"sub" || shift < 0 ? QTextCharFormat::AlignSubScript :
                                                                            QTextCharFormat::AlignNormal);
            }
            if (!attr(x, u"font-weight").isEmpty())
                font.setFontWeight(attr(x, u"font-weight") == u"bold" ? QFont::Bold : QFont::Normal);
            if (!attr(x, u"font-style").isEmpty())
                font.setFontItalic(attr(x, u"font-style") == u"italic");
            if (!attr(x, u"text-underline-style").isEmpty())
                font.setFontUnderline(attr(x, u"text-underline-style") != u"none");
        } else if (n == u"list-style") {
            listStyle = attr(x, u"name");
        } else if (n == u"list-level-style-number" || n == u"list-level-style-bullet") {
            auto& format = levels[listStyle + '/' + attr(x, u"level")];
            format.setStyle(n == u"list-level-style-bullet" ? QTextListFormat::ListDisc :
                                                              listStyleFor(attr(x, u"num-format")));
            format.setNumberPrefix(attr(x, u"num-prefix").left(32));
            format.setNumberSuffix(attr(x, u"num-suffix").left(32));
            listStart(format, attr(x, u"start-value").toInt());
        }
    };
    parse(doc.parts.value(u"styles.xml"_s), readStyle);
    qreal imageWidth = 0;
    QList<QString> lists;
    QList<Style> active;
    Notes notes;
    QString citation, noteBody, href;
    bool inNote = false, inCitation = false, inNoteBody = false;
    bool newList = false;
    int restart = 0;
    bool body = false, found = false, item = false;
    const bool ok = parse(doc.parts.value(u"content.xml"_s), [&](const QXmlStreamReader& x) {
        if (doc.truncated)
            return;
        const auto n = x.name();
        const bool start = x.isStartElement();
        if (n == u"text" && (start || x.isEndElement())) {
            body = start && !found;
            found |= body;
        } else if (!body) {
            readStyle(x);
        } else if (n == u"note") {
            inNote = start;
            if (start) {
                citation.clear();
                noteBody.clear();
            } else {
                notes.reference(doc, noteBody.simplified(), citation.trimmed());
            }
        } else if (inNote) {
            if (n == u"note-citation")
                inCitation = start;
            else if (n == u"note-body")
                inNoteBody = start;
            else if (inCitation && x.isCharacters() && citation.size() < 32)
                citation += x.text().left(32);
            else if (inNoteBody && noteBody.size() < 4096) {
                if (x.isCharacters())
                    noteBody += x.text().left(4096 - noteBody.size());
                else if (x.isEndElement() && n == u"p")
                    noteBody += ' ';
            }
        } else if (n == u"a") {
            href = start ? attr(x, u"href") : QString();
        } else if (x.isCharacters() && !active.isEmpty()) {
            auto font = active.last().font;
            if (!href.isEmpty())
                setLink(font, href);
            doc.append(x.text(), font);
        } else if (start || x.isEndElement()) {
            if (n == u"p" || n == u"h" || n == u"span") {
                if (!start) {
                    if (!active.isEmpty())
                        active.removeLast();
                    return;
                }
                const QString name = attr(x, u"style-name");
                if (n == u"span") {
                    Style span = active.isEmpty() ? Style{} : active.last();
                    span.merge(styles.resolve(name, false));
                    active.append(span);
                } else {
                    Style s = styles.resolve(name, true);
                    if (n == u"h")
                        s.block.setHeadingLevel(qBound(1, attr(x, u"outline-level").toInt(), 6));
                    active.append(s);
                    auto& p = doc.paragraph(s);
                    if (item && !lists.isEmpty()) {
                        p.list = lists.last().isEmpty() ? u"bullet"_s : lists.last();
                        p.numbering = levels.value(lists.last() + '/' + QString::number(lists.size()));
                        if (!p.numbering.hasProperty(QTextFormat::ListStyle))
                            p.numbering.setStyle(QTextListFormat::ListDisc);
                        p.numbering.setIndent(qMin(9, int(lists.size())));
                        if (restart > 0)
                            listStart(p.numbering, restart);
                        if (newList || restart > 0)
                            p.numbering.setProperty(OfficeDocument::RestartList, true);
                        newList = false;
                        item = false;
                    }
                }
            } else if (n == u"list") {
                if (start) {
                    const QString name = attr(x, u"style-name");
                    lists.append(name.isEmpty() && !lists.isEmpty() ? lists.last() : name);
                    newList = attr(x, u"continue-numbering") != u"true";
                } else if (!lists.isEmpty()) {
                    lists.removeLast();
                }
            } else if (n == u"list-item") {
                item = start;
                restart = attr(x, u"start-value").toInt();
            } else if (n == u"frame") {
                imageWidth = start ? length(attr(x, u"width")) : 0;
                if (start && !doc.model->paragraphs.isEmpty()) {
                    Style alignment;
                    alignment.align(imagePositions.value(attr(x, u"style-name")));
                    doc.model->paragraphs.last().format.merge(alignment.block);
                }
            } else if (start && n == u"image") {
                doc.append({}, {}, doc.image(attr(x, u"href")), imageWidth);
            } else if (start && !active.isEmpty() && n == u"line-break") {
                doc.append(u"\u2028", active.last().font);
            } else if (start && !active.isEmpty() && n == u"tab") {
                doc.append(u"\t", active.last().font);
            } else if (start && !active.isEmpty() && n == u"s") {
                doc.append(QString(qBound(1, attr(x, u"c").toInt(), 64), QChar::Nbsp), active.last().font);
            } else {
                doc.table(x);
            }
        }
    });
    if (ok && found) {
        const auto data = doc.parts.value(u"styles.xml"_s);
        addPageText(doc, styles, data, true, false);
        doc.model->paragraphs += notes.entries;
        addPageText(doc, styles, data, false, false);
    }
    return ok && found;
}

}  // namespace

RichPreview officePreview(const QString& path)
{
    const bool word = path.endsWith(u".docx", Qt::CaseInsensitive);
    WordPart part{u"word/document.xml"_s};
    Parts parts = word ? part.read(path) : readParts(path, {u"content.xml"_s, u"styles.xml"_s}, u"Pictures/"_s);
    if (word) {
        // The package can name any main part. Keep the usual case to one ZIP pass.
        QString target;
        parse(parts.value(u"_rels/.rels"_s), [&](const QXmlStreamReader& x) {
            if (x.isStartElement() && x.name() == u"Relationship" && attr(x, u"Type").endsWith(u"/officeDocument") &&
                attr(x, u"TargetMode") != u"External")
                target = QDir::cleanPath(attr(x, u"Target"));
        });
        if (target.startsWith('/'))
            target.remove(0, 1);
        if (!target.isEmpty() && target != part.name) {
            part.name = target;
            parts = part.read(path);
        }
    }
    Document doc(parts);
    if (!(word ? readWord(doc, part) : readOdt(doc)))
        doc.result.error = QObject::tr("Cannot preview this document. It may be damaged, encrypted or too large.");
    else {
        if (doc.truncated)
            doc.model->paragraphs.emplaceBack().runs.append(OfficeDocument::Run{u"…"_s, {}, {}});
        doc.result.office = doc.model;
    }
    return std::move(doc.result);
}

}  // namespace tandem
