#include "ui/JobsPanel.h"

#include "core/Job.h"
#include "core/Util.h"
#include "ui/IconCache.h"
#include "ui/JobManager.h"
#include "ui/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QProgressBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace tandem {

namespace {

// Square framed buttons, lit under the mouse, as the keys in the bottom bar.
const char* kButtonStyle =
    "QToolButton { color: @text; background: transparent; border: 2px solid @control; border-radius: 0;"
    "  padding: 2px 6px; font-weight: 700; }"
    "QToolButton:hover { border-color: @text; }";

QToolButton* rowButton(QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setFocusPolicy(Qt::NoFocus);
    setThemeStyle(b, QLatin1String(kButtonStyle));
    return b;
}

bool needsAttention(Job* job)
{
    const Job::Snapshot s = job->snapshot();
    return job->isFinished() ? s.errorCount > 0 : s.state == Job::State::Waiting;
}

}  // namespace

JobRow::JobRow(Job* job, JobManager* manager, QWidget* parent) : QWidget(parent), m_job(job), m_manager(manager)
{
    setObjectName(QStringLiteral("jobRow"));
    setAttribute(Qt::WA_StyledBackground);
    setThemeStyle(this, QStringLiteral("#jobRow { border-top: 1px solid @border; }"));  // one from the next
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(10, 10, 10, 10);
    outer->setSpacing(7);
    auto* line = new QHBoxLayout;
    line->setSpacing(6);
    QFont bold = font();
    bold.setWeight(QFont::Bold);
    QFont digits = bold;
    digits.setFeature("tnum", 1);  // digits of one width: no jitter while counting
    m_cell = new QLabel(this);
    m_cell->setFont(digits);
    m_cell->setAlignment(Qt::AlignCenter);
    m_cell->setMinimumWidth(QFontMetrics(digits).horizontalAdvance(QStringLiteral("100 %")) + 16);
    line->addWidget(m_cell);
    line->addSpacing(4);
    m_label = new QLabel(this);
    m_label->setFont(bold);
    m_label->setTextFormat(Qt::PlainText);
    m_label->setMinimumWidth(100);
    m_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // long paths are shortened, not widening
    line->addWidget(m_label, 1);

    m_startNow = rowButton(this);
    m_startNow->setIcon(IconCache::themed("media-skip-forward", "go-next"));
    m_startNow->setToolTip(tr("Start now, alongside the running operation"));
    m_startNow->setAccessibleName(tr("Start now"));
    m_startNow->hide();
    connect(m_startNow, &QToolButton::clicked, this, [this] { m_job->startNow(); });
    m_pause = rowButton(this);
    m_pause->setAccessibleName(tr("Pause"));
    connect(m_pause, &QToolButton::clicked, this, [this] {
        m_job->setPaused(!m_job->snapshot().paused);
        refresh();
    });
    m_close = rowButton(this);
    m_close->setAccessibleName(tr("Cancel"));
    // Cancels a running job; dismisses a finished one.
    connect(m_close, &QToolButton::clicked, this, [this] { m_manager->dismiss(m_job); });
    line->addWidget(m_startNow);
    line->addWidget(m_pause);
    line->addWidget(m_close);
    outer->addLayout(line);

    m_bar = new QProgressBar(this);
    m_bar->setTextVisible(false);
    m_bar->setFixedHeight(6);
    m_bar->setRange(0, 1000);
    outer->addWidget(m_bar);

    // The numbers first, they change; then, dimmer, the file it is on.
    auto* facts = new QHBoxLayout;
    facts->setSpacing(14);
    m_numbers = new QLabel(this);
    QFont tnum = font();
    tnum.setFeature("tnum", 1);
    m_numbers->setFont(tnum);
    m_numbers->hide();
    facts->addWidget(m_numbers);
    m_detail = new QLabel(this);
    m_detail->setTextFormat(Qt::PlainText);
    m_detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setThemeStyle(m_detail, QStringLiteral("color: @dimText;"));
    facts->addWidget(m_detail, 1);
    outer->addLayout(facts);

    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (m_job->isFinished())
            return;
        QMenu menu(this);
        const bool queued = m_job->snapshot().state == Job::State::Queued;
        if (queued) {
            menu.addAction(tr("Run next"), this, [this] { m_job->runNext(); });
            menu.addAction(tr("Start now"), this, [this] { m_job->startNow(); });
            menu.addSeparator();
        }
        const bool paused = m_job->snapshot().paused;
        menu.addAction(paused ? tr("Resume") : tr("Pause"), this, [this, paused] { m_job->setPaused(!paused); });
        menu.addAction(tr("Cancel"), this, [this] { m_manager->dismiss(m_job); });
        menu.exec(mapToGlobal(pos));
    });
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &JobRow::showTexts);
    m_clock.start();
}

