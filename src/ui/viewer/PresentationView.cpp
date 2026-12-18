#include "ui/viewer/PresentationView.h"

#include "core/OfficeArchive.h"
#include "ui/Theme.h"
#include "ui/viewer/OfficeXml.h"
#include "ui/viewer/Previewers.h"

#include "core/Util.h"

#include <QPointer>
#include <QDir>
#include <QKeyEvent>
#include <QPainter>
#include <QTabBar>
#include <algorithm>

namespace tandem {
namespace {

using namespace Qt::StringLiterals;
using office::attr;
using office::length;
using office::parse;

QHash<QString, QString> relationships(const OfficeArchive& doc, const QString& part, QString* parent = nullptr)
{
    const auto folder = part.left(part.lastIndexOf('/') + 1);
    QHash<QString, QString> links;
    parse(doc.parts.value(folder + u"_rels/" + part.mid(folder.size()) + u".rels"), [&](const QXmlStreamReader& x) {
        if (!x.isStartElement() || x.name() != u"Relationship" || attr(x, u"TargetMode") == u"External")
            return;
        const auto target = attr(x, u"Target");
        const auto path = QDir::cleanPath(target.startsWith('/') ? target.mid(1) : folder + target);
        links.insert(attr(x, u"Id"), path);
        const auto type = attr(x, u"Type");
        if (parent && (type.endsWith(u"/slideLayout") || type.endsWith(u"/slideMaster")))
            *parent = path;
    });
    return links;
}

bool showMaster(const QXmlStreamReader& x)
{
    const auto value = attr(x, u"showMasterSp");
    return value != u"0" && value != u"false";
}

void readGeometry(const QXmlStreamReader& x, Presentation::Shape& shape, const QHash<QString, QString>& links)
{
    const auto n = x.name();
    if (n == u"off")
        shape.bounds.moveTo(attr(x, u"x").toInt(), attr(x, u"y").toInt());
    else if (n == u"ext" && !attr(x, u"cx").isEmpty())
        shape.bounds.setSize(QSizeF(attr(x, u"cx").toInt(), attr(x, u"cy").toInt()));
    else if (n == u"blip")
        shape.picturePath = links.value(attr(x, u"embed"));
    else if (n == u"stretch")
        shape.stretch = true;
    else if (n == u"xfrm") {
        const auto enabled = [&](QStringView key) {
            const auto v = attr(x, key);
            return v == u"1" || v == u"true";
        };
        shape.flipX = enabled(u"flipH");
        shape.flipY = enabled(u"flipV");
    } else if (n == u"srcRect") {
        const auto crop = [&](QStringView key) { return attr(x, key).toInt() / 100000.; };
        shape.source = QRectF(0, 0, 1, 1).adjusted(crop(u"l"), crop(u"t"), -crop(u"r"), -crop(u"b"));
    }
}

struct Layout {
    QRectF number;
    Presentation::Shape background;
    Presentation::Slide pictures;
};

struct Reader {
    const OfficeArchive& doc;
    Presentation& deck;
    QHash<QString, QSizeF> masters;
    QHash<QString, Layout> layouts;
    int charsLeft = 250000;
    bool truncated = false;

    bool keepPicture(const QString& path)
    {
        if (path.isEmpty() || !doc.parts.contains(path))
            return false;
        deck.pictures.insert(path, doc.parts.value(path));
        return true;
    }

    Layout readLayout(const QString& part, bool master = false)
    {
        if (part.isEmpty() || !doc.parts.contains(part))
            return {};
        if (layouts.contains(part))
            return layouts.value(part);
        QString parent;
        const auto links = relationships(doc, part, &parent);
        Layout result;
        if (!master)
            result = readLayout(parent, true);
        Presentation::Shape shape;
        QString container;
        bool number = false, placeholder = false;
        parse(doc.parts.value(part), [&](const QXmlStreamReader& x) {
            const auto n = x.name();
            if (x.isStartElement()) {
                if (n == u"sldLayout" && !showMaster(x))
                    result.pictures.clear();
                if (container.isEmpty() && (n == u"bg" || n == u"pic" || n == u"sp")) {
                    container = n.toString();
                    shape = {};
                    number = placeholder = false;
                } else if (n == u"ph") {
                    placeholder = true;
                    number = attr(x, u"type") == u"sldNum";
                } else if (!container.isEmpty())
                    readGeometry(x, shape, links);
            } else if (x.isEndElement() && !container.isEmpty() && n == container) {
                if (number && !shape.bounds.isEmpty())
                    result.number = shape.bounds;
                if (n == u"bg") {
                    result.background = {};
                    if (keepPicture(shape.picturePath))
                        result.background = shape;
                } else if (!placeholder && !shape.bounds.isEmpty() && keepPicture(shape.picturePath)) {
                    if (result.pictures.size() < 128)
                        result.pictures.append(shape);
                    else
                        truncated = true;
                }
                container.clear();
            }
        });
        layouts.insert(part, result);
        return result;
    }

