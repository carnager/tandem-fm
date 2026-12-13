#include "ui/Panel.h"

#include "ui/FuzzyPopup.h"

#include "core/Archive.h"
#include "core/Backend.h"
#include "core/FileOps.h"
#include "core/FolderHistory.h"
#include "core/FolderViews.h"
#include "core/Mounts.h"
#include "core/Remote.h"
#include "core/Servers.h"
#include "core/Util.h"
#include "core/Job.h"
#include "ui/DirTab.h"
#include "ui/ThumbGrid.h"
#include "ui/FileModel.h"
#include "ui/FileView.h"
#include "ui/IconCache.h"
#include "ui/Keymap.h"
#include "ui/Network.h"
#include "ui/PathBar.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QStandardItemModel>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QProgressBar>
#include <QDateTime>
#include <QPointer>
#include <QSlider>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QMouseEvent>
#include <QTabBar>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <thread>

namespace tandem {

namespace {
// Its minimum would make room for scroll arrows, leaving a gap before the +
// with a single tab: as wide as the tabs, shrinking (with arrows) when tight.
// A single tab never shrinks: arrows to scroll through one tab only hide it
// (macOS squeezed them over the label).
class TabStrip : public QTabBar {
public:
    using QTabBar::QTabBar;
    std::function<void(int)> middleClicked;  // closes the tab, as in browsers
    QSize minimumSizeHint() const override
    {
        const int w = count() <= 1 ? sizeHint().width() : qMin(sizeHint().width(), 90);
        return {w, QTabBar::minimumSizeHint().height()};
    }

protected:
    // Tabs drawn like the keys in the bottom bar: a square block, the tab's
    // number (its key) in a cell of its own, then the folder.
    static QFont numberFont(const QFont& base)
    {
        QFont f = sized(base, TextSize::Badge);
        f.setWeight(QFont::Bold);
        return f;
    }
    static QFont labelFont(const QFont& base)
    {
        QFont f = base;
        f.setWeight(QFont::Bold);
        return f;
    }
    static std::pair<QString, QString> parts(const QString& text)  // "3  Music" → 3, Music
    {
        const int gap = int(text.indexOf(QStringLiteral("  ")));
        return gap < 0 ? std::pair{QString(), text} : std::pair{text.left(gap), text.mid(gap + 2)};
    }
    static constexpr int kGap = 5;
    int numberWidth(const QString& n) const { return n.isEmpty() ? 0 : QFontMetrics(numberFont(font())).horizontalAdvance(n) + 18; }
    QSize tabSizeHint(int index) const override
    {
        const auto [n, label] = parts(tabText(index));
        const QFontMetrics fm(labelFont(font()));
        const int icon = tabIcon(index).isNull() ? 0 : iconSize().width() + 6;
        // number cell, 10 before the name, the name, 10 after it, the gap to the next block
        const int w = 3 + numberWidth(n) + 10 + icon + qMin(fm.horizontalAdvance(label) + 2, 200) + 10 + kGap;  // + 2: rounding
        return {w, fm.height() + 12};
    }
    QSize minimumTabSizeHint(int index) const override { return tabSizeHint(index); }  // scrolls when tight
    void paintEvent(QPaintEvent*) override
    {
        const Theme& t = theme();
        const bool panelActive = property("panelActive").toBool();
        QPainter p(this);
        for (int i = 0; i < count(); ++i) {
            const QRect r = tabRect(i).adjusted(0, 1, -kGap, -1);  // a gap between the blocks
            if (!r.intersects(rect()))
                continue;
            const bool open = i == currentIndex();
            const bool hover = r.contains(mapFromGlobal(QCursor::pos())) && underMouse();
            const auto [n, label] = parts(tabText(i));
            // The same frame on every tab, the number tells which is open; lit
            // under the mouse, as the keys in the bottom bar are.
            p.setPen(QPen(hover ? t.text : t.control, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(r).adjusted(1, 1, -1, -1));
            int x = r.left();
            if (const int nw = numberWidth(n)) {
                const QRect cell(r.left() + 3, r.top() + 3, nw, r.height() - 6);  // inside the frame
                p.fillRect(cell, open ? (panelActive ? t.accent : t.control) : t.border);
                p.setFont(numberFont(font()));
                p.setPen(open ? (panelActive ? t.accentText : t.text) : t.dimText);
                p.drawText(cell, Qt::AlignCenter, n);
                x = cell.right() + 1;
            }
            x += 10;
            if (const QIcon ic = tabIcon(i); !ic.isNull()) {
                const QSize s = iconSize();
                ic.paint(&p, QRect(x, r.top() + (r.height() - s.height()) / 2, s.width(), s.height()));
                x += s.width() + 6;
            }
            const QFont lf = labelFont(font());
            p.setFont(lf);
            p.setPen(open || hover ? t.text : t.dimText);
            const QRect text(x, r.top(), r.right() + 1 - x - 10, r.height());
            p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                       QFontMetrics(lf).elidedText(label, Qt::ElideMiddle, text.width()));
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        QTabBar::mouseMoveEvent(e);
        update();  // the block under the mouse
    }
    void leaveEvent(QEvent* e) override
    {
        QTabBar::leaveEvent(e);
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::MiddleButton && middleClicked) {
            if (const int i = tabAt(e->position().toPoint()); i >= 0)
                middleClicked(i);
            return;
        }
        QTabBar::mouseReleaseEvent(e);
    }
    void tabInserted(int index) override
    {
        QTabBar::tabInserted(index);
        setUsesScrollButtons(count() > 1);
    }
    void tabRemoved(int index) override
    {
        QTabBar::tabRemoved(index);
        setUsesScrollButtons(count() > 1);
    }
};
// The button for a new tab: a square block as tall as a tab's.
class NewTabButton : public QToolButton {
public:
    NewTabButton(QTabBar* bar, QWidget* parent) : QToolButton(parent), m_bar(bar) {}
    QSize sizeHint() const override
    {
        const int h = m_bar->sizeHint().height() - 2;  // tabs are inset by 1 above and below
        return {h, h};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

private:
    QTabBar* m_bar;
};
}  // namespace

namespace {

bool g_typeToFilter = true;

// "2.4 TiB free" after a little bar of how full the drive is.
class SpaceChip : public QWidget {
public:
    using QWidget::QWidget;
    void set(int64_t free, int64_t total)
    {
        m_text = total > 0 ? Panel::tr("%1 free").arg(formatSize(free)) : QString();
        m_used = total > 0 ? 1.0 - double(free) / double(total) : 0;
        setToolTip(total > 0 ? Panel::tr("%1 free of %2").arg(formatSize(free), formatSize(total)) : QString());
        setVisible(total > 0);
        updateGeometry();
        update();
    }
    QSize sizeHint() const override
    {
        return {kBar + 8 + fontMetrics().horizontalAdvance(m_text) + 4, fontMetrics().height() + 6};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const Theme& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF bar(0, (height() - 5) / 2.0, kBar, 5);
        const bool onAccent = property("onAccent").toBool();  // on the active panel's bar
        QColor track = onAccent ? t.accentText : t.border;
        if (onAccent)
            track.setAlphaF(0.3);
        p.setPen(Qt::NoPen);
        p.setBrush(track);
        p.drawRoundedRect(bar, 2.5, 2.5);
        p.setBrush(onAccent ? t.accentText : m_used > 0.9 ? t.mark : t.dimText);  // nearly full: warn
        p.drawRoundedRect(QRectF(bar.left(), bar.top(), bar.width() * qBound(0.04, m_used, 1.0), bar.height()), 2.5, 2.5);
        p.setPen(onAccent ? t.accentText : t.dimText);
        p.drawText(QRect(kBar + 8, 0, width() - kBar - 8, height()), Qt::AlignLeft | Qt::AlignVCenter, m_text);
    }

private:
    static constexpr int kBar = 40;
    QString m_text;
    double m_used = 0;
};

}  // namespace

Panel::Panel(QWidget* parent) : QFrame(parent)
{
    setContentsMargins(0, 0, 0, 0);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kCardInset, kCardInset, kCardInset, kCardInset);
    layout->setSpacing(0);