void JobRow::showTexts()
{
    m_label->setText(m_label->fontMetrics().elidedText(m_titleText, Qt::ElideMiddle, qMax(40, m_label->width())));
    m_detail->setText(m_detail->fontMetrics().elidedText(m_detailText, Qt::ElideMiddle, qMax(40, m_detail->width())));
}

void JobRow::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    showTexts();
}

QString JobRow::cellText() const
{
    return m_cell->text();
}

QString JobRow::text() const
{
    return QStringList{m_titleText, m_detailText, m_numbers->text()}.join(QLatin1Char(' '));
}

void JobRow::refresh()
{
    const Job::Snapshot s = m_job->snapshot();
    const qint64 now = m_clock.elapsed();
    if (now - m_lastMs >= 400) {
        const double inst = double(s.bytesDone - m_lastBytes) * 1000.0 / double(qMax<qint64>(1, now - m_lastMs));
        m_speed = m_speed <= 0 ? inst : m_speed * 0.6 + inst * 0.4;
        m_lastBytes = s.bytesDone;
        m_lastMs = now;
    }

    // Above: what. Below the bar: the numbers, then in words how it goes.
    QString detail;
    QStringList numbers;
    const QString current = s.current.isEmpty() ? QString() : baseName(s.current);
    const QString files = s.filesTotal > 0 ? tr("%1 of %2 files").arg(s.filesDone).arg(s.filesTotal) : QString();
    switch (s.state) {
    case Job::State::Queued:
        detail = tr("Queued: waits until its drive is free");
        break;
    case Job::State::Pending:
    case Job::State::Scanning:
        detail = s.filesTotal > 0 ? tr("Counting… %1 files so far").arg(s.filesTotal) : tr("Counting files…");
        break;
    case Job::State::Waiting:
        detail = tr("Waiting for your answer");
        break;
    case Job::State::Running: {
        QStringList parts;
        if (s.paused)
            parts << tr("Paused");
        if (!current.isEmpty())
            parts << current;
        detail = parts.join(QStringLiteral("  ·  "));
        if (!files.isEmpty())
            numbers << files;
        if (s.bytesTotal > 0) {
            numbers << QStringLiteral("%1 / %2").arg(formatSize(s.bytesDone), formatSize(s.bytesTotal));
            if (!s.paused && m_speed > 1)
                numbers << formatSpeed(m_speed)
                        << tr("%1 left").arg(formatDuration(int64_t(double(s.bytesTotal - s.bytesDone) / m_speed)));
        }
        break;
    }
    case Job::State::Done:
        detail = s.errorCount ? plural(tr("Finished with %n problem(s)", nullptr, s.errorCount), s.errorCount) +
                                    QStringLiteral(": ") + m_job->errors().constFirst()
                              : tr("Done") + (files.isEmpty() ? QString() : QStringLiteral("  ·  ") + files);
        break;
    case Job::State::Failed:
        detail = tr("Failed") + (s.errorCount ? QStringLiteral(": ") + m_job->errors().constFirst() : QString());
        break;
    case Job::State::Cancelled:
        detail = tr("Cancelled");
        break;
    }
    m_titleText = m_job->title();
    m_detailText = detail;
    // Only grows, so the file after them doesn't move as they change.
    m_numbers->setText(numbers.join(QStringLiteral("  ·  ")));
    m_numbers->setMinimumWidth(qMax(m_numbers->minimumWidth(), m_numbers->sizeHint().width()));
    m_numbers->setVisible(!numbers.isEmpty());
    showTexts();
    m_label->setToolTip(s.errorCount ? m_job->errors().join(QLatin1Char('\n')) : m_job->title());

    int permille = 0;
    if (s.bytesTotal > 0)
        permille = int(1000 * s.bytesDone / s.bytesTotal);
    else if (s.filesTotal > 0)
        permille = int(1000 * s.filesDone / s.filesTotal);
    if (m_job->isFinished())
        permille = 1000;
    m_startNow->setVisible(s.state == Job::State::Queued);
    if (s.state == Job::State::Queued) {
        m_bar->setRange(0, 1000);
        m_bar->setValue(0);
    } else if (s.state == Job::State::Scanning && !m_job->isFinished())
        m_bar->setRange(0, 0);  // busy indicator
    else {
        m_bar->setRange(0, 1000);
        m_bar->setValue(permille);
    }
    // The cell says how far, in the accent while it runs; grey while it
    // waits (queued, paused, counting); red when it needs you.
    const bool counting = (s.state == Job::State::Scanning || s.state == Job::State::Pending) && !m_job->isFinished();
    if (needsAttention(m_job))
        m_cell->setText(QStringLiteral("!"));
    else if (counting || s.state == Job::State::Queued)
        m_cell->setText(QStringLiteral("…"));
    else
        m_cell->setText(QStringLiteral("%1 %").arg(permille / 10));
    const int look = needsAttention(m_job) ? 2 : (s.paused || counting || s.state == Job::State::Queued) ? 1 : 0;
    if (look != m_look) {
        m_look = look;
        const QString fill = look == 2 ? QStringLiteral("@error") : look == 1 ? QStringLiteral("@control") : QStringLiteral("@accent");
        const QString ink = look == 1 ? QStringLiteral("@text") : QStringLiteral("@accentText");
        setThemeStyle(m_cell, QStringLiteral("QLabel { background: %1; color: %2; padding: 3px 8px; }").arg(fill, ink));
        setThemeStyle(m_bar, QStringLiteral("QProgressBar { background: @border; border: none; border-radius: 0; }"
                                            "QProgressBar::chunk { background: %1; border-radius: 0; }")
                                 .arg(look == 1 ? QStringLiteral("@dimText") : fill));
    }

    m_pause->setVisible(!m_job->isFinished());
    m_pause->setIcon(IconCache::themed(s.paused ? "media-playback-start" : "media-playback-pause"));
    m_pause->setToolTip(s.paused ? tr("Resume") : tr("Pause"));
    m_pause->setAccessibleName(s.paused ? tr("Resume") : tr("Pause"));
    m_close->setIcon(m_job->isFinished() ? IconCache::themed("window-close") : IconCache::themed("process-stop", "window-close"));
    m_close->setToolTip(m_job->isFinished() ? tr("Dismiss") : tr("Cancel"));
    m_close->setAccessibleName(m_job->isFinished() ? tr("Dismiss") : tr("Cancel"));
}