    bool readSlides(const QString& part)
    {
        QString layout;
        const auto links = doc.pptx ? relationships(doc, part, &layout) : QHash<QString, QString>();
        auto inherited = readLayout(layout);
        bool page = false, notes = false, paragraph = false, text = false;
        bool runProperties = false, solidFill = false;
        bool number = false, table = false;
        QVector<qreal> columns, rows;
        int column = 0;
        QRectF cellGrid;
        Presentation::Shape shape;
        QString container;
        auto finish = [&] {
            auto& slide = deck.slides.last();
            if (container == u"bg") {
                inherited.background = {};
                if (keepPicture(shape.picturePath))
                    inherited.background = shape;
                shape = {};
                container.clear();
                return;
            }
            if (number && shape.bounds.isEmpty()) {
                shape.bounds = inherited.number;
                if (shape.bounds.isEmpty())
                    shape.bounds = QRectF(deck.size.width() * .88, deck.size.height() * .91,
                                          deck.size.width() * .08, deck.size.height() * .05);
            }
            number = table = false;
            if (!keepPicture(shape.picturePath))
                shape.picturePath.clear();
            if (!shape.text.isEmpty() || !shape.picturePath.isEmpty() || !shape.cells.isEmpty()) {
                if (slide.size() < 128) {
                    slide.append(std::move(shape));
                } else
                    truncated = true;
            }
            shape = {};
            container.clear();
        };
        return parse(doc.parts.value(part), [&](const QXmlStreamReader& x) {
            const auto n = x.name();
            const bool start = x.isStartElement();
            if (n == u"notes")
                notes = start;
            if (notes)
                return;
            if (n == (doc.pptx ? u"sld" : u"page")) {
                if (start) {
                    if (doc.pptx && !showMaster(x))
                        inherited.pictures.clear();
                    if (!doc.pptx && deck.slides.isEmpty())
                        deck.size = masters.value(attr(x, u"master-page-name"), deck.size);
                    page = deck.slides.size() < 256;
                    if (page)
                        deck.slides.emplaceBack();
                    else
                        truncated = true;
                } else if (page) {
                    finish();
                    if (doc.pptx) {
                        auto& slide = deck.slides.last();
                        if (!inherited.pictures.isEmpty())
                            slide = inherited.pictures + slide;
                        auto& background = inherited.background;
                        if (!background.picturePath.isEmpty()) {
                            background.bounds = QRectF(QPointF(), deck.size);
                            background.stretch = true;
                            slide.prepend(background);
                        }
                    }
                    page = false;
                }
                return;
            }
            if (!page)
                return;
            if (start && container.isEmpty() &&
                ((doc.pptx && n == u"bg") || n == u"sp" || n == u"pic" || n == u"graphicFrame" || n == u"frame" || n == u"custom-shape" ||
                 n == u"rect")) {
                finish();
                container = n.toString();
                if (!doc.pptx) {
                    shape.bounds = QRectF(length(attr(x, u"x")), length(attr(x, u"y")), length(attr(x, u"width")),
                                          length(attr(x, u"height")));
                    shape.title = attr(x, u"class") == u"title";
                }
            } else if (x.isEndElement() && !container.isEmpty() && n == container) {
                finish();
            } else if (start && n == u"ph") {
                const auto type = attr(x, u"type");
                number = doc.pptx && type == u"sldNum";
                shape.title = type == u"title" || type == u"ctrTitle";
            } else if (doc.pptx && container == u"graphicFrame" && n == u"tbl") {
                table = start;
                if (start) {
                    cellGrid = {};
                    shape.cells.clear();
                    columns = {0};
                    rows = {0};
                } else {
                    // Convert grid indices after all row heights are known, including merged cells.
                    for (auto& cell : shape.cells) {
                        const auto grid = cell.bounds;
                        const int right = qMin(int(grid.right()), int(columns.size()) - 1);
                        const int bottom = qMin(int(grid.bottom()), int(rows.size()) - 1);
                        const QPointF origin(columns[int(grid.x())] / columns.last(), rows[int(grid.y())] / rows.last());
                        cell.bounds = QRectF(origin, QPointF(columns[right] / columns.last(), rows[bottom] / rows.last()));
                    }
                }
            } else if (table && start && n == u"gridCol") {
                columns.append(columns.last() + qMax(1, attr(x, u"w").toInt()));
            } else if (table && start && n == u"tr") {
                column = 0;
                rows.append(rows.last() + qMax(1, attr(x, u"h").toInt()));
            } else if (table && n == u"tc") {
                if (start) {
                    shape.text.clear();
                    const auto merged = [&](QStringView key) {
                        const auto value = attr(x, key);
                        return value == u"1" || value == u"true";
                    };
                    cellGrid = {};
                    if (shape.cells.size() >= 1024 || column + 1 >= columns.size() || rows.size() < 2)
                        truncated = true;
                    else if (!merged(u"hMerge") && !merged(u"vMerge"))
                        cellGrid = QRectF(column, rows.size() - 2, qBound(1, attr(x, u"gridSpan").toInt(), 1024),
                                          qBound(1, attr(x, u"rowSpan").toInt(), 1024));
                    ++column;
                } else {
                    if (!cellGrid.isEmpty())
                        shape.cells.append({cellGrid, std::move(shape.text)});
                    cellGrid = {};
                    shape.text.clear();
                }
            } else if (doc.pptx && n == u"rPr") {
                runProperties = start;
            } else if (runProperties && n == u"solidFill") {
                solidFill = start;
            } else if (start && solidFill && shape.title && !shape.titleColor.isValid() && n == u"srgbClr") {
                const auto rgb = attr(x, u"val");
                if (rgb.size() == 6)
                    shape.titleColor = QColor('#' + rgb);
            } else if (start && n == u"image") {
                shape.picturePath = QDir::cleanPath(attr(x, u"href"));
            } else if (n == u"p" || n == u"h") {
                paragraph = start;
                if (start && !shape.text.isEmpty())
                    shape.text += '\n';
            } else if (n == u"t") {
                text = start;
            } else if (start && paragraph && (n == u"br" || n == u"line-break")) {
                shape.text += '\n';
            } else if (start && paragraph && n == u"s") {
                shape.text += QString(qBound(1, attr(x, u"c").toInt(), 64), ' ');
            } else if (x.isCharacters() && paragraph && (!doc.pptx || text)) {
                const int count = qMin<int>(qMin(charsLeft, qMax(0, 8192 - int(shape.text.size()))), x.text().size());
                shape.text += x.text().left(count);
                charsLeft -= count;
                if (count < x.text().size())
                    truncated = true;
            } else if (start && doc.pptx && !container.isEmpty()) {
                readGeometry(x, shape, links);
            }
        });
    }