    m_tabBar = new TabStrip(this);
    m_tabBar->setDocumentMode(true);
    m_tabBar->setExpanding(false);
    m_tabBar->setDrawBase(false);
    m_tabBar->setUsesScrollButtons(false);  // TabStrip: on with two tabs or more
    m_tabBar->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);  // as wide as its tabs: the + follows them
    m_tabBar->setMovable(false);  // order is the tab numbers
    m_tabBar->setFocusPolicy(Qt::NoFocus);
    m_tabBar->setElideMode(Qt::ElideMiddle);
    m_tabBar->setIconSize(QSize(12, 12));  // the pin of a pinned tab
    m_tabBar->setMouseTracking(true);  // TabStrip lights the block under the mouse
    m_tabBar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabBar, &QWidget::customContextMenuRequested, this, &Panel::showTabMenu);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &Panel::updateTabTitles);  // the pin's colour
    // Inside the card's frame (3px on the active panel).
    auto* body = new QVBoxLayout;
    body->setContentsMargins(3, 3, 3, 3);
    body->setSpacing(0);
    layout->addLayout(body, 1);
    {  // always there: a strip across the panel with the tabs, and a button for one more
        auto* row = new QWidget(this);
        m_tabRow = row;
        row->setObjectName(QStringLiteral("tabRow"));
        row->setAttribute(Qt::WA_StyledBackground);
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(6, 6, 6, 4);
        rl->setSpacing(0);
        rl->addWidget(m_tabBar);
        auto* plus = new NewTabButton(m_tabBar, row);
        plus->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        plus->setObjectName(QStringLiteral("newTab"));
        plus->setText(QStringLiteral("+"));
        plus->setToolTip(tr("New tab with this folder"));  // Ctrl+T takes the one under the cursor
        plus->setAccessibleName(tr("New tab"));
        plus->setAutoRaise(true);
        plus->setFocusPolicy(Qt::NoFocus);
        setThemeStyle(plus, QStringLiteral(
            "QToolButton { color: @dimText; background: transparent; border: 2px solid @control; border-radius: 0;"
            "  padding: 0; margin: 0; font-weight: 700; }"
            "QToolButton:hover { color: @text; border-color: @text; }"));
        connect(plus, &QToolButton::clicked, this, [this] {
            addTab(path());
            if (m_tabs.size() > 0)
                view()->setFocus();
        });
        rl->addWidget(plus);
        rl->addStretch(1);
        body->addWidget(row);
    }

    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("panelHeader"));
    m_header->setAttribute(Qt::WA_StyledBackground);
    auto* hl = new QHBoxLayout(m_header);
    hl->setContentsMargins(8, 6, 12, 6);
    hl->setSpacing(6);
    m_mountButton = new QToolButton(m_header);
    m_mountButton->setIcon(IconCache::glyph("drive-harddisk", "folder", theme().text));
    m_mountButton->setAutoRaise(true);
    m_mountButton->setFocusPolicy(Qt::NoFocus);
    m_pathBar = new PathBar(m_header);
    QFont pathFont = sized(m_pathBar->font(), TextSize::Larger);  // where you are, first thing to read
    pathFont.setWeight(QFont::Bold);
    m_pathBar->setFont(pathFont);
    // ☆: bookmark this folder; ★ and its key: change the key or remove it.
    m_star = new QToolButton(m_header);
    m_star->setObjectName(QStringLiteral("star"));
    m_star->setAutoRaise(true);
    m_star->setFocusPolicy(Qt::NoFocus);
    m_star->setCursor(Qt::PointingHandCursor);
    connect(m_star, &QToolButton::clicked, this, [this] {
        emit activated(this);
        const QString p = path();
        if (FolderHistory::instance().isPinned(p)) {
            emit bookmarkAssignRequested();
            return;
        }
        FolderHistory::instance().setPinned(p, true);
        showMessage(tr("Bookmarked. Click the star again to give it a key."));
    });
    connect(&FolderHistory::instance(), &FolderHistory::bookmarksChanged, this, &Panel::updateStar);
    connect(&FolderViews::instance(), &FolderViews::loaded, this, &Panel::applyFolderViews);
    connect(&FolderViews::instance(), &FolderViews::changed, this, &Panel::onFolderViewChanged);
    if (auto* edit = m_pathBar->findChild<QLineEdit*>())
        edit->installEventFilter(this);
    m_freeLabel = new SpaceChip(m_header);
    m_placeLabel = new QLabel(m_header);
    m_placeLabel->setObjectName(QStringLiteral("place"));
    m_placeLabel->hide();
    m_branchLabel = new QLabel(m_header);
    m_branchLabel->setObjectName(QStringLiteral("branch"));
    m_branchLabel->hide();
    m_searchChip = new QToolButton(m_header);
    m_searchChip->setObjectName(QStringLiteral("searchChip"));
    m_searchChip->setFocusPolicy(Qt::NoFocus);
    m_searchChip->setCursor(Qt::PointingHandCursor);
    m_searchChip->setToolTip(tr("Search results — click (or Esc) to leave"));
    m_searchChip->hide();
    connect(m_searchChip, &QToolButton::clicked, this, [this] {
        leaveResults();
        m_view->setFocus();
    });
    hl->addWidget(m_mountButton);
    hl->addWidget(m_pathBar, 1);
    hl->addWidget(m_star);
    hl->addWidget(m_searchChip);
    hl->addWidget(m_placeLabel);
    hl->addWidget(m_branchLabel);
    hl->addWidget(m_freeLabel);
    body->addWidget(m_header);

    m_view = new FileView(this);
    m_view->setInArchiveCheck([this] { return inArchive(); });
    body->addWidget(m_view, 1);

    // A transfer into this folder: a thin line along the bottom of the
    // header fills as it runs. The details are in the jobs bar below.
    m_transferLine = new QProgressBar(m_header);
    m_transferLine->setTextVisible(false);
    m_transferLine->setRange(0, 1000);
    setThemeStyle(m_transferLine, QStringLiteral(
        "QProgressBar { background: @border; border: none; }"
        "QProgressBar::chunk { background: @accent; }"));
    m_transferLine->hide();
    m_header->installEventFilter(this);

    m_filterBar = new QWidget(this);
    m_filterBar->setObjectName(QStringLiteral("filterBar"));
    m_filterBar->setAttribute(Qt::WA_StyledBackground);
    setThemeStyle(m_filterBar, QStringLiteral(
        "#filterBar { background: @header; border-top: 1px solid @border; }"
        "QLineEdit { background: @base; color: @text; border: 2px solid @accent; border-radius: 0; padding: 2px 8px; }"
        "QLabel, QCheckBox { color: @dimText; }"));
    auto* fl = new QHBoxLayout(m_filterBar);
    fl->setContentsMargins(8, 4, 8, 4);
    m_filterLabel = new QLabel(tr("Filter"), m_filterBar);
    m_filterEdit = new QLineEdit(m_filterBar);
    m_filterEdit->setPlaceholderText(tr("words or *.ext — Alt+S with subfolders, Esc clears, Enter/↓ back to the list"));
    m_filterEdit->installEventFilter(this);
    m_filterInfo = new QLabel(m_filterBar);
    m_filterAll = new QCheckBox(tr("hidden && ignored"), m_filterBar);
    m_filterAll->setObjectName(QStringLiteral("filterAll"));
    m_filterAll->setFocusPolicy(Qt::NoFocus);
    m_filterAll->setToolTip(tr("Also hidden files and files excluded by .gitignore"));
    m_filterAll->hide();  // through all subfolders only
    fl->addWidget(m_filterLabel);
    fl->addWidget(m_filterEdit, 1);
    fl->addWidget(m_filterAll);
    fl->addWidget(m_filterInfo);
    m_filterBar->hide();
    body->addWidget(m_filterBar);
    // Hidden and ignored files or not: the walk again, with the same words.
    connect(m_filterAll, &QCheckBox::toggled, this, [this](bool all) {
        DirTab* t = tab();
        if (!t || !t->isLive())
            return;
        const QString words = m_filterEdit->text();
        t->startLiveSearch(t->searchSpec().root, all);
        t->setLiveQuery(words);
        showFilterBarFor(t);
        m_filterEdit->setFocus();
        m_filterEdit->end(false);
    });
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        DirTab* t = tab();
        if (!t)
            return;
        if (t->isLive()) {
            t->setLiveQuery(text);
            return;
        }
        const QString keep = currentName();
        t->model()->setFilter(text);
        int row = t->model()->rowOf(keep);
        // While filtering, land on the first match rather than "..".
        if (row < 0 || (!text.isEmpty() && t->model()->entry(row)->isParent))
            row = t->model()->count() > 1 && t->model()->entry(0)->isParent ? 1 : 0;
        m_view->setCurrentRow(row);
        updateStatus();
    });

    m_searchBar = new QWidget(this);
    m_searchBar->setObjectName(QStringLiteral("searchBarPanel"));
    m_searchBar->setAttribute(Qt::WA_StyledBackground);
    setThemeStyle(m_searchBar, QStringLiteral(
        "#searchBarPanel { background: @header; border-top: 1px solid @border; }"
        "QLineEdit { background: @base; color: @text; border: 2px solid @accent; border-radius: 0; padding: 2px 8px; }"
        "QToolButton { color: @dimText; border: 1px solid transparent; padding: 2px 8px; border-radius: 0; }"
        "QToolButton:checked { color: @text; background: @border; border-color: @control; }"
        "QLabel, QCheckBox { color: @dimText; }"));
    auto* sbl = new QHBoxLayout(m_searchBar);
    sbl->setContentsMargins(8, 4, 8, 4);
    sbl->setSpacing(6);
    // Text in files; names are the filter's, through all subfolders.
    auto* searchLabel = new QLabel(tr("Text in files"), m_searchBar);
    m_searchEdit = new QLineEdit(m_searchBar);
    m_searchEdit->installEventFilter(this);
    m_searchAll = new QCheckBox(tr("hidden && ignored"), m_searchBar);
    m_searchAll->setFocusPolicy(Qt::NoFocus);
    m_searchAll->setToolTip(tr("Also search hidden files and files excluded by .gitignore"));
    m_searchInfo = new QLabel(m_searchBar);
    sbl->addWidget(searchLabel);
    sbl->addWidget(m_searchEdit, 1);
    sbl->addWidget(m_searchAll);
    sbl->addWidget(m_searchInfo);
    m_searchBar->hide();
    body->addWidget(m_searchBar);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &Panel::runSearch);

    auto* statusRow = new QHBoxLayout;
    statusRow->setContentsMargins(0, 0, 10, 0);
    statusRow->setSpacing(4);
    m_status = new QLabel(this);
    m_status->setContentsMargins(10, 4, 10, 5);
    m_status->setTextFormat(Qt::PlainText);
    // A long message is cut off rather than widening the panel, which would
    // squeeze the other one; its tooltip has all of it.
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusRow->addWidget(m_status, 1);
    // Zoom: the list's text and icons, or the grid's thumbnails.
    m_zoom = new QSlider(Qt::Horizontal, this);
    m_zoom->setFixedWidth(84);
    m_zoom->setFocusPolicy(Qt::NoFocus);  // the keys stay with the list
    connect(m_zoom, &QSlider::valueChanged, this, [this](int v) { emit zoomRequested(m_view->thumbnails(), v); });
    statusRow->addWidget(m_zoom);
    // Shown while items are marked; MainWindow fills it with what fits them.
    m_selectionBar = new QFrame(this);
    m_selectionBar->setObjectName(QStringLiteral("selectionBar"));
    setThemeStyle(m_selectionBar, QStringLiteral(
        "#selectionBar { background: @header; border: 2px solid @control; border-radius: 0; }"));
    auto* sb = new QHBoxLayout(m_selectionBar);
    sb->setContentsMargins(12, 5, 6, 5);
    sb->setSpacing(4);
    m_selectionBar->hide();
    auto* sbWrap = new QHBoxLayout;
    sbWrap->setContentsMargins(8, 4, 8, 2);
    sbWrap->addWidget(m_selectionBar);
    body->addLayout(sbWrap);
    body->addLayout(statusRow);
    connect(m_view, &FileView::zoomStepRequested, this, &Panel::zoomBy);
    connect(m_view, &FileView::commandIdRequested, this, &Panel::commandIdRequested);
    connect(m_view, &FileView::fileDragging, this, &Panel::fileDragging);
    connect(m_view, &FileView::modeChanged, this, &Panel::updateStatus);
    connect(m_view, &FileView::hintRequested, this, [this](const QString& text) {
        if (text.isEmpty()) {
            m_message.clear();
            updateStatus();
        } else {
            m_message = text;
            m_messageError = false;
            m_messageTimer.stop();  // stays until the next key
            updateStatus();
        }
    });

    m_search = new QLineEdit(m_view);
    m_search->setPlaceholderText(tr("Search"));
    m_search->hide();
    m_search->installEventFilter(this);
    m_view->installEventFilter(this);
    setThemeStyle(m_search, QStringLiteral(
        "QLineEdit { background: @header; color: @text; border: 2px solid @accent; border-radius: 0;"
        "  padding: 4px 10px; }"));
    connect(m_search, &QLineEdit::textEdited, this, [this] { quickSearchFind(1, true); });

    m_loadingTimer.setSingleShot(true);
    m_loadingTimer.setInterval(150);
    connect(&m_loadingTimer, &QTimer::timeout, this, &Panel::updateStatus);
    m_messageTimer.setSingleShot(true);
    connect(&m_messageTimer, &QTimer::timeout, this, [this] {
        m_message.clear();
        updateStatus();
    });

    connect(m_tabBar, &QTabBar::currentChanged, this, [this](int i) {
        if (i >= 0 && i != m_current)
            showTab(i);
    });
    auto closeTab = [this](int i) {
        if (i >= 0) {
            showTab(i);
            closeCurrentTab();
        }
    };
    connect(m_tabBar, &QTabBar::tabBarDoubleClicked, this, closeTab);
    static_cast<TabStrip*>(m_tabBar)->middleClicked = closeTab;

    connect(m_pathBar, &PathBar::pathEntered, this, [this](const QString& text) {
        goTo(text);
        m_view->setFocus();
    });
    connect(m_pathBar, &PathBar::segmentClicked, this, [this](const QString& p) {
        // Going up lands on the folder you came from.
        const QString cur = path();
        const QString focus = cur.startsWith(p + QLatin1Char('/'))
                                  ? cur.mid(p == QLatin1String("/") ? 1 : p.size() + 1).section(QLatin1Char('/'), 0, 0)
                                  : QString();
        navigate(p, focus);
        m_view->setFocus();
    });
    connect(m_pathBar, &PathBar::segmentMiddleClicked, this, [this](const QString& p) { addTab(p, false); });
    connect(m_pathBar, &PathBar::focused, this, [this] { emit activated(this); });

    connect(m_mountButton, &QToolButton::clicked, this, [this] { showLocations(); });

    // Servers and network mounts: inotify doesn't see other machines' changes,
    // so the shown folder is looked at again every few seconds.
    auto* poll = new QTimer(this);
    poll->setInterval(5000);
    connect(poll, &QTimer::timeout, this, [this] {
        DirTab* t = tab();
        QWidget* w = window();
        if (t && w && w->isVisible() && !w->isMinimized())
            t->poll();
    });
    poll->start();

    connect(m_view, &FileView::focused, this, [this] { emit activated(this); });
    connect(m_view, &FileView::cursorMoved, this, [this] { emit cursorChanged(this); });
    connect(m_view, &FileView::paletteRequested, this, &Panel::paletteRequested);
    connect(m_view, &FileView::bookmarkJumpRequested, this, &Panel::bookmarkJumpRequested);
    connect(m_view, &FileView::bookmarkAssignRequested, this, &Panel::bookmarkAssignRequested);
    connect(m_view, &FileView::commandRequested, this, &Panel::commandRequested);
    connect(m_view, &FileView::searchNextRequested, this, [this](int dir) {
        if (m_lastSearch.isEmpty())
            return;
        m_search->setText(m_lastSearch);
        quickSearchFind(dir, false);
    });
    connect(m_view, &FileView::openRequested, this, &Panel::openCurrent);
    connect(m_view, &FileView::parentRequested, this, &Panel::goUp);
    connect(m_view, &FileView::intoRequested, this, &Panel::stepInto);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &Panel::updateStatus);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &Panel::updateHeader);  // the icon's colour
    connect(m_view, &FileView::switchPanelRequested, this, &Panel::switchRequested);
    // Esc in the list closes one thing at a time, innermost first.
    connect(m_view, &FileView::escapePressed, this, [this] {
        DirTab* t = tab();
        if (t && t->isLive()) {  // back to the query; Esc there leaves
            if (m_filterBar->isVisible())
                m_filterEdit->setFocus();
            else
                leaveResults();
        } else if (t && (t->isLoading() || t->isSearching()))
            cancelLoading();  // stop what's running
        else if (m_searchBar->isVisible())
            m_searchBar->hide();
        else if (t && !t->model()->filter().isEmpty())
            clearFilter();
        else if (t && t->isSearch())
            cancelLoading();  // leave the results
    });
    connect(m_view, &FileView::quickSearchRequested, this, &Panel::startQuickSearch);
    connect(m_view, &FileView::markGroupRequested, this, &Panel::markGroup);
    connect(m_view, &FileView::historyRequested, this, [this](int step) { step < 0 ? back() : forward(); });
    connect(m_view, &FileView::dropRequested, this, &Panel::dropRequested);
    connect(m_view, &FileView::dragPathsRequested, this, [this](QStringList& out) {
        if (inArchive())
            showMessage(tr("Dragging out of archives isn't supported yet. Use F5 to extract."), true);
        else
            out = selectedPaths();
    });
    connect(m_view, &FileView::spaceMarkRequested, this, [this](int row) {
        DirTab* t = tab();
        const FileEntry* e = t ? t->model()->entry(row) : nullptr;
        if (!e || e->isParent)
            return;
        const bool willMark = !e->marked;
        if (e->isDir && willMark && e->size < 0)
            t->computeSize(e->name);
        t->model()->setMarked(row, willMark);
    });
    connect(m_view, &FileView::contextMenuRequested, this, [this](const QPoint& pos, int row) {
        DirTab* t = tab();
        emit activated(this);
        const FileEntry* e = t ? t->model()->entry(row) : nullptr;
        if (!e || e->isParent) {
            emit contextMenuRequested(this, pos, false);
            return;
        }
        m_view->setCurrentRow(row);
        // Marked item: act on all marks. Unmarked item: act on it alone and
        // leave the marks alone (they may have taken a while to make).
        if (!e->marked)
            m_override = {joinPath(t->path(), e->name)};
        emit contextMenuRequested(this, pos, true);
        m_override.clear();
    });
    connect(m_view->header(), &QHeaderView::sectionClicked, this, [this](int section) {
        sortBy(SortColumn(section));
    });

    updateActiveStyle();
}

