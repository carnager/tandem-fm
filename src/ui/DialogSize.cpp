#include "ui/DialogSize.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QSplitter>
#include <QVBoxLayout>
#include <QWidget>

namespace tandem {

namespace {

class SizeKeeper : public QObject {
public:
    SizeKeeper(QWidget* window, QString key) : QObject(window), m_key(std::move(key)) {}

protected:
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        auto* w = static_cast<QWidget*>(obj);
        if (event->type() == QEvent::Hide && !w->isMaximized() && !w->isFullScreen())
            QSettings().setValue(m_key, QVariantList{w->width(), w->height()});
        return false;
    }

private:
    QString m_key;
};

// The handle: the usual divider line in the middle of the gap, which is wide
// enough to grab.
class DividerHandle : public QSplitterHandle {
public:
    explicit DividerHandle(QSplitter* parent) : QSplitterHandle(Qt::Horizontal, parent)
    {
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        auto* line = new QFrame(this);
        line->setObjectName(QStringLiteral("divider"));
        line->setFixedWidth(1);
        row->addWidget(line, 0, Qt::AlignHCenter);
        setCursor(Qt::SplitHCursor);
    }
};

class DividerSplitter : public QSplitter {
public:
    explicit DividerSplitter(QWidget* parent) : QSplitter(Qt::Horizontal, parent) {}

protected:
    QSplitterHandle* createHandle() override { return new DividerHandle(this); }
};

}  // namespace

void rememberSize(QWidget* window, const QString& key)
{
    const QString settingsKey = QStringLiteral("dialogs/") + key;
    const QVariantList saved = QSettings().value(settingsKey).toList();
    QSize size = saved.size() == 2 ? QSize(saved[0].toInt(), saved[1].toInt()) : QSize();
    if (size.isValid() && !size.isEmpty()) {
        // Never larger than the screen it opens on (a monitor may be gone).
        if (QScreen* screen = window->screen() ? window->screen() : QGuiApplication::primaryScreen())
            size = size.boundedTo(screen->availableSize());
        window->resize(size);
    }
    window->installEventFilter(new SizeKeeper(window, settingsKey));
}

QVBoxLayout* dialogLayout(QWidget* dialog)
{
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(10);
    return layout;
}

QSplitter* sidebarSplitter(QWidget* list, QWidget* page, int width, QWidget* parent)
{
    auto* split = new DividerSplitter(parent);
    split->setHandleWidth(19);  // the 18-pixel gap and the line
    split->setChildrenCollapsible(false);
    split->addWidget(list);
    split->addWidget(page);
    split->setStretchFactor(1, 1);  // a larger window widens the page
    list->setMinimumWidth(160);
    page->setMinimumWidth(300);
    split->setSizes({width, 10000});
    return split;
}

}  // namespace tandem
