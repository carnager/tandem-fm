#pragma once

#include "ui/Theme.h"

#include <QAbstractButton>
#include <QLabel>
#include <QPainter>
#include <QStringList>
#include <QStyle>
#include <QStyleOption>

namespace tandem {

// Bottom bar button: the key in a solid accent cell, the command in bold
// capitals, and an optional detail ("F5  Copy 4  → Projects").
class KeyButton : public QAbstractButton {
public:
    KeyButton(const QString& keys, const QString& label, QWidget* parent)
        : QAbstractButton(parent), m_keys(splitKeys(keys)), m_label(label)
    {
        setObjectName(QStringLiteral("fkey-") + keys);
        setAccessibleName(label);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    // In the selection bar / preview: a framed block with key caps.
    void setBoxed(bool boxed, bool primary = false)
    {
        m_boxed = boxed;
        m_primary = primary;
        updateGeometry();
        update();
    }
    // Compact bottom-bar block, for smaller windows like the file picker.
    void setCompact(bool compact)
    {
        if (m_compact == compact)
            return;
        m_compact = compact;
        updateGeometry();
        update();
    }
    QString keys() const { return m_keys.join(QLatin1Char('+')); }
    void setKeys(const QString& keys)
    {
        const QStringList k = splitKeys(keys);
        if (k == m_keys)
            return;
        m_keys = k;
        updateGeometry();
        update();
    }
    void setText(const QString& label, const QString& detail = {})
    {
        if (label == m_label && detail == m_detail)
            return;
        m_label = label;
        m_detail = detail;
        setAccessibleName(text());  // what screen readers (and tests) read
        updateGeometry();
        update();
    }
    QSize sizeHint() const override
    {
        const QFontMetrics fm(font());
        if (!m_boxed) {
            const QFontMetrics lfm(labelFont());
            const int detail = m_detail.isEmpty() ? 0 : fm.horizontalAdvance(QLatin1Char(' ') + m_detail);
            const int pad = m_compact ? 14 : 22;
            const int vpad = m_compact ? 10 : 14;
            return {blockKeyWidth() + lfm.horizontalAdvance(m_label) + detail + pad, lfm.height() + vpad};
        }
        const int cw = capsWidth();
        return {cw + (cw > 0 ? 5 : 0) + fm.horizontalAdvance(text()) + 24, fm.height() + 16};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const Theme& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (m_boxed) {
            QColor bg = m_primary ? t.cursorActive : t.base;
            if (underMouse() || isDown())
                bg = m_primary ? t.dropTarget : t.header;
            p.setPen(QPen(underMouse() || isDown() ? t.text : (m_primary ? t.accent : t.control), 2));
            p.setBrush(bg);
            p.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
        } else {
            // The bottom bar: a framed block, the key in a solid accent cell at its start.
            paintBlock(p);
            return;
        }
        const QFontMetrics fm(font());
        QFont kf = sized(font(), TextSize::Badge);
        kf.setWeight(QFont::DemiBold);
        const QFontMetrics kfm(kf);
        int x = 12;
        const int capH = kfm.height() + 4;
        const int capY = (height() - capH) / 2;
        p.setFont(kf);
        for (const QString& k : m_keys) {  // key caps, like the keys on the keyboard
            if (k.isEmpty())
                continue;
            const int w = qMax(capH, kfm.horizontalAdvance(k) + 10);
            paintKeyCap(&p, QRectF(x, capY, w, capH), k);
            x += w + 3;
        }
        if (!m_keys.join(QString()).isEmpty())
            x += 5;
        p.setFont(font());
        p.setPen(t.text);
        p.drawText(QRect(x, 0, width() - x, height()), Qt::AlignLeft | Qt::AlignVCenter, m_label);
        if (!m_detail.isEmpty()) {
            x += fm.horizontalAdvance(m_label + QLatin1Char(' '));
            p.setPen(t.dimText);
            p.drawText(QRect(x, 0, width() - x, height()), Qt::AlignLeft | Qt::AlignVCenter, m_detail);
        }
    }

private:
    static QStringList splitKeys(const QString& keys)
    {
        return keys.isEmpty() ? QStringList() : keys.split(QLatin1Char('+'));
    }
    QString keyText() const { return m_keys.join(QLatin1Char(' ')); }
    QFont labelFont() const  // in the bottom bar: short, bold, in capitals
    {
        QFont f = m_compact ? sized(font(), TextSize::Small) : font();
        f.setWeight(QFont::Bold);
        f.setCapitalization(QFont::AllUppercase);
        f.setLetterSpacing(QFont::PercentageSpacing, 104);
        return f;
    }
    QFont keyFont() const
    {
        QFont kf = sized(font(), TextSize::Badge);
        kf.setWeight(QFont::Bold);
        return kf;
    }
    int blockKeyWidth() const
    {
        const QString k = keyText();
        return k.isEmpty() ? 0 : QFontMetrics(keyFont()).horizontalAdvance(k) + (m_compact ? 12 : 16);
    }
    void paintBlock(QPainter& p)
    {
        const Theme& t = theme();
        const bool enabled = isEnabled();
        const bool active = isCheckable() && isChecked();
        const QRectF frame = QRectF(rect()).adjusted(1, 2, -1, -2);
        const QColor edge = !enabled ? t.border
                            : (underMouse() || isDown()) ? t.text
                            : active ? t.accent
                                     : t.control;
        const QBrush bg = !enabled ? QBrush(Qt::transparent)
                          : isDown() ? QBrush(t.cursorActive)
                          : (active || underMouse()) ? QBrush(t.header)
                                                     : QBrush(Qt::transparent);
        p.setPen(QPen(edge, 2));
        p.setBrush(bg);
        p.drawRect(frame);
        int x = int(frame.left());
        if (const int kw = blockKeyWidth()) {
            const QRectF cell(frame.left(), frame.top(), kw, frame.height());
            p.fillRect(cell, enabled ? t.accent : t.control);
            p.setFont(keyFont());
            p.setPen(enabled ? t.accentText : t.dimText);
            p.drawText(cell, Qt::AlignCenter, keyText());
            x = int(cell.right());
        }
        x += m_compact ? 7 : 10;
        const QFontMetrics fm(labelFont());
        p.setFont(labelFont());
        p.setPen(enabled ? t.text : t.dimText);
        p.drawText(QRect(x, 0, width() - x, height()), Qt::AlignLeft | Qt::AlignVCenter, m_label);
        if (!m_detail.isEmpty()) {  // a folder's name or count: as it is spelled
            x += fm.horizontalAdvance(m_label);
            p.setFont(m_compact ? sized(font(), TextSize::Small) : font());
            p.setPen(t.dimText);
            p.drawText(QRect(x, 0, width() - x, height()), Qt::AlignLeft | Qt::AlignVCenter, QLatin1Char(' ') + m_detail);
        }
    }
    QString text() const { return m_detail.isEmpty() ? m_label : m_label + QLatin1Char(' ') + m_detail; }
    int capsWidth() const
    {
        QFont kf = sized(font(), TextSize::Badge);
        kf.setWeight(QFont::DemiBold);
        const QFontMetrics kfm(kf);
        int w = 0;
        for (const QString& k : m_keys)
            if (!k.isEmpty())
                w += qMax(kfm.height() + 4, kfm.horizontalAdvance(k) + 10) + 3;
        return w;
    }

    QStringList m_keys;
    QString m_label, m_detail;
    bool m_boxed = false, m_primary = false, m_compact = false;
};

// Compact bottom bar for quick windows: parses "Key: action · Key: action" into
// miniature framed blocks matching the main window's bottom bar, wrapping cleanly.
class KeyHintBar : public QLabel {
public:
    explicit KeyHintBar(QWidget* parent = nullptr) : QLabel(parent)
    {
        setAttribute(Qt::WA_StyledBackground);
        QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Fixed);
        sp.setHeightForWidth(true);
        setSizePolicy(sp);
    }
    void setText(const QString& text)
    {
        if (m_text == text)
            return;
        m_text = text;
        QLabel::setText(text);
        parse();
        updateGeometry();
        update();
    }
    QString text() const { return m_text; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override
    {
        return layoutAt(qMax(60, width), nullptr);
    }
    QSize sizeHint() const override
    {
        const int w = parentWidget() && parentWidget()->width() > 80 ? parentWidget()->width() : 520;
        return {w, heightForWidth(w)};
    }
    QSize minimumSizeHint() const override { return {80, rowHeight() + 12}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOption opt;
        opt.initFrom(this);
        QPainter p(this);
        style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
        layoutAt(width(), &p);
    }

private:
    struct Item {
        QString key;    // empty: plain text note
        QString label;
    };

    static bool looksLikeKey(const QString& s)
    {
        return !s.isEmpty() && s.size() <= 16 && !s.contains(QLatin1Char(' ')) && !s.at(0).isLower();
    }
    void parse()
    {
        m_lines.clear();
        for (const QString& rawLine : m_text.split(QLatin1Char('\n'))) {
            QList<Item> items;
            for (QString part : rawLine.split(QChar(0x00B7))) {
                part = part.trimmed();
                if (part.isEmpty())
                    continue;
                const int colon = int(part.indexOf(QLatin1String(": ")));
                if (colon > 0) {
                    const QString k = part.left(colon).trimmed();
                    const QString v = part.mid(colon + 2).trimmed();
                    if (looksLikeKey(k) && !v.isEmpty()) {
                        items.append({k.split(QLatin1Char('+')).join(QLatin1Char(' ')), v});
                        continue;
                    }
                }
                items.append({{}, part});
            }
            if (!items.isEmpty())
                m_lines.append(std::move(items));
        }
    }
    QFont keyFont() const
    {
        QFont f = sized(font(), TextSize::Badge);
        f.setWeight(QFont::Bold);
        return f;
    }
    QFont labelFont() const
    {
        QFont f = sized(font(), TextSize::Badge);
        f.setWeight(QFont::Bold);
        f.setCapitalization(QFont::AllUppercase);
        f.setLetterSpacing(QFont::PercentageSpacing, 104);
        return f;
    }
    QFont noteFont() const { return sized(font(), TextSize::Small); }
    int rowHeight() const { return QFontMetrics(labelFont()).height() + 8; }
    int layoutAt(int width, QPainter* p) const
    {
        const Theme& t = theme();
        const int padX = 10, padY = 6, gapX = 6, gapY = 5;
        const int rh = rowHeight();
        const int maxX = width - padX;
        const QFont kf = keyFont(), lf = labelFont(), nf = noteFont();
        const QFontMetrics kfm(kf), lfm(lf), nfm(nf);
        int y = padY;
        for (int li = 0; li < m_lines.size(); ++li) {
            if (li > 0)
                y += rh + gapY;
            int x = padX;
            bool firstInLine = true;
            for (const Item& it : m_lines[li]) {
                if (it.key.isEmpty()) {
                    const QString prefix = firstInLine ? QString() : QStringLiteral("·  ");
                    const int w = nfm.horizontalAdvance(prefix + it.label);
                    if (!firstInLine && x + w > maxX) {
                        x = padX;
                        y += rh + gapY;
                        firstInLine = true;
                    }
                    const QString drawText = firstInLine ? it.label : prefix + it.label;
                    const int avail = qMax(20, maxX - x);
                    const int drawW = qMin(nfm.horizontalAdvance(drawText), avail);
                    if (p) {
                        p->setFont(nf);
                        p->setPen(t.dimText);
                        p->drawText(QRect(x, y, avail, rh), Qt::AlignLeft | Qt::AlignVCenter,
                                    nfm.elidedText(drawText, Qt::ElideRight, avail));
                    }
                    x += drawW + gapX;
                    firstInLine = false;
                } else {
                    const int kw = kfm.horizontalAdvance(it.key) + 10;
                    const int lw = lfm.horizontalAdvance(it.label) + 12;
                    const int bw = kw + lw + 2;
                    if (!firstInLine && x + bw > maxX) {
                        x = padX;
                        y += rh + gapY;
                    }
                    if (p) {
                        const QRectF frame(x + 0.5, y + 0.5, bw - 1, rh - 1);
                        p->setPen(QPen(t.control, 1));
                        p->setBrush(Qt::NoBrush);
                        p->drawRect(frame);
                        const QRectF cell(frame.left(), frame.top(), kw, frame.height());
                        p->fillRect(cell, t.accent);
                        p->setFont(kf);
                        p->setPen(t.accentText);
                        p->drawText(cell, Qt::AlignCenter, it.key);
                        p->setFont(lf);
                        p->setPen(t.text);
                        p->drawText(QRectF(cell.right() + 6, frame.top(), lw - 6, frame.height()),
                                    Qt::AlignLeft | Qt::AlignVCenter, it.label);
                    }
                    x += bw + gapX;
                    firstInLine = false;
                }
            }
        }
        return m_lines.isEmpty() ? 0 : y + rh + padY;
    }

    QString m_text;
    QList<QList<Item>> m_lines;
};

}  // namespace tandem