// ------------------------------------------------------------------ tabs

DirTab* Panel::tab() const
{
    return m_current >= 0 ? m_tabs[size_t(m_current)] : nullptr;
}

int Panel::tabIndexOf(DirTab* t) const
{
    for (size_t i = 0; i < m_tabs.size(); ++i)
        if (m_tabs[i] == t)
            return int(i);
    return -1;
}

void Panel::bindTab(DirTab* t)
{
    connect(t, &DirTab::listingReady, this, [this, t](const QString& focus) { onListingReady(t, focus); });
    connect(t, &DirTab::listingFailed, this, [this, t](const QString& p, const QString& msg) {
        if (t != tab())
            return;
        showMessage(tr("Cannot open %1: %2").arg(p, msg), true);
        updateHeader();
    });
    connect(t, &DirTab::loadingChanged, this, [this, t](bool loading) {
        if (t != tab())
            return;
        if (loading)
            m_loadingTimer.start();
        else
            m_loadingTimer.stop();
        updateStatus();
    });
    connect(t, &DirTab::focusRequested, this, [this, t](const QString& name) {
        if (t != tab())
            return;
        const int row = t->model()->rowOf(name);
        if (row >= 0)
            m_view->setCurrentRow(row);
    });
    connect(t, &DirTab::infoChanged, this, [this, t] {
        if (t == tab())
            updateHeader();
    });
    connect(t, &DirTab::searchChanged, this, [this, t] {
        const int ti = tabIndexOf(t);
        if (ti >= 0)
            updateTabTitles();
        if (t == tab()) {
            if (!t->isLive() && m_filterLabel->text() != tr("Filter"))
                showFilterBarFor(t);  // the live search was left
            updateSearchUi();
            updateStatus();
        }
    });
    FileModel* m = t->model();
    connect(m, &FileModel::statsChanged, this, [this, t] {
        if (t == tab())
            updateStatus();
    });
    connect(m, &FileModel::renameRequested, this, &Panel::doRename);
    connect(m, &FileModel::modelAboutToBeReset, this, [this, t] {
        if (t != tab())
            return;
        m_pathBeforeReset = t->model()->path();
        m_scrollBeforeReset = m_view->verticalScrollBar()->value();
        m_rowBeforeReset = m_view->currentRow();
    });
}

int Panel::lowestFreeSlot() const
{
    for (int n = 1;; ++n) {
        bool used = false;
        for (DirTab* t : m_tabs)
            used |= t->slot == n;
        if (!used)
            return n;
    }
}

// Pinned tabs first, then by number.
static bool tabBefore(const DirTab* a, const DirTab* b)
{
    if (a->pinned != b->pinned)
        return a->pinned;
    return a->slot < b->slot;
}

// A server address no built-in backend reads (smb:// on macOS, WebDAV through
// GVfs), as Connect takes it; empty for anything the tab reads directly.
static QString addressToMount(const QString& path)
{
    if (!isRemoteLocation(path) || hasBackend(path.section(QLatin1Char(':'), 0, 0)))
        return {};
    return normalizeServerUri(path);
}

DirTab* Panel::addTab(const QString& path, bool activate, int slot, const QString& focus)
{
    if (slot <= 0)
        slot = lowestFreeSlot();
    for (int i = 0; i < int(m_tabs.size()); ++i) {
        if (m_tabs[size_t(i)]->slot == slot) {
            if (activate)
                showTab(i);
            return m_tabs[size_t(i)];
        }
    }
    // A server to mount first: the tab opens here and goes there once mounted.
    const QString mount = addressToMount(path);
    const QString start = mount.isEmpty() ? path : (tab() ? this->path() : QDir::homePath());
    auto* t = new DirTab(this);
    t->slot = slot;
    t->gridView = !FolderViews::enabled() && tab() && tab()->gridView;  // tab mode inherits from the current tab
    t->setShowHidden(m_showHidden);
    t->setDefaultSortSpec(m_sort);
    t->model()->setSortSpec(m_sort);
    bindTab(t);
    int index = 0;
    while (index < int(m_tabs.size()) && tabBefore(m_tabs[size_t(index)], t))
        ++index;  // always in order
    m_tabs.insert(m_tabs.begin() + index, t);
    {
        QSignalBlocker block(m_tabBar);
        m_tabBar->insertTab(index, baseName(start));
        if (m_current >= index)
            m_current++;
    }
    t->navigate(start, focus);
    updateTabTitles();  // after navigate: the title comes from the path being loaded
    if (activate || m_current < 0)
        showTab(index);
    emit stateChanged();
    if (!mount.isEmpty() && tab() == t)
        connectTo(mount);
    return t;
}

void Panel::closeCurrentTab(bool force)
{
    if (m_tabs.size() <= 1 || m_current < 0)
        return;
    const int index = m_current;
    DirTab* t = m_tabs[size_t(index)];
    if (t->pinned && !force) {
        showMessage(tr("This tab is pinned: unpin it to close it"));
        return;
    }
    t->setCursorProvider(nullptr);
    m_tabs.erase(m_tabs.begin() + index);
    m_current = -1;
    {
        QSignalBlocker block(m_tabBar);
        m_tabBar->removeTab(index);
    }
    updateTabTitles();
    showTab(qMin(index, int(m_tabs.size()) - 1));
    t->deleteLater();
    emit stateChanged();
}

void Panel::selectSlot(int slot)
{
    addTab(path(), true, slot);  // existing: switch; missing: create here
}

QList<int> Panel::tabSlots() const
{
    QList<int> out;
    for (DirTab* t : keptTabs())
        out.append(t->slot);
    return out;
}