// -------------------------------------------------------------- JobsButton

JobsButton::JobsButton(QWidget* parent) : QAbstractButton(parent)
{
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover);
    hide();
}

void JobsButton::setStatus(const QString& cell, const QString& label, int look)
{
    if (cell == m_cell && label == m_label && look == m_look)
        return;
    const bool resized = label != m_label;
    m_cell = cell;
    m_label = label;
    m_look = look;
    setText(label);
    setAccessibleName(label);
    if (resized)
        updateGeometry();
    update();
}

QSize JobsButton::sizeHint() const
{
    QFont bold = font();
    bold.setWeight(QFont::Bold);
    const QFontMetrics fm(bold);
    const int cell = fm.horizontalAdvance(QStringLiteral("100 %")) + 16;
    return {4 + cell + 10 + qMin(fm.horizontalAdvance(m_label), 260) + 12, fm.height() + 14};
}

void JobsButton::paintEvent(QPaintEvent*)
{
    const Theme& t = theme();
    QPainter p(this);
    const QRect r = rect();
    p.setPen(QPen(m_look == 2 ? t.error : underMouse() || isDown() ? t.text : t.control, 2));
    p.drawRect(QRectF(r).adjusted(1, 1, -1, -1));
    QFont bold = font();
    bold.setWeight(QFont::Bold);
    QFont digits = bold;
    digits.setFeature("tnum", 1);
    const QFontMetrics fm(bold);
    const QRect cell(r.left() + 3, r.top() + 3, fm.horizontalAdvance(QStringLiteral("100 %")) + 16, r.height() - 6);
    p.fillRect(cell, m_look == 2 ? t.error : m_look == 1 ? t.control : t.accent);
    p.setFont(digits);
    p.setPen(m_look == 1 ? t.text : t.accentText);
    p.drawText(cell, Qt::AlignCenter, m_cell);
    p.setFont(bold);
    p.setPen(t.text);
    const QRect text(cell.right() + 11, r.top(), r.right() - cell.right() - 22, r.height());
    p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(m_label, Qt::ElideMiddle, text.width()));
}

