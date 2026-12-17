#include "ui/viewer/Previewers.h"

#include "core/Util.h"

#include <QBuffer>
#include <QDir>
#include <QImageReader>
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

    Parts parts;
    int xmlLeft = 8 * 1024 * 1024;
    int imagesLeft = 12 * 1024 * 1024;
    archive_entry* entry;
    for (int i = 0; i < 4096 && archive_read_next_header(zip.get(), &entry) == ARCHIVE_OK; ++i) {
        const QString name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        const bool picture = name.startsWith(media);
        if ((!picture && !xmlNames.contains(name)) || archive_entry_filetype(entry) != AE_IFREG)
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

struct Style {
    bool bold = false, italic = false, underline = false;

    QString wrap(QString text) const
    {
        if (bold)
            text = u"<b>" + text + u"</b>";
        if (italic)
            text = u"<i>" + text + u"</i>";
        if (underline)
            text = u"<u>" + text + u"</u>";
        return text;
    }
};

struct Document {
    const Parts& parts;
    RichPreview result;
    QHash<QString, QString> sources;
    int pixelsLeft = 1000000;
    int blocksLeft = 2000;
    int cells = 0;
    int tables = 0;
    bool truncated = false;

    QString image(const QString& path)
    {
        if (sources.contains(path))
            return sources.value(path);
        if (pixelsLeft <= 0 || sources.size() >= 32 || !parts.contains(path))
            return {};
        QString& tag = sources[path];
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
        tag = QStringLiteral("<img src=\"%1\" style=\"max-width:100%\">").arg(url);
        return tag;
    }

    void table(QStringView name, bool start)
    {
        if (name == u"tbl" || name == u"table") {
            tables += start ? 1 : -1;
            if (tables > 2)
                truncated = true;
            result.html += start ? u"<table border=\"1\" cellpadding=\"4\">" : u"</table>";
        } else if (name == u"tr" || name == u"table-row") {
            result.html += start ? u"<tr>" : u"</tr>";
        } else if (name == u"tc" || name == u"table-cell") {
            if (start && ++cells > 500)
                truncated = true;
            result.html += start ? u"<td>" : u"</td>";
        }
    }

    bool full(const QXmlStreamReader& x, qsizetype pending = 0)
    {
        if (x.isStartElement() && (x.name() == u"p" || x.name() == u"h" || x.name() == u"list-item"))
            --blocksLeft;
        if (blocksLeft < 0 || result.html.size() + pending >= 128000)
            truncated = true;
        return truncated;
    }

    static QString formatted(const Style& style, QStringView text)
    {
        // A single text node can be as large as the entire document.
        QString escaped = text.left(16000).toString().toHtmlEscaped();
        if (text.size() > 16000)
            escaped += u"…";
        return style.wrap(escaped);
    }
};

QString paragraphTag(int level)
{
    return level > 0 ? QStringLiteral("h%1").arg(qMin(level, 6)) : QStringLiteral("p");
}

struct WordPart {
    QString name;
    QString folder() const { return name.left(name.lastIndexOf('/') + 1); }
    QString relationships() const { return folder() + u"_rels/" + name.mid(folder().size()) + u".rels"; }

    Parts read(const QString& path) const
    {
        return readParts(path, {u"_rels/.rels"_s, name, relationships(), folder() + u"numbering.xml"}, folder() + u"media/");
    }
};

bool readWord(Document& doc, const WordPart& part)
{
    QHash<QString, QString> images, definitions;
    QSet<QString> bullets;
    parse(doc.parts.value(part.relationships()), [&](const QXmlStreamReader& x) {
        if (x.isStartElement() && x.name() == u"Relationship" && attr(x, u"TargetMode") != u"External") {
            const QString target = attr(x, u"Target");
            images.insert(attr(x, u"Id"), target.startsWith('/') ? target.mid(1) : QDir::cleanPath(part.folder() + target));
        }
    });
    QString id, abstract;
    int level = 0;
    parse(doc.parts.value(part.folder() + u"numbering.xml"), [&](const QXmlStreamReader& x) {
        if (!x.isStartElement())
            return;
        if (x.name() == u"abstractNum")
            abstract = attr(x, u"abstractNumId");
        else if (x.name() == u"lvl")
            level = attr(x, u"ilvl").toInt();
        else if (x.name() == u"numFmt" && attr(x, u"val") == u"bullet")
            bullets.insert(abstract + '/' + QString::number(level));
        else if (x.name() == u"num")
            id = attr(x, u"numId");
        else if (x.name() == u"abstractNumId")
            definitions.insert(id, attr(x, u"val"));
    });

    QString& html = doc.result.html;
    QString paragraph, list, previous, number;
    Style style;
    int heading = 0;
    bool body = false, found = false, text = false;
    auto closeList = [&] {
        if (!list.isEmpty())
            html += u"</" + list + '>';
        list.clear();
    };
    const bool ok = parse(doc.parts.value(part.name), [&](const QXmlStreamReader& x) {
        if (doc.full(x, paragraph.size())) {
            if (!paragraph.isEmpty()) {
                html += u"<p>" + paragraph + u"</p>";
                paragraph.clear();
            }
            return;
        }
        const auto n = x.name();
        if (n == u"body") {
            body = x.isStartElement();
            found |= body;
        } else if (!body) {
            return;
        } else if (x.isCharacters() && text) {
            paragraph += Document::formatted(style, x.text());
        } else if (n == u"t") {
            text = x.isStartElement();
        } else if (n == u"tbl" || n == u"tr" || n == u"tc") {
            closeList();
            doc.table(n, x.isStartElement());
        } else if (n == u"p" && x.isEndElement()) {
            if (number != previous)
                closeList();
            previous = number;
            QString tag = paragraphTag(heading);
            if (!number.isEmpty()) {
                if (list.isEmpty()) {
                    const QString key = definitions.value(number) + '/' + QString::number(level);
                    list = number.startsWith(u"ListBullet") || bullets.contains(key) ? u"ul"_s : u"ol"_s;
                    html += '<' + list + '>';
                }
                tag = u"li"_s;
            }
            html += '<' + tag + '>' + paragraph + u"</" + tag + '>';
        } else if (x.isStartElement()) {
            const QString val = attr(x, u"val");
            const bool enabled = val != u"0" && val != u"false" && val != u"none";
            if (n == u"p") {
                paragraph.clear();
                number.clear();
                heading = level = 0;
            } else if (n == u"pStyle" && val.startsWith(u"Heading", Qt::CaseInsensitive))
                heading = val.mid(7).toInt();
            else if (n == u"pStyle" && (val.startsWith(u"ListBullet") || val.startsWith(u"ListNumber")))
                number = val;
            else if (n == u"outlineLvl")
                heading = qBound(0, val.toInt(), 5) + 1;
            else if (n == u"numId" && enabled)
                number = val;
            else if (n == u"ilvl")
                level = val.toInt();
            else if (n == u"r")
                style = {};
            else if (n == u"b")
                style.bold = enabled;
            else if (n == u"i")
                style.italic = enabled;
            else if (n == u"u")
                style.underline = enabled;
            else if (n == u"br")
                paragraph += u"<br>";
            else if (n == u"tab")
                paragraph += u"&emsp;";
            else if (n == u"blip")
                paragraph += doc.image(images.value(attr(x, u"embed")));
        }
    });
    closeList();
    return ok && found;
}

bool readOdt(Document& doc)
{
    QHash<QString, Style> styles;
    QSet<QString> ordered;
    QString current, listStyle;
    auto readStyle = [&](const QXmlStreamReader& x) {
        if (!x.isStartElement())
            return;
        if (x.name() == u"style") {
            current = attr(x, u"name");
            styles[current] = styles.value(attr(x, u"parent-style-name"));
        } else if (x.name() == u"text-properties") {
            Style& s = styles[current];
            s.bold |= attr(x, u"font-weight") == u"bold";
            s.italic |= attr(x, u"font-style") == u"italic";
            const QString line = attr(x, u"text-underline-style");
            s.underline |= !line.isEmpty() && line != u"none";
        } else if (x.name() == u"list-style") {
            listStyle = attr(x, u"name");
        } else if (x.name() == u"list-level-style-number" && attr(x, u"level") == u"1") {
            ordered.insert(listStyle);
        }
    };
    parse(doc.parts.value(u"styles.xml"_s), readStyle);
    QString& html = doc.result.html;
    QList<QString> tags;
    QList<Style> active;
    bool body = false, found = false;
    const bool ok = parse(doc.parts.value(u"content.xml"_s), [&](const QXmlStreamReader& x) {
        if (doc.full(x))
            return;
        const auto n = x.name();
        const bool start = x.isStartElement();
        if (n == u"text" && (start || x.isEndElement())) {
            body = start && !found;
            found |= body;
        } else if (!body) {
            readStyle(x);
        } else if (x.isCharacters() && !active.isEmpty()) {
            html += Document::formatted(active.last(), x.text());
        } else if (start || x.isEndElement()) {
            if (n == u"p" || n == u"h" || n == u"span") {
                if (start) {
                    const Style s = styles.value(attr(x, u"style-name"));
                    Style inherited = active.isEmpty() ? Style{} : active.last();
                    active.append({s.bold || inherited.bold, s.italic || inherited.italic,
                                   s.underline || inherited.underline});
                } else {
                    active.removeLast();
                }
            }
            if (n == u"p" || n == u"h" || n == u"list" || n == u"list-item") {
                if (start) {
                    QString tag = paragraphTag(attr(x, u"outline-level").toInt());
                    if (n == u"list")
                        tag = ordered.contains(attr(x, u"style-name")) ? u"ol"_s : u"ul"_s;
                    else if (n == u"list-item")
                        tag = u"li"_s;
                    tags.append(tag);
                    html += '<' + tag + '>';
                } else {
                    html += u"</" + tags.takeLast() + '>';
                }
            } else if (start && n == u"image") {
                html += doc.image(attr(x, u"href"));
            } else if (start && n == u"line-break") {
                html += u"<br>";
            } else if (start && n == u"tab") {
                html += u"&emsp;";
            } else if (start && n == u"s") {
                html += QString(qBound(1, attr(x, u"c").toInt(), 64), QChar::Nbsp);
            } else {
                doc.table(n, start);
            }
        }
    });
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
    Document doc{parts, {}, {}};
    if (!(word ? readWord(doc, part) : readOdt(doc)))
        doc.result.error = QObject::tr("Cannot preview this document. It may be damaged, encrypted or too large.");
    else if (doc.truncated)
        doc.result.html += u"<p>…</p>";
    return std::move(doc.result);
}

}  // namespace tandem