// A pushpin in the accent colour: drawn, so every icon theme has it.
static QIcon pinIcon(qreal dpr)
{
    QPixmap pm(QSize(12, 12) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(6, 6);
    p.rotate(35);
    p.translate(-6, -6);
    const QColor c = theme().accent;
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawRoundedRect(QRectF(3.5, 0.5, 5, 1.6), 0.6, 0.6);  // cap
    p.drawRect(QRectF(4.5, 2, 3, 4));                      // body
    p.drawRoundedRect(QRectF(2.5, 5.8, 7, 1.6), 0.6, 0.6);  // collar
    p.setPen(QPen(c, 1.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(6, 7.4), QPointF(6, 11.4));          // needle
    p.end();
    return QIcon(pm);
}

// "1  src", "2  Downloads": the number is the Alt+number shortcut (like yazi).
void Panel::updateTabTitles()
{
    const QIcon pin = pinIcon(m_tabBar->devicePixelRatioF());
    for (int i = 0; i < int(m_tabs.size()); ++i) {
        const DirTab* t = m_tabs[size_t(i)];
        m_tabBar->setTabText(i, QStringLiteral("%1  %2").arg(t->slot).arg(t->title()));
        m_tabBar->setTabIcon(i, t->pinned ? pin : QIcon());
        m_tabBar->setTabToolTip(i, (t->pinned ? tr("Pinned: %1").arg(t->path()) : t->path()) + QLatin1Char('\n') +
                                       tr("Double- or middle-click: close   ·   right-click: more"));
    }
}

void Panel::sortTabs()
{
    DirTab* current = tab();
    std::stable_sort(m_tabs.begin(), m_tabs.end(), tabBefore);
    m_current = tabIndexOf(current);
    {
        QSignalBlocker block(m_tabBar);
        m_tabBar->setCurrentIndex(m_current);
    }
    updateTabTitles();
}

void Panel::togglePinTab()
{
    DirTab* t = tab();
    if (!t)
        return;
    if (t->isSearch() && !t->pinned) {
        showMessage(tr("Search results can't be pinned"), true);
        return;
    }
    t->pinned = !t->pinned;
    sortTabs();
    showMessage(t->pinned ? tr("Tab pinned: folders open from it in a new tab") : tr("Tab unpinned"));
    emit stateChanged();
}

void Panel::showTabMenu(const QPoint& pos)
{
    const int i = m_tabBar->tabAt(pos);
    if (i < 0)
        return;
    showTab(i);
    DirTab* t = tab();
    QMenu menu(this);
    menu.addAction(t->pinned ? tr("Unpin tab") : tr("Pin tab"), this, &Panel::togglePinTab);
    QAction* close = menu.addAction(tr("Close tab"), this, [this] { closeCurrentTab(true); });
    close->setEnabled(m_tabs.size() > 1);
    menu.exec(m_tabBar->mapToGlobal(pos));
}

void Panel::cycleTab(int step)
{
    if (m_tabs.size() < 2)
        return;
    const int n = int(m_tabs.size());
    showTab(((m_current + step) % n + n) % n);
}

QStringList Panel::tabPaths() const
{
    QStringList out;
    for (DirTab* t : keptTabs())
        out.append(t->path());
    return out;
}

QList<bool> Panel::tabGrids() const
{
    QList<bool> out;
    for (DirTab* t : keptTabs())
        out.append(t->gridView);
    return out;
}

QList<bool> Panel::tabPins() const
{
    QList<bool> out;
    for (DirTab* t : keptTabs())
        out.append(t->pinned);
    return out;
}

void Panel::restoreTabs(const QStringList& paths, int current, const QList<int>& numbers, const QList<bool>& grids,
                        const QList<bool>& pins)
{
    std::vector<DirTab*> added;
    for (int i = 0; i < paths.size(); ++i) {
        int slot = numbers.value(i, 0);
        for (DirTab* t : m_tabs)
            if (t->slot == slot && t->pinned)
                slot = 0;  // a kept pinned tab has that number: take a free one
        if (DirTab* t = addTab(paths[i], false, slot)) {
            t->gridView = grids.value(i, false);
            t->pinned = pins.value(i, false);
            added.push_back(t);
        }
    }
    if (m_tabs.empty())
        added.push_back(addTab(QDir::homePath(), true));
    sortTabs();
    DirTab* show = !added.empty() ? added[size_t(std::clamp(current, 0, int(added.size()) - 1))] : m_tabs.front();
    showTab(tabIndexOf(show));
    applyViewMode();  // the first tab was shown before its mode was known
}

void Panel::replaceTabs(const QStringList& paths, int current, const QList<int>& numbers, const QList<bool>& grids)
{
    endQuickSearch();
    std::vector<DirTab*> old;
    for (DirTab* t : m_tabs)
        if (!t->pinned)
            old.push_back(t);
    std::erase_if(m_tabs, [](DirTab* t) { return !t->pinned; });
    m_current = -1;
    {
        QSignalBlocker block(m_tabBar);
        while (m_tabBar->count() > int(m_tabs.size()))
            m_tabBar->removeTab(m_tabBar->count() - 1);  // pinned tabs are the first ones
    }
    restoreTabs(paths, current, numbers, grids);
    for (DirTab* t : old) {  // after: the view shows a new tab's model now
        t->setCursorProvider(nullptr);
        t->deleteLater();
    }
}

void Panel::showTab(int index)
{
    if (index < 0 || index >= int(m_tabs.size()))
        return;
    endQuickSearch();
    if (DirTab* old = tab()) {
        if (index == m_current && m_view->model() == old->model())
            return;
        old->savedCursor = currentName();
        old->savedScroll = m_view->verticalScrollBar()->value();
        old->setCursorProvider(nullptr);
        m_headerState = m_view->userHeaderState();
    }
    m_current = index;
    DirTab* t = m_tabs[size_t(index)];

    QItemSelectionModel* oldSel = m_view->selectionModel();
    m_view->setModel(t->model());
    applyViewMode();
    delete oldSel;
    if (m_headerState.isEmpty()) {
        applyDefaultColumns();
        applyColumnLayout();
    } else {
        m_view->header()->restoreState(m_headerState);
    }
    m_view->columnsMadeForZoom();  // saved and default widths are for the current zoom
    m_view->fitColumns();
    syncSortIndicator();
    t->setCursorProvider([this] { return currentName(); });
    showFilterBarFor(t);

    const int row = t->model()->rowOf(t->savedCursor);
    m_view->setCurrentRow(row < 0 ? 0 : row);
    m_view->verticalScrollBar()->setValue(t->savedScroll);

    {
        QSignalBlocker block(m_tabBar);
        m_tabBar->setCurrentIndex(index);
    }
    updateHeader();
    updateStatus();
    emit stateChanged();
}

void Panel::onListingReady(DirTab* t, const QString& focus)
{
    updateTabTitles();
    if (t != tab()) {
        t->savedCursor = focus;
        t->savedScroll = 0;
        return;
    }
    applyViewMode();
    syncSortIndicator();
    if (!m_pendingFilter.isEmpty() && !t->isSearch()) {
        t->model()->setFilter(m_pendingFilter);
        m_pendingFilter.clear();
    }
    if (!m_filterEdit->hasFocus() || !t->isLive())
        showFilterBarFor(t);
    const bool sameFolder = t->model()->path() == m_pathBeforeReset;
    int row = focus.isEmpty() ? 0 : t->model()->rowOf(focus);
    if (row < 0)  // the focused item is gone (deleted, moved): stay where it was, not at the top
        row = sameFolder ? qBound(0, m_rowBeforeReset, qMax(0, t->model()->count() - 1)) : 0;
    if (t->isRemote())  // it answered: offer it again under recent servers
        Network::instance().rememberServer(locationAuthority(t->model()->path()));
    if (t->model()->path() == m_pathBeforeReset)
        m_view->verticalScrollBar()->setValue(m_scrollBeforeReset);  // refresh: keep the view still
    m_view->setCurrentRow(row);
    m_pathBeforeReset.clear();
    updateHeader();
    updateStatus();
    emit stateChanged();
}

void Panel::applyDefaultColumns()
{
    QHeaderView* h = m_view->header();
    const QFontMetrics fm(FileView::zoomed(theme().numberFont));
    h->setSectionResizeMode(FileModel::ColName, QHeaderView::Stretch);
    h->setSectionResizeMode(FileModel::ColExt, QHeaderView::Fixed);  // as wide as the longest extension
    h->setSectionResizeMode(FileModel::ColSize, QHeaderView::Fixed);  // and the widest size
    for (int c = FileModel::ColTime; c < FileModel::ColCount; ++c)
        h->setSectionResizeMode(c, QHeaderView::Interactive);
    m_view->setColumnWidth(FileModel::ColSize, fm.horizontalAdvance(QStringLiteral("999.9 MiB")) + 24);
    // Dates: room for the longer of both styles ("Yesterday 23:59", "2026-12-31 23:59").
    const int dateWidth = qMax(fm.horizontalAdvance(QStringLiteral("2026-12-31 23:59")),
                               fm.horizontalAdvance(FileModel::relativeDate(0, QDateTime::fromSecsSinceEpoch(86400 + 3600 * 23))));
    m_view->setColumnWidth(FileModel::ColTime, dateWidth + 24);
    m_view->setColumnWidth(FileModel::ColAttr, fm.horizontalAdvance(QStringLiteral("drwxr-xr-x")) + 24);
    const QFontMetrics list(FileView::zoomed(theme().listFont));
    for (int c : {int(FileModel::ColOwner), int(FileModel::ColGroup)})
        m_view->setColumnWidth(c, list.horizontalAdvance(QStringLiteral("username")) + 24);
    m_view->setColumnWidth(FileModel::ColOctal, fm.horizontalAdvance(QStringLiteral("0755")) + 24);
    m_view->setColumnWidth(FileModel::ColCreated, dateWidth + 24);
    m_view->setColumnWidth(FileModel::ColAccessed, dateWidth + 24);
    m_view->setColumnWidth(FileModel::ColLinkTarget, list.horizontalAdvance(QStringLiteral("../some/where/else")) + 24);
    // The type leads each row; attributes are in the info view, and can be
    // switched back on from the column header's menu, like the ones after them.
    for (int c = 0; c < FileModel::ColCount; ++c) {
        h->moveSection(h->visualIndex(c), c);
        h->setSectionHidden(c, c >= FileModel::ColAttr);
    }
    h->moveSection(h->visualIndex(FileModel::ColExt), 0);
}

namespace {

// One header's columns as layout entries; widths of hidden ones aren't kept.
QStringList layoutOf(QHeaderView* h, const QList<int>& autoHidden)
{
    QStringList out;
    for (int v = 0; v < h->count(); ++v) {
        const int c = h->logicalIndex(v);
        const QString id = FileModel::columnId(c);
        if (id.isEmpty())
            continue;
        const bool narrow = autoHidden.contains(c);  // hidden only while the panel is narrow
        if (h->isSectionHidden(c) && !narrow) {
            out << QLatin1Char('-') + id;
            continue;
        }
        if (c == FileModel::ColName || c == FileModel::ColExt || c == FileModel::ColSize) {  // what's left; fitted
            out << id;
            continue;
        }
        if (narrow)
            h->setSectionHidden(c, false);
        out << id + QLatin1Char(' ') + QString::number(h->sectionSize(c));
        if (narrow)
            h->setSectionHidden(c, true);
    }
    return out;
}

}  // namespace

QStringList Panel::columnLayout() const
{
    QHeaderView* h = m_view->header();
    if (!tab() || h->count() < FileModel::ColCount)
        return m_columnLayout;
    return layoutOf(h, m_view->autoHiddenColumns());
}

void Panel::setColumnLayout(const QStringList& layout)
{
    m_columnLayout = layout;
    m_headerState.clear();
    if (!tab() || m_view->header()->count() < FileModel::ColCount)
        return;  // the first tab shown applies it
    applyDefaultColumns();
    applyColumnLayout();
    m_view->columnsMadeForZoom();
    m_view->fitColumns();
}

void Panel::applyColumnLayout()
{
    QHeaderView* h = m_view->header();
    int visual = 0;
    for (const QString& entry : std::as_const(m_columnLayout)) {
        const bool hidden = entry.startsWith(QLatin1Char('-'));
        const QStringList parts = entry.mid(hidden ? 1 : 0).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const int c = parts.isEmpty() ? -1 : FileModel::columnOf(parts.first());
        if (c < 0)
            continue;  // from a newer version
        h->moveSection(h->visualIndex(c), visual++);
        bool ok = false;
        const int width = parts.value(1).toInt(&ok);
        if (ok && width > 0 && c != FileModel::ColName && c != FileModel::ColExt && c != FileModel::ColSize)  // older layouts kept these
            m_view->setColumnWidth(c, width);
        h->setSectionHidden(c, hidden && c != FileModel::ColName);
    }
    h->moveSection(h->visualIndex(FileModel::ColExt), 0);  // the type always leads
}

QStringList Panel::columnLayoutFromHeaderState(const QByteArray& state)
{
    if (state.isEmpty())
        return {};
    QStandardItemModel model(0, 5);  // Name, Ext, Size, Modified, Attributes
    QHeaderView h(Qt::Horizontal);
    h.setModel(&model);
    if (!h.restoreState(state) || h.count() != 5)
        return {};
    return layoutOf(&h, {});
}

// ------------------------------------------------------------ navigation

QString Panel::path() const
{
    DirTab* t = tab();
    return t ? t->path() : QString();
}

const FileEntry* Panel::currentEntry() const
{
    DirTab* t = tab();
    return t ? t->model()->entry(m_view->currentRow()) : nullptr;
}

QString Panel::currentName() const
{
    const FileEntry* e = currentEntry();
    return e ? e->name : QString();
}

QString Panel::currentPath() const
{
    const FileEntry* e = currentEntry();
    if (!e || e->isParent)
        return {};
    return joinPath(path(), e->name);
}

QStringList Panel::selectedPaths() const
{
    DirTab* t = tab();
    if (!t)
        return {};
    if (!m_override.isEmpty())
        return m_override;
    QStringList out;
    for (const QString& n : t->model()->markedNames())
        out.append(joinPath(t->path(), n));
    if (out.isEmpty() && !currentPath().isEmpty())
        out.append(currentPath());
    return out;
}

bool Panel::selectionHasFolder() const
{
    DirTab* t = tab();
    if (!t || !m_override.isEmpty())
        return false;
    if (t->model()->stats().markedFiles + t->model()->stats().markedDirs > 0)
        return t->model()->stats().markedDirs > 0;
    const FileEntry* e = currentEntry();
    return e && e->isDir && !e->isParent;
}

// A pinned tab stays where it is: somewhere else opens in a new tab.
static bool staysPinned(const DirTab* t)
{
    return t && t->pinned && !t->isSearch();
}

void Panel::navigate(const QString& p, const QString& focus)
{
    // A bookmark on such a server: mounted first, as Connect does.
    if (const QString uri = addressToMount(p); !uri.isEmpty()) {
        connectTo(uri);
        return;
    }
    DirTab* t = tab();
    if (staysPinned(t) && p != t->path())
        addTab(p, true, 0, focus);
    else if (t)
        t->navigate(p, focus);
}

void Panel::refresh()
{
    if (DirTab* t = tab())
        t->refresh();
}

void Panel::openCurrent()
{
    const FileEntry* e = currentEntry();
    if (!e)
        return;
    if (e->isParent)
        goUp();
    else if (e->isDir || (!inArchive() && !isRemote() && isArchiveName(e->name)))
        navigate(joinPath(path(), e->name));
    else
        emit openFileRequested(joinPath(path(), e->name));
}

void Panel::stepInto()
{
    const FileEntry* e = currentEntry();
    if (e && (e->isParent || e->isDir || (!inArchive() && !isRemote() && isArchiveName(e->name))))
        openCurrent();
}

void Panel::enterCurrent()
{
    const FileEntry* e = currentEntry();
    if (!e || e->isParent)
        return;
    navigate(joinPath(path(), e->name));
}

bool Panel::isRemote() const
{
    DirTab* t = tab();
    return t && t->isRemote();
}

bool Panel::inArchive() const
{
    DirTab* t = tab();
    return t && t->inArchive();
}

QString Panel::archivePath() const
{
    DirTab* t = tab();
    return t ? t->archivePath() : QString();
}

QString Panel::innerPath(const QString& p) const
{
    const QString a = archivePath();
    if (a.isEmpty() || !p.startsWith(a))
        return {};
    return p.mid(a.size() + 1);
}

void Panel::goUp()
{
    DirTab* t = tab();
    if (t && t->isSearch()) {
        leaveResults();
    } else if (staysPinned(t)) {
        const QString p = t->path();
        if (p != QLatin1String("/") && !p.isEmpty())
            navigate(parentPath(p), baseName(p));
    } else if (t) {
        t->goUp();
    }
}

void Panel::back()
{
    DirTab* t = tab();
    if (t && t->isSearch())
        leaveResults();
    else if (staysPinned(t) && t->canGoBack())
        navigate(t->backPath());
    else if (t)
        t->back();
}

DirTab* Panel::resultsTab()
{
    DirTab* t = tab();
    if (!t || t->isSearch())
        return t;
    DirTab* r = addTab(t->path(), true);
    r->madeForSearch = true;
    r->cameFrom = t;
    return r;
}

void Panel::leaveResults()
{
    DirTab* t = tab();
    if (!t || !t->isSearch())
        return;
    if (!t->madeForSearch || m_tabs.size() < 2) {
        t->goUp();  // back to the folder searched, in this tab
        return;
    }
    t->cancelSearch();
    const QPointer<DirTab> from = t->cameFrom;
    closeCurrentTab();
    if (from && tabIndexOf(from) >= 0)
        showTab(tabIndexOf(from));
    m_view->setFocus();
}

std::vector<DirTab*> Panel::keptTabs() const
{
    std::vector<DirTab*> out;
    for (DirTab* t : m_tabs)
        if (!(t->madeForSearch && t->isSearch()))
            out.push_back(t);
    return out;
}

int Panel::currentTabIndex() const
{
    DirTab* t = tab();
    if (t && t->madeForSearch && t->isSearch() && t->cameFrom)
        t = t->cameFrom;
    const std::vector<DirTab*> kept = keptTabs();
    const auto it = std::find(kept.begin(), kept.end(), t);
    return it == kept.end() ? 0 : int(it - kept.begin());
}

void Panel::forward()
{
    DirTab* t = tab();
    if (staysPinned(t) && t->canGoForward())
        navigate(t->forwardPath());
    else if (t)
        t->forward();
}

void Panel::cancelLoading()
{
    DirTab* t = tab();
    if (t && t->isSearch()) {
        if (t->isSearching()) {
            t->cancelSearch();
            showMessage(tr("Search stopped"));
        } else {
            leaveResults();
        }
        return;
    }
    if (t && t->isLoading()) {
        t->cancelLoading();
        showMessage(tr("Cancelled"));
        updateHeader();
    }
}

// ---------------------------------------------------------- sort & marks

SortSpec Panel::sortSpec() const
{
    return tab() ? tab()->model()->sortSpec() : m_sort;
}

void Panel::syncSortIndicator()
{
    QSignalBlocker block(m_view->header());
    const SortSpec s = sortSpec();
    m_view->header()->setSortIndicator(int(s.column), s.descending ? Qt::DescendingOrder : Qt::AscendingOrder);
}

void Panel::setDefaultSortSpec(const SortSpec& spec)
{
    m_sort = spec;
    for (DirTab* t : m_tabs) {
        t->setDefaultSortSpec(spec);
        if (t->isSearch())
            continue;
        const SortSpec want =
            FolderViews::enabled() && !t->path().isEmpty()
                ? FolderViews::instance().get(t->path()).sort.value_or(spec)
                : spec;
        if (t->model()->sortSpec() != want)
            t->model()->setSortSpec(want);
    }
    syncSortIndicator();
    m_view->scrollTo(m_view->currentIndex());
}

void Panel::setSortSpec(const SortSpec& spec)
{
    DirTab* cur = tab();
    if (FolderViews::enabled() && cur && !cur->isSearch() && !cur->path().isEmpty()) {
        if (cur->model()->sortSpec() != spec)
            cur->model()->setSortSpec(spec);
        syncSortIndicator();
        m_view->scrollTo(m_view->currentIndex());
        FolderViews::instance().setSort(cur->path(), spec);
        return;
    }
    if (cur && cur->isSearch()) {
        if (cur->model()->sortSpec() != spec)
            cur->model()->setSortSpec(spec);
        syncSortIndicator();
        m_view->scrollTo(m_view->currentIndex());
        return;
    }
    m_sort = spec;
    for (DirTab* t : m_tabs) {
        t->setDefaultSortSpec(spec);
        if (t->model()->sortSpec() != spec)
            t->model()->setSortSpec(spec);
    }
    syncSortIndicator();
    m_view->scrollTo(m_view->currentIndex());
}

void Panel::resetFolderView()
{
    DirTab* t = tab();
    if (!t || t->isSearch() || t->path().isEmpty())
        return;
    const bool had = FolderViews::instance().has(t->path());
    FolderViews::instance().reset(t->path());
    if (t->model()->sortSpec() != m_sort)
        t->model()->setSortSpec(m_sort);
    t->gridView = false;
    syncSortIndicator();
    applyViewMode();
    emit stateChanged();
    showMessage(had ? tr("Folder view reset to default") : tr("This folder already uses the default view"));
}

void Panel::applyFolderViews()
{
    const bool perFolder = FolderViews::enabled();
    for (DirTab* t : m_tabs) {
        if (t->isSearch() || t->path().isEmpty())
            continue;
        if (perFolder) {
            const FolderView fv = FolderViews::instance().get(t->path());
            const SortSpec wantSort = fv.sort.value_or(m_sort);
            if (t->model()->sortSpec() != wantSort)
                t->model()->setSortSpec(wantSort);
            t->gridView = fv.gridView.value_or(false);
        } else {
            if (t->model()->sortSpec() != m_sort)
                t->model()->setSortSpec(m_sort);
        }
    }
    syncSortIndicator();
    applyViewMode();
    emit stateChanged();
}

void Panel::onFolderViewChanged(const QString& changedPath)
{
    if (!FolderViews::enabled())
        return;
    bool touchedCurrent = false;
    for (DirTab* t : m_tabs) {
        if (t->isSearch() || t->path().isEmpty())
            continue;
        if (!changedPath.isEmpty() && FolderViews::normalizePath(t->path()) != changedPath)
            continue;
        const FolderView fv = FolderViews::instance().get(t->path());
        const SortSpec wantSort = fv.sort.value_or(m_sort);
        if (t->model()->sortSpec() != wantSort)
            t->model()->setSortSpec(wantSort);
        t->gridView = fv.gridView.value_or(false);
        if (t == tab())
            touchedCurrent = true;
    }
    if (touchedCurrent) {
        syncSortIndicator();
        applyViewMode();
        emit stateChanged();
    }
}

void Panel::sortBy(SortColumn column)
{
    SortSpec s = sortSpec();
    if (s.column == column) {
        s.descending = !s.descending;
    } else {
        s.column = column;
        // Newest / biggest first is what you want for those columns.
        s.descending = column == SortColumn::Time || column == SortColumn::Size || column == SortColumn::Created ||
                       column == SortColumn::Accessed;
    }
    setSortSpec(s);
    emit stateChanged();
}

void Panel::setShowHidden(bool on)
{
    m_showHidden = on;
    for (DirTab* t : m_tabs)
        t->setShowHidden(on);
}

void Panel::markGroup(int mode)
{
    DirTab* t = tab();
    if (!t)
        return;
    if (mode == 0) {
        t->model()->invertMarks();
        return;
    }
    static QString lastPattern = QStringLiteral("*.*");
    bool ok = false;
    const QString pattern = QInputDialog::getText(
        this, mode > 0 ? tr("Mark files") : tr("Unmark files"),
        tr("Patterns, separated by spaces or ';'. Add a trailing / for folders (e.g. build/):"), QLineEdit::Normal,
        lastPattern, &ok);
    if (!ok || pattern.trimmed().isEmpty())
        return;
    lastPattern = pattern;
    t->model()->markByPattern(pattern, mode > 0);
}

void Panel::markAll(bool on)
{
    if (DirTab* t = tab())
        t->model()->markAll(on);
}

void Panel::showTransfer(Job* job)
{
    if (!job) {
        m_transferLine->hide();
        return;
    }
    const Job::Snapshot s = job->snapshot();
    const int permille = s.bytesTotal > 0 ? int(1000 * s.bytesDone / s.bytesTotal)
                                          : (s.filesTotal > 0 ? int(1000 * s.filesDone / s.filesTotal) : 0);
    m_transferLine->setValue(permille);
    m_transferLine->setToolTip(job->title());
    if (m_transferLine->isHidden()) {
        placeTransferLine();
        m_transferLine->show();
        m_transferLine->raise();
    }
}

bool Panel::showsTransfer() const
{
    return !m_transferLine->isHidden();
}

void Panel::placeTransferLine()
{
    m_transferLine->setGeometry(8, m_header->height() - 2, qMax(0, m_header->width() - 16), 2);
}

void Panel::markNames(const QStringList& names)
{
    DirTab* t = tab();
    if (!t)
        return;
    QSet<QString> set;
    for (const QString& n : names)
        set.insert(n.startsWith(QLatin1Char('/')) ? baseName(n) : n);
    t->model()->setMarkedNames(set);
}

void Panel::computeCurrentSize()
{
    const FileEntry* e = currentEntry();
    if (e && e->isDir && !e->isParent)
        tab()->computeSize(e->name);
}

void Panel::computeAllSizes()
{
    if (DirTab* t = tab())
        t->computeAllSizes();
}

void Panel::startRename()
{
    QString why;
    if (inArchive() && !canUpdateArchive(archivePath(), &why)) {
        showMessage(why, true);
        return;
    }
    if (m_view->toggleRenameSelection())
        return;
    const FileEntry* e = currentEntry();
    if (!e || e->isParent)
        return;
    m_view->edit(m_view->model()->index(m_view->currentRow(), FileModel::ColName));
}

void Panel::expectName(const QString& name)
{
    if (DirTab* t = tab())
        t->expectName(name);
}

void Panel::doRename(const QString& from, const QString& to)
{
    if (to.contains(QLatin1Char('/')) && !(tab() && tab()->isSearch())) {
        showMessage(tr("A name cannot contain '/'"), true);
        return;
    }
    if (from.contains(QLatin1Char('/')) && !to.contains(QLatin1Char('/'))) {
        // In search results names are relative paths: keep the folder part.
        doRename(from, from.left(from.lastIndexOf(QLatin1Char('/')) + 1) + to);
        return;
    }
    const QString dir = path();
    if (inArchive()) {
        emit archiveRenameRequested(joinPath(dir, from), joinPath(dir, to));
        if (DirTab* t = tab())
            t->expectName(to);
        return;
    }
    QPointer<Panel> self(this);
    QPointer<DirTab> t(tab());
    ioPool()->start([self, t, dir, from, to] {
        const int err = renameNoReplaceAt(joinPath(dir, from), joinPath(dir, to));
        postToUi([self, t, err, dir, from, to] {
            if (!self)
                return;
            if (err) {
                self->showMessage(tr("Cannot rename %1: %2").arg(from, errnoString(err)), true);
                return;
            }
            emit self->renamed(dir, from, to);
            if (t)
                t->expectName(to);
        });
    });
}

// ---------------------------------------------------------- quick search

void Panel::setVimKeys(bool on)
{
    m_view->setVimKeys(on);
}

void Panel::setArrowFolders(bool on)
{
    m_view->setArrowFolders(on);
}

void Panel::setTypeToFilter(bool on)
{
    g_typeToFilter = on;
}

bool Panel::typeToFilter()
{
    return g_typeToFilter;
}

void Panel::startQuickSearch(const QString& text)
{
    // Typing in the list filters by default; modal "/" passes empty text and
    // always opens quick search so n / N keep working.
    if (!text.isEmpty() && g_typeToFilter) {
        if (DirTab* t = tab())
            showFilterBarFor(t);
        m_filterBar->show();
        m_filterEdit->setText(text);
        m_filterEdit->setFocus();
        m_filterEdit->end(false);
        return;
    }
    m_search->setText(text);
    positionSearch();
    m_search->show();
    m_search->raise();
    m_search->setFocus();
    quickSearchFind(1, true);
}

void Panel::positionSearch()
{
    const int w = qMin(260, m_view->width() - 20);
    m_search->setFixedWidth(w);
    m_search->move(10, m_view->height() - m_search->sizeHint().height() - 10);
}

void Panel::quickSearchFind(int direction, bool includeCurrent)
{
    DirTab* t = tab();
    if (!t)
        return;
    const FileModel* m = t->model();
    const QString needle = m_search->text();
    const int n = m->count();
    if (needle.isEmpty() || n == 0)
        return;
    const int start = m_view->currentRow();
    // Prefix matches first; fall back to substring matches.
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = includeCurrent ? 0 : 1; i <= n; ++i) {
            const int row = ((start + direction * i) % n + n) % n;
            const FileEntry* e = m->entry(row);
            const bool hit = pass == 0 ? e->name.startsWith(needle, Qt::CaseInsensitive)
                                       : e->name.contains(needle, Qt::CaseInsensitive);
            if (hit && !e->isParent) {
                m_view->setCurrentRow(row);
                m_search->setProperty("miss", false);
                setThemeStyle(m_search, QStringLiteral(
                    "QLineEdit { background: @header; color: @text; border: 1px solid @accent;"
                    "  border-radius: 12px; padding: 3px 10px; }"));
                return;
            }
        }
    }
    setThemeStyle(m_search, QStringLiteral(
        "QLineEdit { background: @header; color: @error; border: 1px solid @error;"
        "  border-radius: 12px; padding: 3px 10px; }"));
}

