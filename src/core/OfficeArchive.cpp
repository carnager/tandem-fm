#include "core/OfficeArchive.h"

#include "core/OfficeInput.h"
#include "core/Spreadsheet.h"
#include "core/Util.h"

#include <QDir>
#include <QSet>
#include <QXmlStreamReader>
#include <archive.h>
#include <archive_entry.h>
#include <memory>

namespace tandem {
namespace {

using namespace Qt::StringLiterals;

QString attribute(const QXmlStreamReader& xml, QStringView name)
{
    for (const auto& a : xml.attributes())
        if (a.name() == name)
            return a.value().left(1024).toString();
    return {};
}

QString mainPart(const QByteArray& data, const std::atomic<bool>* cancel)
{
    QXmlStreamReader xml(data);
    while (!xml.atEnd() && !(cancel && cancel->load())) {
        xml.readNext();
        if (xml.isDTD())
            break;
        if (!xml.isStartElement() || xml.name() != u"Relationship" ||
            !attribute(xml, u"Type").endsWith(u"/officeDocument") || attribute(xml, u"TargetMode") == u"External")
            continue;
        QString target = QDir::cleanPath(attribute(xml, u"Target"));
        if (target.startsWith('/'))
            target.remove(0, 1);
        return target;
    }
    return {};
}

void readParts(OfficeArchive& doc, const QString& path, OfficeArchive::Purpose purpose, const std::atomic<bool>* cancel)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> zip(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(zip.get());
    if (archive_read_open_filename(zip.get(), toNative(path).constData(), 65536) != ARCHIVE_OK)
        return;

    const QString folder = doc.folder();
    const QString media = (doc.word || doc.pptx) ? folder + u"media/" : u"Pictures/"_s;
    const QString header = folder + u"header";
    const QString footer = folder + u"footer";
    QSet<QString> xmlNames{doc.name};
    if (doc.pptx || doc.xlsx) {
        xmlNames << u"_rels/.rels"_s << doc.relationships();
        if (doc.xlsx)
            xmlNames << folder + u"sharedStrings.xml" << folder + u"styles.xml";
    } else if (doc.word) {
        xmlNames << u"_rels/.rels"_s << folder + u"footnotes.xml" << folder + u"endnotes.xml";
        if (purpose == OfficeArchive::Preview)
            xmlNames << doc.relationships() << folder + u"styles.xml" << folder + u"numbering.xml";
    } else if (!doc.spreadsheet && (!doc.presentation || purpose == OfficeArchive::Preview)) {
        xmlNames << u"styles.xml"_s;  // ODT keeps headers and footers here.
    }

    int xmlLeft = (purpose == OfficeArchive::Preview ? 8 : 32) * 1024 * 1024;
    int imagesLeft = 12 * 1024 * 1024;
    archive_entry* entry;
    for (int i = 0; i < 4096; ++i) {
        if ((cancel && cancel->load()) || archive_read_next_header(zip.get(), &entry) != ARCHIVE_OK)
            break;
        const QString name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        const bool picture = !doc.spreadsheet && purpose == OfficeArchive::Preview && name.startsWith(media);
        const bool pageText = doc.word && name.endsWith(u".xml") && (name.startsWith(header) || name.startsWith(footer));
        const bool layout = doc.pptx && purpose == OfficeArchive::Preview &&
                            (name.startsWith(folder + u"slideLayouts/") || name.startsWith(folder + u"slideMasters/"));
        const bool child = (doc.pptx && (name.startsWith(folder + u"slides/") || layout) &&
                           (name.endsWith(u".xml") || (purpose == OfficeArchive::Preview && name.endsWith(u".rels")))) ||
                           (doc.xlsx && name.startsWith(folder + u"worksheets/") && name.endsWith(u".xml"));
        if ((!picture && !child && !pageText && !xmlNames.contains(name)) || archive_entry_filetype(entry) != AE_IFREG)
            continue;
        const auto size = archive_entry_size(entry);
        int& left = picture ? imagesLeft : xmlLeft;
        if (size <= 0 || size > left || archive_entry_is_encrypted(entry))
            continue;
        left -= int(size);
        QByteArray data(size, Qt::Uninitialized);
        qsizetype pos = 0;
        while (pos < size) {
            if (cancel && cancel->load())
                return;
            const auto n = archive_read_data(zip.get(), data.data() + pos, qMin<qsizetype>(size - pos, 65536));
            if (n <= 0)
                break;
            pos += n;
        }
        if (pos == size)
            doc.parts.insert(name, std::move(data));
    }
}

// Formatting can split a single word across several text runs. Only paragraph
// and line boundaries interrupt a match. Never search XML attributes or fields.
bool matchesXml(const QByteArray& data, bool word, const QString& query, Qt::CaseSensitivity cs,
                const std::atomic<bool>* cancel)
{
    QXmlStreamReader xml(data);
    QString line;
    int depth = 0, paragraph = 0, skipped = 0;
    bool text = false;
    while (!xml.atEnd()) {
        if (cancel && cancel->load())
            return false;
        xml.readNext();
        const auto n = xml.name();
        if (xml.isDTD())
            return false;
        if (xml.isStartElement()) {
            if (++depth > 64)
                return false;
            if (skipped)
                continue;
            if (n == u"del" || n == u"tracked-changes" || n == u"annotation" || n == u"binary-data") {
                skipped = depth;
                continue;
            }
            if (n == u"p" || (!word && n == u"h")) {
                if (line.contains(query, cs))
                    return true;
                line.clear();
                ++paragraph;
            } else if (n == u"t") {
                text = true;
            } else if (paragraph && n == u"tab") {
                line += '\t';
            } else if (!word && paragraph && n == u"s") {
                line += QString(qBound(1, attribute(xml, u"c").toInt(), 64), ' ');
            } else if (n == u"br" || n == u"line-break") {
                if (line.contains(query, cs))
                    return true;
                line.clear();
            }
        } else if (xml.isEndElement()) {
            if (skipped) {
                if (depth == skipped)
                    skipped = 0;
            } else if (n == u"t") {
                text = false;
            } else if (n == u"p" || (!word && n == u"h")) {
                if (line.contains(query, cs))
                    return true;
                line.clear();
                --paragraph;
            }
            --depth;
        } else if (!skipped && paragraph && xml.isCharacters() && (!word || text)) {
            line += xml.text();
        }
        // Keep only enough overlap for a match straddling the next run.
        if (line.size() > 65536 + query.size()) {
            if (line.contains(query, cs))
                return true;
            line = line.right(query.size());
        }
    }
    return false;
}

}  // namespace

OfficeArchive OfficeArchive::read(const QString& path, Purpose purpose, const std::atomic<bool>* cancel)
{
    OfficeArchive doc;
    doc.word = path.endsWith(u".docx", Qt::CaseInsensitive);
    doc.xlsx = path.endsWith(u".xlsx", Qt::CaseInsensitive);
    doc.spreadsheet = doc.xlsx || path.endsWith(u".ods", Qt::CaseInsensitive);
    doc.pptx = path.endsWith(u".pptx", Qt::CaseInsensitive);
    doc.presentation = doc.pptx || path.endsWith(u".odp", Qt::CaseInsensitive);
    doc.name = doc.xlsx ? u"xl/workbook.xml"_s : doc.pptx ? u"ppt/presentation.xml"_s : doc.word ? u"word/document.xml"_s : u"content.xml"_s;
    readParts(doc, path, purpose, cancel);
    if ((doc.word || doc.pptx || doc.xlsx) && !(cancel && cancel->load())) {
        const QString target = mainPart(doc.parts.take(u"_rels/.rels"_s), cancel);
        if (!target.isEmpty() && target != doc.name) {
            doc.parts.clear();
            doc.name = target;
            readParts(doc, path, purpose, cancel);
            doc.parts.remove(u"_rels/.rels"_s);
        }
    }
    return doc;
}

bool officeContains(const QString& path, const QString& query, Qt::CaseSensitivity cs, const std::atomic<bool>* cancel)
{
    const OfficeInput input(path, OfficeArchive::Search, cancel);
    if (input.path.isEmpty())
        return false;
    const auto doc = OfficeArchive::read(input.path, OfficeArchive::Search, cancel);
    if (!doc.parts.contains(doc.name))
        return false;
    if (doc.pptx) {
        for (auto it = doc.parts.cbegin(); it != doc.parts.cend(); ++it)
            if (it.key().startsWith(doc.folder() + u"slides/") && it.key().endsWith(u".xml") &&
                matchesXml(it.value(), true, query, cs, cancel))
                return true;
        return false;
    }
    if (doc.spreadsheet)
        return spreadsheetContains(doc, query, cs, cancel);
    for (const auto& data : doc.parts)
        if (matchesXml(data, doc.word, query, cs, cancel))
            return true;
    return false;
}

}  // namespace tandem
