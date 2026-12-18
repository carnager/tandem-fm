#pragma once

#include <QBuffer>
#include <QImageReader>
#include <QXmlStreamReader>

namespace tandem::office {

inline QString attr(const QXmlStreamReader& xml, QStringView name)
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

inline qreal length(QStringView value)
{
    if (value.size() < 3)
        return 0;
    const auto unit = value.right(2);
    const qreal factor = unit == u"cm" ? 72 / 2.54 : unit == u"mm" ? 72 / 25.4 : unit == u"in" ? 72 :
                         unit == u"pt" ? 1 : unit == u"px" ? 0.75 : 0;
    return qBound(-144., value.chopped(2).toDouble() * factor, 2400.);
}

inline QImage picture(const QByteArray& data, int& pixelsLeft)
{
    QBuffer buffer;
    buffer.setData(data);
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
    return picture;
}

}  // namespace tandem::office