void Panel::endQuickSearch()
{
    if (!m_search->isVisible())
        return;
    if (!m_search->text().isEmpty())
        m_lastSearch = m_search->text();  // for vim's n / N
    m_search->hide();
    m_view->setFocus();
}

// ---------------------------------------------------------- presentation

void Panel::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    m_view->setActive(active);
    updateActiveStyle();
    if (m_active && !path().isEmpty())
        window()->setWindowTitle(QStringLiteral("Tandem — %1").arg(path()));
    update();
}

void Panel::updateActiveStyle()
{
    // The open tab's number lights up in the active panel (see TabStrip).
    setThemeStyle(m_tabRow, QStringLiteral("#tabRow { background: transparent; }"));
    m_tabBar->setProperty("panelActive", m_active);
    m_tabBar->update();
    // The active panel's path sits on a bar in the accent colour (unless turned
    // off in Appearance): which panel the keys go to is plain from across the room.
    const bool lit = m_active && FileView::highlightActiveHeader();
    setThemeStyle(m_header, lit ? QStringLiteral(
        "#panelHeader { background: @accent; }"
        "QLineEdit { background: transparent; color: @accentText; font-weight: 600; }"
        "QToolButton#crumb { color: @accentText; border: 1px solid transparent; padding: 1px 3px; border-radius: 0; font-weight: 700; }"
        "QToolButton#crumb::menu-indicator { image: none; width: 0px; }"
        "QToolButton#crumb:hover { border-color: @accentText; }"
        "QLabel { color: @accentText; }"
        "QLabel#branch, QLabel#place { color: @accentText; border: 1px solid @accentText; border-radius: 3px; padding: 1px 7px; }"
        "QToolButton#searchChip { color: @accent; background: @accentText; border: none; border-radius: 3px; padding: 1px 8px; }"
        "QToolButton#star { color: @accentText; border: none; padding: 1px 6px; border-radius: 3px; }"
        "QToolButton#star:hover { border: 1px solid @accentText; }"
        "QToolButton#star[on=\"true\"] { color: @accentText; }")
                                : QStringLiteral(
        "#panelHeader { background: @header; }"
        "QLineEdit { background: transparent; color: @text; font-weight: 600; }"
        "QToolButton#crumb { color: @text; border: 1px solid transparent; padding: 1px 3px; border-radius: 0; font-weight: 700; }"
        "QToolButton#crumb::menu-indicator { image: none; width: 0px; }"
        "QToolButton#crumb:hover { border-color: @control; }"
        "QLabel { color: @dimText; }"
        "QLabel#branch, QLabel#place { color: @dimText; border: 1px solid @control; border-radius: 3px; padding: 1px 7px; }"
        "QToolButton#searchChip { color: @text; background: @border; border: none; border-radius: 3px; padding: 1px 8px; }"
        "QToolButton#star { color: @dimText; border: none; padding: 1px 6px; border-radius: 3px; }"
        "QToolButton#star:hover { color: @text; }"
        "QToolButton#star[on=\"true\"] { color: @accent; }"));
    m_freeLabel->setProperty("onAccent", lit);
    m_freeLabel->update();
    m_view->updateHeaderStyle();
    updateMountIcon();
}

