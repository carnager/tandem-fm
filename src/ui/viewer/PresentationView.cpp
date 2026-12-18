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

QHash<QString, QString> relationships(const OfficeArchive& doc, const QString& part)
{
    const auto folder = part.left(part.lastIndexOf('/') + 1);
    QHash<QString, QString> links;
    parse(doc.parts.value(folder + u"_rels/" + part.mid(folder.size()) + u".rels"), [&](const QXmlStreamReader& x) {
        if (!x.isStartElement() || x.name() != u"Relationship" || attr(x, u"TargetMode") == u"External")
            return;
        const auto target = attr(x, u"Target");
        links.insert(attr(x, u"Id"), QDir::cleanPath(target.startsWith('/') ? target.mid(1) : folder + target));
    });
    return links;
}

struct Reader {
    const OfficeArchive& doc;
    Presentation& deck;
    QHash<QString, QImage> pictures;
    QHash<QString, QSizeF> masters;
    int pixelsLeft = 4000000;
    int charsLeft = 250000;
    bool truncated = false;

    QImage picture(const QString& path)
    {
        if (pictures.contains(path))
            return pictures.value(path);
        if (!doc.parts.contains(path) || pictures.size() >= 64 || pixelsLeft <= 0)
            return {};
        const auto image = office::picture(doc.parts.value(path), pixelsLeft);
        pictures.insert(path, image);
        return image;
    }

    bool readSlides(const QString& part)
    {
        const auto links = doc.pptx ? relationships(doc, part) : QHash<QString, QString>();
        bool page = false, notes = false, paragraph = false, text = false;
        bool runProperties = false, solidFill = false;
        Presentation::Shape shape;
        QString container;
        auto finish = [&] {
            auto& slide = deck.slides.last();
            if (!shape.text.isEmpty() || !shape.picture.isNull()) {
                if (slide.size() < 128)
                    slide.append(std::move(shape));
                else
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
                    if (!doc.pptx && deck.slides.isEmpty())
                        deck.size = masters.value(attr(x, u"master-page-name"), deck.size);
                    page = deck.slides.size() < 256;
                    if (page)
                        deck.slides.emplaceBack();
                    else
                        truncated = true;
                } else if (page) {
                    finish();
                    page = false;
                }
                return;
            }
            if (!page)
                return;
            if (start && container.isEmpty() &&
                (n == u"sp" || n == u"pic" || n == u"graphicFrame" || n == u"frame" || n == u"custom-shape" ||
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
                shape.title = type == u"title" || type == u"ctrTitle";
            } else if (doc.pptx && n == u"rPr") {
                runProperties = start;
            } else if (runProperties && n == u"solidFill") {
                solidFill = start;
            } else if (start && solidFill && shape.title && !shape.titleColor.isValid() && n == u"srgbClr") {
                const auto rgb = attr(x, u"val");
                if (rgb.size() == 6)
                    shape.titleColor = QColor('#' + rgb);
            } else if (start && doc.pptx && n == u"off") {
                shape.bounds.moveTo(attr(x, u"x").toInt(), attr(x, u"y").toInt());
            } else if (start && doc.pptx && n == u"ext" && !attr(x, u"cx").isEmpty()) {
                shape.bounds.setSize(QSizeF(attr(x, u"cx").toInt(), attr(x, u"cy").toInt()));
            } else if (start && n == u"blip") {
                shape.picture = picture(links.value(attr(x, u"embed")));
            } else if (start && n == u"image") {
                shape.picture = picture(QDir::cleanPath(attr(x, u"href")));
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
        if (shape.title && shape.titleColor.isValid() && !shape.bounds.isEmpty() && shape.picture.isNull()) {
            auto other = std::find_if(result.begin(), result.end(), [&](const Shape& item) {
                return item.title && item.titleColor.isValid() && item.bounds == shape.bounds && item.picture.isNull();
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
        box = box.intersected(page);
        if (box.isEmpty())
            continue;
        if (!shape.picture.isNull()) {
            QRectF image(QPointF(), shape.picture.size().scaled(box.size().toSize(), Qt::KeepAspectRatio));
            image.moveCenter(box.center());
            p.drawImage(image, shape.picture);
        }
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