    bool read()
    {
        if (!doc.pptx) {
            deck.size = {720, 540};
            // Handouts and notes can have different layouts from the slides.
            QHash<QString, QSizeF> layouts;
            QString layout;
            parse(doc.parts.value(u"styles.xml"_s), [&](const QXmlStreamReader& x) {
                if (!x.isStartElement())
                    return;
                if (x.name() == u"page-layout")
                    layout = attr(x, u"name");
                else if (x.name() == u"page-layout-properties") {
                    const QSizeF size(length(attr(x, u"page-width")), length(attr(x, u"page-height")));
                    if (!size.isEmpty())
                        layouts.insert(layout, size);
                } else if (x.name() == u"master-page") {
                    masters.insert(attr(x, u"name"), layouts.value(attr(x, u"page-layout-name"), deck.size));
                }
            });
            return readSlides(doc.name);
        }
        deck.size = {9144000, 6858000};
        const auto links = relationships(doc, doc.name);
        QStringList parts;
        if (!parse(doc.parts.value(doc.name), [&](const QXmlStreamReader& x) {
                if (!x.isStartElement())
                    return;
                if (x.name() == u"sldSz") {
                    const QSizeF size(attr(x, u"cx").toInt(), attr(x, u"cy").toInt());
                    if (!size.isEmpty())
                        deck.size = size;
                } else if (x.name() == u"sldId") {
                    // Both the numeric slide id and the relationship have local name "id".
                    for (const auto& a : x.attributes()) {
                        if (a.name() != u"id" || a.namespaceUri().isEmpty())
                            continue;
                        const auto path = links.value(a.value().toString());
                        if (parts.size() < 256 && doc.parts.contains(path) && !parts.contains(path))
                            parts.append(path);
                        else
                            truncated = true;
                    }
                }
            }))
            return false;
        for (const auto& part : parts)
            if (!readSlides(part))
                return false;
        return true;
    }
};
} // namespace

RichPreview presentationPreview(const QString& path)
{
    RichPreview result;
    const auto doc = OfficeArchive::read(path, OfficeArchive::Preview);
    auto deck = std::make_shared<Presentation>();
    Reader reader{doc, *deck, {}, {}};
    if (!reader.read() || deck->slides.isEmpty())
        result.error = QObject::tr("Cannot preview this document. It may be damaged, encrypted or too large.");
    else {
        if (reader.truncated)
            result.info = QObject::tr("Only part of this presentation is shown.");
        result.presentation = std::move(deck);
    }
    return result;
}

PresentationView::PresentationView(QWidget* parent) : QWidget(parent), tabs(new QTabBar(this))
{
    setFocusPolicy(Qt::StrongFocus);
    tabs->setExpanding(false);
    tabs->setFocusPolicy(Qt::NoFocus);
    connect(tabs, &QTabBar::currentChanged, this, &PresentationView::render);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &PresentationView::render);
}