// What the folder is on (drive, server, archive), in the header's text colour.
void Panel::updateMountIcon()
{
    DirTab* t = tab();
    const QColor c = (m_active && FileView::highlightActiveHeader()) ? theme().accentText : theme().text;
    m_mountButton->setIcon(t && t->inArchive()  ? IconCache::glyph("package-x-generic", "application-x-archive", c)
                           : t && t->isRemote() ? IconCache::glyph("network-server", "folder-remote", c)
                                                : IconCache::glyph("drive-harddisk", "folder", c));
}

// A card under the tabs: the active one framed in the accent, the other in
// a quiet line.
void Panel::paintEvent(QPaintEvent*)
{
    const Theme& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double w = m_active ? 3 : 2;
    const QRectF card = QRectF(rect()).adjusted(kCardInset + w / 2, kCardInset + w / 2, -kCardInset - w / 2, -kCardInset - w / 2);
    p.setPen(QPen(m_active ? t.accent : t.control, w));
    p.setBrush(t.base);
    p.drawRoundedRect(card, kCardRadius, kCardRadius);
}

void Panel::updateHeader()
{
    DirTab* t = tab();
    if (!t)
        return;
    m_pathBar->setPath(t->path());
    updateSearchUi();
    m_branchLabel->setVisible(!t->gitBranch().isEmpty());
    m_branchLabel->setText(QStringLiteral("⎇ %1").arg(t->gitBranch()));
    // On a server: which one, and how (sftp, smb).
    const QUrl url(t->path());
    m_placeLabel->setVisible(t->isRemote() && !url.host().isEmpty());
    m_placeLabel->setText(QStringLiteral("%1 · %2").arg(url.host(), url.scheme()));
    m_branchLabel->setToolTip(tr("Git branch"));
    updateMountIcon();
    if (t->inArchive())
        m_mountButton->setToolTip(tr("Inside archive %1").arg(t->archivePath()));
    else
        updateKeyHints();
    if (t->freeBytes() >= 0 && t->totalBytes() > 0)  // GVfs/FUSE often report 0 of 0
        static_cast<SpaceChip*>(m_freeLabel)->set(t->freeBytes(), t->totalBytes());
    else
        static_cast<SpaceChip*>(m_freeLabel)->set(0, 0);
    if (m_active)
        window()->setWindowTitle(QStringLiteral("Tandem — %1").arg(path()));
    updateStar();
}

QWidget* Panel::starButton() const
{
    return m_star;
}

void Panel::updateStar()
{
    DirTab* t = tab();
    // Search results and archives aren't places to come back to.
    m_star->setVisible(t && !t->isSearch() && !t->inArchive());
    if (!t)
        return;
    const QString p = t->path();
    const bool on = FolderHistory::instance().isPinned(p);
    const QString key = on ? FolderHistory::instance().bookmarkKey(p) : QString();
    m_star->setText(on ? (key.isEmpty() ? QStringLiteral("★") : QStringLiteral("★ ") + key) : QStringLiteral("☆"));
    m_star->setToolTip(!on            ? tr("Bookmark this folder")
                       : key.isEmpty() ? tr("Bookmarked: click to give it a key, or remove it")
                                       : tr("Bookmarked as “%1”: click to change the key, or remove it").arg(key));
    if (m_star->property("on").toBool() != on) {
        m_star->setProperty("on", on);
        m_star->style()->unpolish(m_star);  // the style sheet colours ★ by this
        m_star->style()->polish(m_star);
    }
}

void Panel::updateStatus()
{
    const Theme& t = theme();
    DirTab* tb = tab();
    QString text;
    QColor color = t.dimText;
    if (!m_message.isEmpty()) {
        text = m_message;
        color = m_messageError ? t.error : t.text;
    } else if (tb && tb->isSearch() && tb->isSearching() && !tb->isLive()) {
        text = tr("Searching %1 for “%2” …  %3 found   ·   Esc: stop")
                   .arg(tb->searchSpec().root, tb->searchSpec().query)
                   .arg(tb->searchFound());
        color = t.accent;
    } else if (tb && tb->isLoading() && !m_loadingTimer.isActive()) {
        text = tr("Loading %1 …   ·   Esc: stop").arg(tb->loadingPath());
        color = t.accent;
    } else if (tb) {
        const FileModel::Stats s = tb->model()->stats();
        if (tb->isLive())
            m_filterInfo->setText(tr("%1 of %2 found").arg(tb->searchFound()).arg(tb->liveTotal()) +
                                  (tb->isSearching() ? QStringLiteral(" …") : QString()));
        else if (!tb->model()->filter().isEmpty())
            m_filterInfo->setText(tr("%1 shown, %2 hidden").arg(s.files + s.dirs).arg(tb->model()->hiddenByFilter()));
        if (s.markedFiles + s.markedDirs > 0) {
            text = tr("%1 of %2 files, %3 of %4 folders marked   ·   %5 of %6")
                       .arg(s.markedFiles).arg(s.files).arg(s.markedDirs).arg(s.dirs)
                       .arg(formatSize(s.markedBytes), formatSize(s.bytes));
            color = t.mark;
        } else {
            text = tr("%1, %2   ·   %3")
                       .arg(plural(tr("%n file(s)", nullptr, s.files), s.files),
                            plural(tr("%n folder(s)", nullptr, s.dirs), s.dirs),
                            formatSize(s.bytes));
        }
    }
    if (const int v = m_view->visualMode())  // modal keys: say which mode the keys are in
        text = (v > 0 ? tr("VISUAL") : tr("VISUAL (unmark)")) + QStringLiteral("   ·   ") + text;
    m_status->setText(text);
    // As HTML, so that a long one wraps.
    m_status->setToolTip(text.isEmpty() ? QString() : QStringLiteral("<p>%1</p>").arg(text.toHtmlEscaped()));
    QPalette pal = m_status->palette();
    pal.setColor(QPalette::WindowText, color);
    m_status->setPalette(pal);
    emit statusChanged();
}

void Panel::showMessage(const QString& text, bool error)
{
    m_message = text;
    m_messageError = error;
    m_messageTimer.start(error ? 6000 : 2500);
    updateStatus();
}

void Panel::startSearchBar()
{
    if (isRemote()) {
        showMessage(tr("Searching on servers isn't supported yet"), true);
        return;
    }
    if (inArchive()) {
        showMessage(tr("Searching inside archives isn't supported yet"), true);
        return;
    }
    DirTab* t = tab();
    if (t && t->isSearch()) {
        m_searchEdit->setText(t->searchSpec().query);
        m_searchAll->setChecked(t->searchSpec().all);
    }
    m_searchBar->show();
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
    updateSearchUi();
}

void Panel::runSearch()
{
    DirTab* t = tab();
    const QString q = m_searchEdit->text().trimmed();
    if (!t || q.isEmpty())
        return;
    SearchSpec spec;
    spec.root = t->isSearch() ? t->searchSpec().root : path();
    spec.query = q;
    spec.contents = true;
    spec.all = m_searchAll->isChecked();
    resultsTab()->startSearch(spec);
    m_searchBar->hide();  // the header chip shows the search; Alt+F7 brings the bar back, filled in
    m_view->setFocus();
}

void Panel::updateSearchUi()
{
    DirTab* t = tab();
    const bool search = t && t->isSearch();
    m_searchChip->setVisible(search);
    if (!search) {
        m_searchInfo->clear();
        return;
    }
    const SearchSpec& s = t->searchSpec();
    const QString count = t->isSearching() ? tr("%1 found…").arg(t->searchFound()) : tr("%1 found").arg(t->searchFound());
    m_searchChip->setText(QStringLiteral("⌕ “%1”  ·  %2  ✕").arg(s.query, count));
    m_searchInfo->setText(t->searchError().isEmpty() ? count : t->searchError());
}

void Panel::startFilter()
{
    DirTab* t = tab();
    if (t && t->isLive()) {  // Ctrl+F in the live search: this folder only, same words
        toggleFilterDepth();
        return;
    }
    if (t)
        showFilterBarFor(t);
    m_filterBar->show();
    m_filterEdit->setFocus();
    m_filterEdit->selectAll();
}

void Panel::startDeepFilter()
{
    if (inArchive()) {
        showMessage(tr("Searching inside archives isn't supported yet"), true);
        return;
    }
    DirTab* t = tab();
    if (!t)
        return;
    if (!t->isLive()) {
        const QString words = t->model()->filter();
        const QString root = t->isSearch() ? t->searchSpec().root : path();
        if (!t->isSearch())
            t->model()->setFilter({});  // the words go along to the results
        t = resultsTab();
        t->startLiveSearch(root, m_filterAll->isChecked());
        t->setLiveQuery(words);
    }
    showFilterBarFor(t);
    m_filterEdit->setFocus();
    m_filterEdit->selectAll();
}

// The bar as the tab needs it: the live search's words, or the folder's filter.
void Panel::showFilterBarFor(DirTab* t)
{
    const bool live = t->isLive();
    m_filterLabel->setText(live ? tr("Filter with subfolders") : tr("Filter"));
    m_filterEdit->setPlaceholderText(live ? tr("words in the path or *.ext — Alt+S this folder only, Esc leaves")
                                          : tr("words or *.ext — Alt+S with subfolders, Esc clears, Enter/↓ back to the list"));
    {
        QSignalBlocker block(m_filterEdit);
        m_filterEdit->setText(live ? t->searchSpec().query : t->model()->filter());
    }
    if (!live)
        m_filterInfo->clear();
    m_filterAll->setVisible(live);
    if (live) {
        QSignalBlocker block(m_filterAll);
        m_filterAll->setChecked(t->searchSpec().all);
    }
    m_filterBar->setVisible(live || !t->model()->filter().isEmpty() || m_filterEdit->hasFocus());
    updateStatus();
}