// --------------------------------------------------------------- JobsPanel

JobsPanel::JobsPanel(JobManager* manager, QWidget* window) : QFrame(window), m_manager(manager)
{
    setObjectName(QStringLiteral("jobsPanel"));
    setThemeStyle(this, QStringLiteral("#jobsPanel { background: @header; border: 2px solid @control; border-radius: 0; }"));
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(2, 2, 2, 2);
    m_layout->setSpacing(0);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(10, 8, 10, 2);
    auto* title = new QLabel(tr("Operations"), this);
    QFont caps = sized(title->font(), TextSize::Small);
    caps.setWeight(QFont::Bold);
    caps.setCapitalization(QFont::AllUppercase);
    caps.setLetterSpacing(QFont::PercentageSpacing, 106);
    title->setFont(caps);
    setThemeStyle(title, QStringLiteral("color: @dimText;"));
    m_pauseAll = rowButton(this);
    m_pauseAll->setText(tr("Pause all"));
    m_pauseAll->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(m_pauseAll, &QToolButton::clicked, this, [this] {
        bool anyRunning = false;
        for (JobRow* r : std::as_const(m_rows))
            anyRunning |= !r->job()->isFinished() && !r->job()->snapshot().paused;
        for (JobRow* r : std::as_const(m_rows))
            if (!r->job()->isFinished())
                r->job()->setPaused(anyRunning);
        tick();
    });
    header->addWidget(title);
    header->addStretch();
    header->addWidget(m_pauseAll);
    m_layout->addLayout(header);
    hide();

    m_button = new JobsButton(nullptr);  // MainWindow puts it in the bottom bar
    m_button->setToolTip(tr("Operations: click for all of them"));
    connect(m_button, &QAbstractButton::clicked, this, [this] { setExpanded(!isVisible()); });
    connect(this, &QObject::destroyed, m_button, [b = QPointer<JobsButton>(m_button)] { delete b.data(); });

    window->installEventFilter(this);  // follows the window's size
    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &JobsPanel::tick);
    connect(manager, &JobManager::jobAdded, this, &JobsPanel::onAdded);
    connect(manager, &JobManager::jobFinished, this, &JobsPanel::onFinished);
    connect(manager, &JobManager::jobRemoved, this, &JobsPanel::onRemoved);
}

bool JobsPanel::isShowing() const
{
    return !m_button->isHidden();
}

void JobsPanel::setExpanded(bool on)
{
    if (on && !m_rows.isEmpty()) {
        m_button->show();  // asked for: no waiting
        place();
        show();
        raise();
        tick();
    } else {
        hide();
    }
}