void PresentationView::showPreview(std::shared_ptr<const Presentation> presentation)
{
    deck = std::move(presentation);
    const QSignalBlocker blocker(tabs);
    while (tabs->count())
        tabs->removeTab(0);
    for (int i = 0; i < deck->slides.size(); ++i)
        tabs->addTab(QString::number(i + 1));
    render();
}

void PresentationView::resizeEvent(QResizeEvent*)
{
    const int h = tabs->sizeHint().height();
    tabs->setGeometry(0, height() - h, width(), h);
}

void PresentationView::keyPressEvent(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Up:
    case Qt::Key_PageUp:
        tabs->setCurrentIndex(qMax(0, tabs->currentIndex() - 1));
        break;
    case Qt::Key_Right:
    case Qt::Key_Down:
    case Qt::Key_PageDown:
        tabs->setCurrentIndex(qMin(tabs->count() - 1, tabs->currentIndex() + 1));
        break;
    case Qt::Key_Home:
        tabs->setCurrentIndex(0);
        break;
    case Qt::Key_End:
        tabs->setCurrentIndex(tabs->count() - 1);
        break;
    default:
        QWidget::keyPressEvent(event);
    }
}

Presentation::Slide Presentation::visibleSlide(int index, const QColor& paper) const
{
    // Some exports put a light and a dark title in the same box. Recolouring
    // both as document text would make the otherwise invisible one show through.
    Slide result;
    for (const auto& shape : slides[index]) {
        if (shape.title && shape.titleColor.isValid() && !shape.bounds.isEmpty() && shape.picturePath.isEmpty()) {
            auto other = std::find_if(result.begin(), result.end(), [&](const Shape& item) {
                return item.title && item.titleColor.isValid() && item.bounds == shape.bounds && item.picturePath.isEmpty();
            });
            if (other != result.end()) {
                const auto contrast = [&](const QColor& c) { return qAbs(qGray(c.rgb()) - qGray(paper.rgb())); };
                if (contrast(shape.titleColor) > contrast(other->titleColor))
                    *other = shape;
                continue;
            }
        }
        result.append(shape);
    }
    return result;
}

static void drawTable(QPainter& p, const QRectF& box, const QVector<Presentation::Cell>& cells, QFont font)
{
    QTransform grid;
    grid.translate(box.x(), box.y());
    grid.scale(box.width(), box.height());
    const qreal padding = qMin(6., box.width() * .015);
    const auto content = [&](const Presentation::Cell& cell) {
        return grid.mapRect(cell.bounds).adjusted(padding, 1, -padding, -1);
    };
    const int flags = Qt::TextWordWrap | Qt::AlignVCenter | Qt::AlignLeft;
    // Keep a consistent type size across rows and columns.
    int size = qMax(6, qRound(p.device()->height() * .032));
    font.setPixelSize(size);
    p.save();
    p.setFont(font);
    for (const auto& cell : cells) {
        const auto area = content(cell);
        if (area.isEmpty() || cell.text.isEmpty())
            continue;
        while (size > 6) {
            const auto used = p.boundingRect(area, flags, cell.text);
            if (used.width() <= area.width() && used.height() <= area.height())
                break;
            font.setPixelSize(--size);
            p.setFont(font);
        }
    }
    const auto ink = p.pen();
    auto line = ink.color();
    line.setAlphaF(.25);
    for (const auto& cell : cells) {
        p.setPen(line);
        p.drawRect(grid.mapRect(cell.bounds));
        p.setPen(ink);
        const auto area = content(cell);
        if (!area.isEmpty())
            p.drawText(area, flags, cell.text);
    }
    p.restore();
}