// Alt+S in the bar: the same words, with or without subfolders.
void Panel::toggleFilterDepth()
{
    DirTab* t = tab();
    if (!t)
        return;
    const QString words = m_filterEdit->text();
    if (t->isLive()) {
        leaveResults();
        if (tab() != t) {  // back in the tab it came from
            tab()->model()->setFilter(words);
            showFilterBarFor(tab());
        } else {
            m_pendingFilter = words;  // the folder's listing is on its way
            m_filterLabel->setText(tr("Filter"));
        }
        m_filterBar->show();
        m_filterEdit->setFocus();
        return;
    }
    if (inArchive()) {
        startDeepFilter();  // says why not
        return;
    }
    const QString root = path();
    t->model()->setFilter({});  // the words go along to the results
    DirTab* r = resultsTab();
    r->startLiveSearch(root, m_filterAll->isChecked());
    r->setLiveQuery(words);
    showFilterBarFor(r);
    m_filterEdit->setFocus();
    m_filterEdit->end(false);
}

void Panel::clearFilter()
{
    if (DirTab* t = tab(); t && t->isLive())
        leaveResults();
    m_filterEdit->clear();
    m_filterBar->hide();
    if (DirTab* t = tab())
        t->model()->setFilter({});
    m_view->setFocus();
}

void Panel::focusPathEdit()
{
    m_pathBar->startEditing();
}

// Thumbnails are remembered per folder (turned on in ~/Pictures, they're
// there whenever ~/Pictures is open).

void Panel::applyViewMode()
{
    DirTab* t = tab();
    m_view->setThumbnails(t && !t->isSearch() && t->gridView);
    syncZoom();
}

void Panel::syncZoom()
{
    const QSignalBlocker block(m_zoom);
    if (m_view->thumbnails()) {
        m_zoom->setRange(ThumbGrid::kMinSize, ThumbGrid::kMaxSize);
        m_zoom->setValue(ThumbGrid::defaultSize());
    } else {
        m_zoom->setRange(FileView::kMinZoom, FileView::kMaxZoom);
        m_zoom->setValue(FileView::listZoom());
    }
}

void Panel::zoomBy(int step)
{
    const bool grid = m_view->thumbnails();
    if (step == 0)
        emit zoomRequested(grid, grid ? ThumbGrid::kDefaultSize : 100);
    else if (grid)
        emit zoomRequested(true, ThumbGrid::defaultSize() + step * ThumbGrid::kSizeStep);
    else
        emit zoomRequested(false, FileView::listZoom() + step * FileView::kZoomStep);
}

void Panel::toggleThumbnails()
{
    DirTab* t = tab();
    if (!t)
        return;
    t->gridView = !t->gridView;
    applyViewMode();
    if (FolderViews::enabled() && !t->isSearch() && !t->path().isEmpty())
        FolderViews::instance().setGridView(t->path(), t->gridView);
}

void Panel::showMountMenu()
{
    showLocations();
}

// Mounts nobody browses to: system subvolumes, caches, temp space.
static bool isSystemMount(const MountPoint& m)
{
    if (m.isNetwork || m.isRemovable)
        return false;
    if (m.fsType == QLatin1String("tmpfs") || m.fsType == QLatin1String("efivarfs"))
        return true;
    for (const char* p : {"/var", "/tmp", "/usr", "/opt", "/srv", "/root", "/boot/efi", "/efi", "/nix", "/snap"})
        if (m.path == QLatin1String(p) || m.path.startsWith(QLatin1String(p) + QLatin1Char('/')))
            return true;
    const QString home = QDir::homePath();
    return home == m.path || home.startsWith(m.path + QLatin1Char('/'));  // "Home" covers it
}

namespace {

// A short tag for the kind of place: a URL scheme, GVfs mount or filesystem.
QString kindBadge(QString kind)
{
    kind = kind.toLower();
    if (kind.startsWith(QLatin1String("fuse.")))
        kind = kind.mid(5);
    if (kind == QLatin1String("sftp") || kind == QLatin1String("ssh"))
        return QStringLiteral("SSH");
    if (kind.startsWith(QLatin1String("smb")) || kind == QLatin1String("cifs"))
        return QStringLiteral("SMB");
    if (kind.startsWith(QLatin1String("dav")) || kind.startsWith(QLatin1String("webdav")))
        return QStringLiteral("DAV");
    if (kind.startsWith(QLatin1String("ftp")))
        return QStringLiteral("FTP");
    if (kind.startsWith(QLatin1String("nfs")))
        return QStringLiteral("NFS");
    if (kind == QLatin1String("fuseblk"))
        return QStringLiteral("FUSE");
    return kind.toUpper();
}

// "/run/user/1000/gvfs/smb-share:server=nas,share=media" → "smb-share".
QString gvfsKind(const QString& path)
{
    const int at = path.indexOf(QLatin1String("/gvfs/"));
    if (at < 0)
        return {};
    const QString name = path.mid(at + 6).section(QLatin1Char('/'), 0, 0);
    return name.section(QLatin1Char(':'), 0, 0);
}

}  // namespace

QList<PopupItem> Panel::locationItems()
{
    QList<PopupItem> items;
    auto add = [&](const QString& section, const QIcon& icon, const QString& title, const QString& subtitle,
                   const QString& key, std::function<void()> run, const QString& hint = {},
                   const QString& badge = {}) {
        PopupItem it;
        it.badge = badge;
        it.hintWhenCurrent = !key.isEmpty();  // per-item keys; actions show theirs always
        it.section = section;
        it.icon = icon;
        it.title = title;
        it.subtitle = subtitle;
        it.key = key;
        it.hint = hint;
        it.run = std::move(run);
        items << it;
    };
    const QString places = tr("Places"), drives = tr("Drives"), network = tr("Network"), recent = tr("Recent servers");
    add(places, IconCache::themed("user-home", "folder"), tr("Home"), QDir::homePath(), {},
        [this] { navigate(QDir::homePath()); });
    add(places, IconCache::themed("folder-root", "folder"), tr("Computer"), QStringLiteral("/"), {},
        [this] { navigate(QStringLiteral("/")); });
    add(places, IconCache::themed("user-trash", "user-trash-full"), tr("Trash"), tr("restore or delete for good"), {},
        [this] { emit trashRequested(); });

    // The bookmarks have a list of their own: one place to go, change and remove them.
    const int bookmarks = int(FolderHistory::instance().pinnedBookmarks().size());
    add(places, IconCache::themed("bookmarks", "folder"), tr("Bookmarks…"),
        bookmarks ? plural(tr("%n folder(s)", nullptr, bookmarks), bookmarks) : tr("none yet: %1 bookmarks this folder")
                                                                  .arg(Keymap::instance().keyText(QStringLiteral("bookmark-this-folder"))),
        {}, [this] { emit bookmarksRequested(); }, Keymap::instance().keyText(QStringLiteral("bookmarks-key-chains")));

    for (const MountPoint& m : listMounts()) {
        if (m.path == QLatin1String("/") || isSystemMount(m))
            continue;
        const char* icon = m.isNetwork ? "network-server" : (m.isRemovable ? "drive-removable-media" : "drive-harddisk");
        add(m.isNetwork ? network : drives, IconCache::themed(icon, "drive-harddisk"), baseName(m.path),
            m.path, QStringLiteral("mount:") + m.path, [this, p = m.path] { navigate(p); },
            m.isRemovable ? tr("Del ⏏") : QString(), kindBadge(m.fsType));
        if (m.isRemovable)
            items.last().menu = {{tr("Open"), [this, p = m.path] { navigate(p); }},
                                 {tr("Eject"), [this, p = m.path] { disconnectMount(p); }}};
    }
    for (const Place& pl : Network::instance().places()) {
        const QIcon icon = IconCache::themed(pl.iconName.toUtf8().constData(),
                                             pl.network ? "network-server" : "drive-removable-media");
        if (!pl.path.isEmpty()) {
            const auto r = remoteRootOf(pl.path);
            const QString kind = gvfsKind(pl.path);
            const QString label = r ? r->label.section(QLatin1String("://"), -1) : pl.path;
            add(pl.network ? network : drives, icon, pl.name, label,
                QStringLiteral("mount:") + pl.path, [this, p = pl.path] { navigate(p); }, tr("Del ⏏"),
                kind.isEmpty() ? QString() : kindBadge(kind));
            items.last().menu = {{tr("Open"), [this, p = pl.path] { navigate(p); }},
                                 {tr("Eject"), [this, p = pl.path] { disconnectMount(p); }}};
        } else {
            add(pl.network ? network : drives, icon, pl.name, tr("not mounted: Enter mounts it"), {}, [this, id = pl.volumeId] {
                showMessage(tr("Mounting…"));
                QPointer<Panel> self(this);
                Network::instance().mountVolume(id, this, [self](const QString& path, const QString& error) {
                    if (!self)
                        return;
                    if (!error.isEmpty())
                        self->showMessage(error, true);
                    else
                        self->navigate(path);
                });
            });
        }
    }
    const QString saved = tr("Servers");
    // An address without its scheme: the badge names the kind.
    auto bare = [](const QString& uri) { return uri.section(QLatin1String("://"), 1); };
    for (const SavedServer& s : ServerList::instance().servers()) {
        const QString uri = s.uri();
        add(saved, IconCache::themed(s.type == QLatin1String("smb") ? "folder-remote" : "network-server", "network-server"),
            s.name, bare(uri), QStringLiteral("saved:") + uri, [this, uri] { connectTo(uri); }, tr("Ctrl+E edits"),
            kindBadge(s.type));
        items.last().menu = {{tr("Connect"), [this, uri] { connectTo(uri); }},
                             {tr("Edit…"), [this, uri] { emit serversRequested(uri); }}};
    }
    add(saved, IconCache::themed("preferences-system-network", "network-server"), tr("Edit servers…"),
        tr("add, change, import from the SSH config"), {}, [this] { emit serversRequested({}); });
    for (const QString& uri : Network::instance().recentServers()) {
        if (ServerList::instance().find(uri))
            continue;  // saved: listed above, under its name
        const QUrl u(uri);
        const QString title = u.host().isEmpty() ? uri : (u.userName().isEmpty() ? u.host() : u.userName() + QLatin1Char('@') + u.host());
        QString where = u.port() > 0 ? QStringLiteral(":%1").arg(u.port()) : QString();
        if (u.path().size() > 1)
            where += u.path();
        add(recent, IconCache::themed("network-server", "folder-remote"), title, u.host().isEmpty() ? QString() : where,
            QStringLiteral("recent:") + uri, [this, uri] { connectTo(uri); }, tr("Ctrl+S: save   ·   Del: forget"),
            kindBadge(u.scheme()));
        items.last().menu = {{tr("Connect"), [this, uri] { connectTo(uri); }},
                             {tr("Save…"), [this, uri] { emit serversRequested(uri); }},
                             {tr("Forget"), [uri] { Network::instance().forgetServer(uri); }}};
    }
    add(QString(), IconCache::themed("network-connect", "network-server"), tr("Connect to server…"),
        tr("sftp, smb, WebDAV, ftp"), {}, [this] { showLocations(true); }, Keymap::instance().keyText(QStringLiteral("connect-to-server")));
    return items;
}

