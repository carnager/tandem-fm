#pragma once

#include <QMarginsF>
#include <array>
#include <QTextFormat>
#include <QVector>
#include <QUrl>

namespace tandem {

// Prepared on the media pool. Keep measurements in points until we know the
// viewer's DPI, zoom and whether this is the narrow preview column.
struct OfficeDocument {
    static constexpr int DotLeaders = QTextFormat::UserProperty + 1;
    static constexpr int BaselinePoints = QTextFormat::UserProperty + 2;
    static constexpr int RestartList = QTextFormat::UserProperty + 3;
    struct Edge {
        qreal width = -1;
        QColor color;
        QTextFrameFormat::BorderStyle style = QTextFrameFormat::BorderStyle_Solid;
    };
    struct Cell {
        enum Side { Top, Bottom, Left, Right };
        std::array<Edge, 4> edges;
        std::array<qreal, 4> padding{-1, -1, -1, -1};
        QColor fill;
        QTextCharFormat::VerticalAlignment alignment = QTextCharFormat::AlignTop;
        int row = 0, column = 0, rows = 1, columns = 1;
        bool verticalStart = false;
        bool continuation = false;
    };
    struct Run {
        QString text;
        QTextCharFormat format;
        QString image;
        qreal imageWidth = 0;
    };
    struct Paragraph {
        QTextBlockFormat format;
        QTextCharFormat font;
        QVector<Run> runs;
        QString list;
        QTextListFormat numbering;
        int table = -1;
        int row = 0;
        int column = 0;
    };
    struct Table {
        QVector<qreal> widths;
        QVector<Cell> cells;
        Cell defaults;
        Edge horizontal, vertical;
        int rows = 0;
        int columns = 0;
    };
    QVector<Paragraph> paragraphs;
    QVector<Table> tables;
    QSizeF page{595, 842};
    QMarginsF margins{72, 72, 72, 72};

    static bool externalLink(const QUrl& url);
    void render(QTextDocument* document, qreal dpi, qreal zoom, bool embedded) const;
};

}  // namespace tandem