static QImage renderSlide(const Presentation& deck, int index, QFont font, QColor base, QColor text)
{
    const QSize size = deck.size.scaled(1600, 1200, Qt::KeepAspectRatio).toSize();
    if (size.isEmpty())
        return {};
    QImage output(size, QImage::Format_RGB32);
    output.fill(base);
    QPainter p(&output);
    const QRectF page(output.rect());
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setPen(text);
    const auto slide = deck.visibleSlide(index, base);
    // Decode only the current slide so earlier slides cannot exhaust its pixel budget.
    int pixelsLeft = 4000000;
    QHash<QString, QImage> pictures;
    // Placeholders often inherit positions from a master. Give each missing box a row.
    int missing = 0, row = 0;
    for (const auto& shape : slide)
        missing += shape.bounds.isEmpty();
    const qreal scale = page.width() / deck.size.width();
    for (const auto& shape : slide) {
        QRectF box(shape.bounds.topLeft() * scale, shape.bounds.size() * scale);
        if (shape.bounds.isEmpty()) {
            const qreal h = page.height() * .9 / missing;
            box = QRectF(page.width() * .05, page.height() * .05 + h * row++, page.width() * .9, h);
        }
        box.translate(page.topLeft());
        if (!shape.cells.isEmpty() && box.intersects(page))
            drawTable(p, box, shape.cells, font);
        if (!box.intersects(page))
            continue;
        if (!shape.picturePath.isEmpty()) {
            const auto& path = shape.picturePath;
            auto picture = pictures.value(path);
            if (!pictures.contains(path)) {
                // A full cache must not hide the rest of the slide.
                int limit = 800 * 800;
                picture = office::picture(deck.pictures.value(path), limit);
                const int pixels = picture.width() * picture.height();
                if (pictures.size() < 64 && pixels <= pixelsLeft) {
                    pictures.insert(path, picture);
                    pixelsLeft -= pixels;
                }
            }
            if (!picture.isNull() && !shape.source.isEmpty()) {
                const auto source = QTransform::fromScale(picture.width(), picture.height()).mapRect(shape.source);
                QRectF image = box;
                if (!shape.stretch) {
                    image.setSize(source.size().scaled(box.size(), Qt::KeepAspectRatio));
                    image.moveCenter(box.center());
                }
                p.save();
                p.translate(image.center());
                p.scale(shape.flipX ? -1 : 1, shape.flipY ? -1 : 1);
                image.moveCenter(QPointF());
                p.drawImage(image, picture, source);
                p.restore();
            }
        }
        box = box.intersected(page);
        if (shape.text.isEmpty())
            continue;
        QFont f = font;
        f.setBold(shape.title);
        const int flags = Qt::TextWordWrap | Qt::AlignVCenter | (shape.title ? Qt::AlignHCenter : Qt::AlignLeft);
        int size = qMax(6, qRound(page.height() * (shape.title ? .065 : .043)));
        for (;;) {
            f.setPixelSize(size);
            p.setFont(f);
            if (size <= 6 || p.boundingRect(box, flags, shape.text).height() <= box.height())
                break;
            size = qMax(6, size * 4 / 5);
        }
        p.drawText(box, flags, shape.text);
    }
    p.end();
    return output;
}

void PresentationView::render()
{
    const int index = tabs->currentIndex();
    if (!deck || index < 0)
        return;
    current = {};
    update();
    QPointer<PresentationView> self(this);
    mediaPool()->start([self, gen = ++generation, presentation = deck, index, font = font(),
                        base = theme().imageBackground, text = theme().documentText()] {
        auto image = renderSlide(*presentation, index, font, base, text);
        postToUi([self, gen, image = std::move(image)] {
            if (self && self->generation == gen) {
                self->current = image;
                self->update();
            }
        });
    });
}

void PresentationView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), theme().imageBackground);
    const QRect room = QRect(0, 0, width(), tabs->y()).adjusted(8, 8, -8, -8);
    if (room.isEmpty() || current.isNull())
        return;
    QRect page(QPoint(), current.size().scaled(room.size(), Qt::KeepAspectRatio));
    page.moveCenter(room.center());
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(page, current);
}
} // namespace tandem