void Panel::showLocations(bool server)
{
    m_locationsForServer = server;
    if (!m_locations) {
        m_locations = new FuzzyPopup(window());
        // Typing a path or a server address goes there directly; asked for a
        // server (Ctrl+K), a bare host name is one too, over sftp, after what matches.
        m_locations->queryItem = [this](const QString& q) -> std::optional<PopupItem> {
            static const QRegularExpression host(QStringLiteral("^[A-Za-z0-9._-]+$"));
            const bool path = q.startsWith(QLatin1Char('/')) || q.startsWith(QLatin1Char('~'));
            const bool server = !path && (q.contains(QLatin1String("://")) || !normalizeServerUri(q).isEmpty()) &&
                                (q.contains(QLatin1Char('@')) || q.contains(QLatin1Char(':')));
            const bool bareHost = m_locationsForServer && !path && !server && host.match(q).hasMatch();
            if (bareHost) {
                PopupItem it;
                it.icon = IconCache::themed("network-connect", "network-server");
                it.title = tr("Connect to %1").arg(QStringLiteral("sftp://") + q);
                it.bonus = -1;  // after the servers it matches
                it.run = [this, q] { connectTo(QStringLiteral("sftp://") + q); };
                return it;
            }
            if (!path && !server)
                return std::nullopt;
            PopupItem it;
            it.icon = IconCache::themed(path ? "folder" : "network-connect", "folder");
            it.title = path ? tr("Go to %1").arg(q) : tr("Connect to %1").arg(q);
            it.run = [this, q] { goTo(q); };
            return it;
        };
        m_locations->keyHandler = [this](QKeyEvent* e, const PopupItem* it) {
            const bool saved = it && it->key.startsWith(QLatin1String("saved:"));
            const bool recent = it && it->key.startsWith(QLatin1String("recent:"));
            if (e->modifiers() == Qt::ControlModifier &&
                ((recent && e->key() == Qt::Key_S) || (saved && e->key() == Qt::Key_E))) {
                const QString uri = it->key.section(QLatin1Char(':'), 1);
                m_locations->hide();
                emit serversRequested(uri);
                return true;
            }
            if (e->key() != Qt::Key_Delete || !it)
                return false;
            if (it->key.startsWith(QLatin1String("recent:"))) {
                Network::instance().forgetServer(it->key.mid(7));
                m_locations->setItems(locationItems());
                return true;
            }
            if (it->key.startsWith(QLatin1String("mount:")) && !it->hint.isEmpty()) {
                const QString p = it->key.mid(6);
                m_locations->hide();
                disconnectMount(p);
                return true;
            }
            return false;
        };
    }
    emit activated(this);
    const QList<PopupItem> items = locationItems();
    if (!server) {
        m_locations->openUnder(m_mountButton, tr("Where to? Type to filter, or a path or server address"), items,
                               tr("Enter: open   ·   Del: remove or unmount   ·   Ctrl+E: edit   ·   Esc: close"));
        return;
    }
#ifdef Q_OS_MACOS
    const QString how = tr("sftp is built in; smb shares are mounted by macOS");
#else
    const QString how = tr("sftp and smb are built in; WebDAV and ftp are mounted with GVfs");
#endif
    m_locations->openUnder(m_mountButton, tr("Server: sftp://user@host/path, user@host:folder, smb://nas/share, or a name"),
                           items, how + tr("   ·   Enter: connect   ·   Esc: close"));
    // The servers first: the saved ones, else the recent ones.
    for (int i = 0; i < items.size(); ++i)
        if (items[i].key.startsWith(QLatin1String("saved:")) || items[i].key.startsWith(QLatin1String("recent:"))) {
            m_locations->selectRow(i);
            break;
        }
}

// What was typed as a place, in the path bar or Locations: a folder (relative
// to this one), a location on a server, or a server to connect to.
void Panel::goTo(QString text)
{
    text = takePassword(text.trimmed());
    if (isRemoteLocation(text) && hasBackend(text.section(QLatin1Char(':'), 0, 0))) {
        navigate(normalizeLocation(text));  // native: a location like any other
        return;
    }
    if (isRemoteLocation(path()) && !text.startsWith(QLatin1Char('/')) && !text.startsWith(QLatin1Char('~')) &&
        !isRemoteLocation(text)) {
        navigate(normalizeLocation(joinPath(path(), text)));  // relative, on the server
        return;
    }
    if (const QString uri = normalizeServerUri(text); !uri.isEmpty()) {
        connectTo(uri);
        return;
    }
    if (!text.startsWith(QLatin1Char('/')) && !text.startsWith(QLatin1Char('~')) &&
        !text.startsWith(QLatin1String("file:")))
        text = joinPath(path(), text);
    navigate(expandUserPath(text));
}

// "smb://bob:secret@nas": the backend gets the password for this session,
// the location (kept in tabs, history, settings) doesn't.
QString Panel::takePassword(const QString& text)
{
#ifdef Q_OS_MACOS
    // NetFS gets the password directly; it is never kept.
    if (QUrl(text).scheme().compare(QLatin1String("smb"), Qt::CaseInsensitive) == 0)
        return text;
#endif
    if (!isRemoteLocation(text))
        return text;
    QUrl u(text);
    if (u.password().isEmpty())
        return text;
    const QString password = u.password();
    u.setPassword(QString());
    const QString clean = u.toString();
    Backend* b = backendFor(clean);
    if (!b)
        return text;  // GVfs takes it from the address (and may keep it in the keyring)
    b->offerPassword(clean, u.userName(), password);
    return clean;
}

void Panel::connectTo(const QString& uriIn)
{
#ifdef Q_OS_MACOS
    // SMB shares are mounted by the system and then browsed as local folders.
    if (QUrl(uriIn).scheme().compare(QLatin1String("smb"), Qt::CaseInsensitive) == 0) {
        const QString clean =
            QUrl(uriIn).adjusted(QUrl::RemovePassword | QUrl::RemoveQuery | QUrl::RemoveFragment).toString();
        showMessage(tr("Connecting to %1 …").arg(clean));
        QPointer<Panel> self(this);
        QPointer<DirTab> from = tab();
        const QString fromPath = path();
        Network::instance().mount(uriIn, this, [self, from, fromPath, clean](const QString& path, const QString& error) {
            // The user went somewhere else meanwhile: don't yank the panel away.
            if (!self || self->tab() != from || self->path() != fromPath)
                return;
            if (!error.isEmpty()) {
                self->showMessage(error, true);
                return;
            }
            Network::instance().rememberServer(clean);
            self->navigate(path);
        });
        return;
    }
#endif
    const QString uri = takePassword(uriIn);
    if (hasBackend(uri.section(QLatin1Char(':'), 0, 0))) {  // built in: just go there
        if (!QUrl(uri).path().isEmpty()) {
            navigate(normalizeLocation(uri));
            return;
        }
        // No path: start in the login's home folder, which only the server
        // knows (asking it means connecting, so off the UI thread).
        showMessage(tr("Connecting to %1 …").arg(uri));
        QPointer<Panel> self(this);
        const QString root = normalizeLocation(uri);
        ioPool()->start([self, root] {
            Backend* b = backendFor(root);
            const QString home = b ? b->homeLocation(root) : root;
            postToUi([self, home] {
                if (self)
                    self->navigate(home);
            });
        });
        return;
    }
    if (!Network::available()) {
        showMessage(tr("Tandem was built without GIO: mount with sshfs/rclone and browse the folder"), true);
        return;
    }
    showMessage(tr("Connecting to %1 …").arg(uri));
    QPointer<Panel> self(this);
    const QString user = QUrl(uri).userName().isEmpty() ? QString::fromLocal8Bit(qgetenv("USER")) : QUrl(uri).userName();
    const bool wantsHome = uri.startsWith(QLatin1String("sftp://")) && (QUrl(uri).path().isEmpty() || QUrl(uri).path() == QLatin1String("/"));
    Network::instance().mount(uri, this, [self, uri, user, wantsHome](const QString& path, const QString& error) {
        if (!self)
            return;
        if (!error.isEmpty()) {
            self->showMessage(tr("%1: %2").arg(uri, error), true);
            return;
        }
        QUrl server(uri);  // remembered once it worked; the server, not the folder
        if (!server.host().isEmpty())
            server.setPath(QString());
        Network::instance().rememberServer(server.toString());
        // Off the UI thread (network round trips): right after a reconnect
        // the kernel can briefly still report the folder as missing, so wait
        // a moment for it. A bare sftp://host starts in the home folder.
        ioPool()->start([self, path, user, wantsHome] {
            for (int i = 0; i < 30 && !QFileInfo::exists(path); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const QString home = path + QStringLiteral("/home/") + user;
            const QString target = wantsHome && QFileInfo(home).isDir() ? home : path;
            postToUi([self, target] {
                if (self)
                    self->navigate(target);
            });
        });
    });
}

void Panel::disconnectMount(const QString& mountPath)
{
    QPointer<Panel> self(this);
    auto leave = [mountPath](Panel* p) {
        const QString cur = p->path();
        if (cur == mountPath || cur.startsWith(mountPath + QLatin1Char('/')))
            p->navigate(QDir::homePath());
    };
    // Step out first, so nothing in Tandem keeps the mount busy.
    leave(this);
    if (auto* w = window())
        for (Panel* p : w->findChildren<Panel*>())
            leave(p);
    showMessage(tr("Disconnecting…"));
    auto finish = [self, mountPath](const QString& error) {
        if (!self)
            return;
        if (error.isEmpty())
            self->showMessage(tr("Disconnected %1").arg(mountPath));
        else
            self->showMessage(error, true);
    };
    if (Network::instance().canUnmount(mountPath)) {
        Network::instance().unmount(mountPath, this, finish);
        return;
    }
    // A kernel/FUSE mount GIO doesn't manage (sshfs, rclone, …).
    auto* proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [proc, finish](int code) {
        const QString err = QString::fromLocal8Bit(proc->readAllStandardError()).trimmed();
        proc->deleteLater();
        finish(code == 0 ? QString() : (err.isEmpty() ? tr("Could not unmount") : err));
    });
    proc->start(QStringLiteral("umount"), {mountPath});
}

bool Panel::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == m_header && e->type() == QEvent::Resize)
        placeTransferLine();
    if (obj == m_view && e->type() == QEvent::Resize && m_search && m_search->isVisible())
        positionSearch();
    if ((obj == m_filterEdit || obj == m_search) && (e->type() == QEvent::FocusIn || e->type() == QEvent::FocusOut))
        m_view->setTypingFor(e->type() == QEvent::FocusIn);
    if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape &&
        qobject_cast<QLineEdit*>(obj) && obj->parent() == m_pathBar) {
        m_view->setFocus();
        return false;
    }
    if (obj == m_searchEdit && e->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(e);
        if (ke->key() == Qt::Key_Escape) {
            m_searchBar->hide();
            m_view->setFocus();
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            m_view->setFocus();
            return true;
        }
        return false;
    }
    if (obj == m_filterEdit && e->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(e);
        if (ke->key() == Qt::Key_S && (ke->modifiers() & Qt::AltModifier)) {
            toggleFilterDepth();
            return true;
        }
        if (ke->key() == Qt::Key_Escape) {
            clearFilter();
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter || ke->key() == Qt::Key_Down) {
            m_view->setFocus();
            return true;
        }
        return false;
    }
    if (obj == m_search) {
        if (e->type() == QEvent::FocusOut) {
            m_search->hide();
            return false;
        }
        if (e->type() != QEvent::KeyPress)
            return false;
        auto* ke = static_cast<QKeyEvent*>(e);
        switch (ke->key()) {
        case Qt::Key_Escape:
            endQuickSearch();
            return true;
        case Qt::Key_Down:
            quickSearchFind(1, false);
            return true;
        case Qt::Key_Up:
            quickSearchFind(-1, false);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            endQuickSearch();
            openCurrent();
            return true;
        case Qt::Key_Tab:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
        case Qt::Key_Home:
        case Qt::Key_End:
        case Qt::Key_Insert:
            endQuickSearch();
            QCoreApplication::sendEvent(m_view, e);
            return true;
        default:
            break;
        }
        // Function keys and shortcuts end the search and go to the window.
        if (ke->key() >= Qt::Key_F1 && ke->key() <= Qt::Key_F35)
            endQuickSearch();
        return false;
    }
    return QFrame::eventFilter(obj, e);
}

// Tooltips that name keys: again whenever the keys change.
void Panel::updateKeyHints()
{
    const Keymap& km = Keymap::instance();
    QStringList keys;
    for (const char* id : {"locations-left", "locations-right"})
        if (const QString k = km.keyText(QLatin1String(id)); !k.isEmpty())
            keys << k;
    const QString both = keys.join(QStringLiteral(" / "));
    m_mountButton->setToolTip(both.isEmpty() ? tr("Locations") : tr("Locations (%1)").arg(both));
    m_zoom->setToolTip(tr("Zoom (Ctrl+wheel, %1 and %2, %3 resets)")
                           .arg(km.keyText(QStringLiteral("zoom-in")), km.keyText(QStringLiteral("zoom-out")),
                                km.keyText(QStringLiteral("normal-size"))));
    m_searchEdit->setPlaceholderText(tr("here and below — Enter starts, Esc closes; names: %1")
                                         .arg(km.keyText(QStringLiteral("filter-with-subfolders"))));
}

}  // namespace tandem
