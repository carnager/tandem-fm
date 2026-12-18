#pragma once

#include <QColor>
#include <QHash>
#include <QImage>
#include <QWidget>
#include <memory>

class QTabBar;

namespace tandem {

struct RichPreview;

struct Presentation {
    struct Cell {
        QRectF bounds; // Relative to the table frame, from 0 to 1.
        QString text;
    };
    struct Shape {
        QRectF bounds;
        QString text;
        QString picturePath;
        QRectF source{0, 0, 1, 1};
        bool flipX = false, flipY = false, stretch = false;
        bool title = false;
        QColor titleColor;
        QVector<Cell> cells;
    };
    using Slide = QVector<Shape>;
    QSizeF size;
    QVector<Slide> slides;
    QHash<QString, QByteArray> pictures;

    Slide visibleSlide(int index, const QColor& paper) const;
};

RichPreview presentationPreview(const QString& path);

class PresentationView : public QWidget {
public:
    explicit PresentationView(QWidget* parent);
    void showPreview(std::shared_ptr<const Presentation> presentation);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    void render();
    QImage current;
    quint64 generation = 0;
    QTabBar* tabs;
    std::shared_ptr<const Presentation> deck;
};

} // namespace tandem