// Above the entry, its right edge on the entry's.
void JobsPanel::place()
{
    QWidget* w = parentWidget();
    const int width = qMin(qRound(kWidth * interfaceScale()), w->width() - 20);
    const int bottom = m_above && m_above->isVisible() ? m_above->mapTo(w, QPoint(0, 0)).y() : w->height() - 4;
    const int right = m_button->isVisible() ? m_button->mapTo(w, QPoint(m_button->width(), 0)).x() : w->width() - 10;
    setFixedWidth(width);
    adjustSize();
    const int h = qMin(sizeHint().height(), qMax(80, bottom - 16));
    setGeometry(qBound(10, right - width, w->width() - width - 10), qMax(10, bottom - h - 6), width, h);
}

bool JobsPanel::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == parentWidget() && e->type() == QEvent::Resize && isVisible())
        place();
    return QFrame::eventFilter(obj, e);
}

JobRow* JobsPanel::pickMain() const
{
    // What needs an answer, then what runs, then what waits its turn, then
    // what went wrong.
    auto rank = [](Job* j) {
        const Job::Snapshot s = j->snapshot();
        if (j->isFinished())
            return s.errorCount ? 3 : 4;
        if (s.state == Job::State::Waiting)
            return 0;
        return s.state == Job::State::Queued ? 2 : 1;
    };
    JobRow* best = nullptr;
    int bestRank = 99;
    for (JobRow* r : m_rows) {
        const int n = rank(r->job());
        if (n < bestRank) {
            best = r;
            bestRank = n;
        }
    }
    return best;
}

void JobsPanel::onAdded(Job* job)
{
    // The wait starts over when nothing else runs (done ones may linger).
    if (!isShowing() && std::all_of(m_rows.cbegin(), m_rows.cend(), [](JobRow* r) { return r->job()->isFinished(); }))
        m_since.start();
    auto* row = new JobRow(job, m_manager, this);
    m_rows.append(row);
    m_layout->addWidget(row);
    row->refresh();
    if (!m_timer.isActive())
        m_timer.start();
    tick();
    if (isVisible())
        place();
}

void JobsPanel::onFinished(Job* job)
{
    for (JobRow* r : std::as_const(m_rows))
        if (r->job() == job)
            r->refresh();
    // Clean successes vanish on their own; problems stay until dismissed.
    const Job::Snapshot s = job->snapshot();
    if (s.errorCount == 0)
        QTimer::singleShot(s.state == Job::State::Done ? 1500 : 3000, this, [this, job] { m_manager->dismiss(job); });
    tick();
}

void JobsPanel::onRemoved(Job* job)
{
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows[i]->job() != job)
            continue;
        JobRow* row = m_rows.takeAt(i);
        m_layout->removeWidget(row);
        row->hide();
        row->deleteLater();
        break;
    }
    if (m_rows.isEmpty()) {
        hide();
        m_button->hide();
        m_timer.stop();
        m_main = nullptr;
        return;
    }
    tick();
    if (isVisible())
        place();
}

void JobsPanel::tick()
{
    bool busy = false, attention = false, allPaused = true;
    int running = 0;
    for (JobRow* r : std::as_const(m_rows)) {
        Job* j = r->job();
        if (!j->isFinished()) {
            r->refresh();
            busy = true;
            ++running;
            allPaused &= j->snapshot().paused;
        }
        attention |= needsAttention(j);
    }
    // Quick operations come and go without it; questions and problems show at once.
    if (m_button->isHidden() && !m_rows.isEmpty() && (attention || (busy && m_since.elapsed() >= kShowDelay)))
        m_button->show();
    m_main = pickMain();
    if (m_main) {
        const int others = int(m_rows.size()) - 1;
        const QString label = m_main->job()->title() + (others > 0 ? QStringLiteral("   +%1").arg(others) : QString());
        m_button->setStatus(m_main->cellText(), label, attention ? 2 : m_main->look());
    }
    m_pauseAll->setVisible(m_rows.size() > 1);
    m_pauseAll->setText(running && allPaused ? tr("Resume all") : tr("Pause all"));
}

}  // namespace tandem
