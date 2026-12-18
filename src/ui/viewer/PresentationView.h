#pragma once

#include <QImage>
#include <QWidget>
#include <memory>

class QTabBar;

namespace tandem {

struct RichPreview;

struct Presentation {
    struct Shape {
        QRectF bounds;
        QString text;
        QImage picture;
        bool title = false;
    };
    using Slide = QVector<Shape>;
    QSizeF size;
    QVector<Slide> slides;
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
