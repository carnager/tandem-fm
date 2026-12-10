#include "ui/JobsPanel.h"

#include "core/Job.h"
#include "core/Util.h"
#include "ui/IconCache.h"
#include "ui/JobManager.h"
#include "ui/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QProgressBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace tandem {

namespace {

QToolButton* rowButton(QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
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
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(10, 2, 4, 6);
    outer->setSpacing(2);
    auto* line = new QHBoxLayout;
    line->setSpacing(4);
    m_label = new QLabel(this);
    m_label->setTextFormat(Qt::RichText);
    m_label->setMinimumWidth(100);
    m_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // long paths are shortened, not widening
    line->addWidget(m_label, 1);
    m_numbers = new QLabel(this);
    m_numbers->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    QFont digits = m_numbers->font();
    digits.setFeature("tnum", 1);  // digits of one width: no jitter while counting
    m_numbers->setFont(digits);
    m_numbers->hide();
    line->addSpacing(12);
    line->addWidget(m_numbers);
    line->addSpacing(6);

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
    m_bar->setFixedHeight(3);
    m_bar->setRange(0, 1000);
    outer->addWidget(m_bar);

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
    // The title gets what it needs, but leaves the details at least half.
    QFont bold = m_label->font();
    bold.setWeight(QFont::DemiBold);
    const QFontMetrics bfm(bold), fm(m_label->font());
    const QString gap = QStringLiteral("   ");
    const int width = qMax(60, m_label->width() - 4);
    const int detailWidth = m_detailText.isEmpty() ? 0 : fm.horizontalAdvance(gap + m_detailText);
    const QString title =
        bfm.elidedText(m_titleText, Qt::ElideMiddle, m_detailText.isEmpty() ? width : qMax(width / 2, width - detailWidth));
    const QString detail = fm.elidedText(m_detailText, Qt::ElideMiddle,
                                         width - bfm.horizontalAdvance(title) - fm.horizontalAdvance(gap));
    m_label->setText(QStringLiteral("<span style=\"font-weight:600\">%1</span>&nbsp;&nbsp;&nbsp;"
                                    "<span style=\"color:%2\">%3</span>")
                         .arg(title.toHtmlEscaped(), theme().dimText.name(), detail.toHtmlEscaped()));
}

void JobRow::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    showTexts();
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

    // Left: what, where to, and how it's going in words. Right, by the
    // buttons: the numbers.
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
    showTexts();
    // Only grows, so the buttons don't move as the numbers change.
    m_numbers->setText(numbers.join(QStringLiteral("  ·  ")));
    m_numbers->setMinimumWidth(qMax(m_numbers->minimumWidth(), m_numbers->sizeHint().width()));
    m_numbers->setVisible(!numbers.isEmpty());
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
    const int attention = needsAttention(m_job) ? 1 : 0;
    if (attention != m_attention) {
        m_attention = attention;
        setThemeStyle(m_bar, QStringLiteral("QProgressBar { background: @border; border: none; border-radius: 1px; }"
                                            "QProgressBar::chunk { background: %1; border-radius: 1px; }")
                                 .arg(attention ? QStringLiteral("@error") : QStringLiteral("@accent")));
    }

    m_pause->setVisible(!m_job->isFinished());
    m_pause->setIcon(IconCache::themed(s.paused ? "media-playback-start" : "media-playback-pause"));
    m_pause->setToolTip(s.paused ? tr("Resume") : tr("Pause"));
    m_pause->setAccessibleName(s.paused ? tr("Resume") : tr("Pause"));
    m_close->setIcon(m_job->isFinished() ? IconCache::themed("window-close") : IconCache::themed("process-stop", "window-close"));
    m_close->setToolTip(m_job->isFinished() ? tr("Dismiss") : tr("Cancel"));
    m_close->setAccessibleName(m_job->isFinished() ? tr("Dismiss") : tr("Cancel"));
}

// --------------------------------------------------------------- JobsPanel

JobsPanel::JobsPanel(JobManager* manager, QWidget* parent) : QWidget(parent), m_manager(manager)
{
    setObjectName(QStringLiteral("jobsBar"));
    setAttribute(Qt::WA_StyledBackground);
    setThemeStyle(this, QStringLiteral("#jobsBar { background: @header; border: 1px solid @border; border-radius: 10px; }"));
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(4, 4, 4, 2);
    m_layout->setSpacing(0);

    m_listHeader = new QWidget(this);
    auto* header = new QHBoxLayout(m_listHeader);
    header->setContentsMargins(10, 0, 4, 2);
    auto* title = new QLabel(tr("Operations"), m_listHeader);
    setThemeStyle(title, QStringLiteral("color: @dimText;"));
    m_pauseAll = rowButton(m_listHeader);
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
    m_layout->addWidget(m_listHeader);

    m_mainLine = new QHBoxLayout;
    m_mainLine->setSpacing(0);
    m_more = rowButton(this);
    m_more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_more, &QToolButton::clicked, this, [this] { setExpanded(!m_expanded); });
    m_mainLine->addWidget(m_more, 0, Qt::AlignTop);
    m_layout->addLayout(m_mainLine);
    m_listHeader->hide();
    m_more->hide();
    hide();

    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &JobsPanel::tick);
    connect(manager, &JobManager::jobAdded, this, &JobsPanel::onAdded);
    connect(manager, &JobManager::jobFinished, this, &JobsPanel::onFinished);
    connect(manager, &JobManager::jobRemoved, this, &JobsPanel::onRemoved);
}

void JobsPanel::setExpanded(bool on)
{
    m_expanded = on;
    if (on && !m_rows.isEmpty())
        show();  // asked for: no waiting
    arrange();
    if (!m_rows.isEmpty())
        tick();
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

void JobsPanel::arrange()
{
    m_main = pickMain();
    for (JobRow* r : std::as_const(m_rows)) {
        m_layout->removeWidget(r);
        m_mainLine->removeWidget(r);
    }
    int at = 1;  // below the header
    for (JobRow* r : std::as_const(m_rows)) {
        if (r == m_main)
            continue;
        m_layout->insertWidget(at++, r);
        r->setVisible(m_expanded);
    }
    if (m_main) {
        m_mainLine->insertWidget(0, m_main, 1);
        m_main->show();
    }
    const int others = int(m_rows.size()) - 1;
    m_listHeader->setVisible(m_expanded && others > 0);
    m_more->setVisible(others > 0);
}

void JobsPanel::onAdded(Job* job)
{
    // The wait starts over when nothing else runs (done ones may linger).
    if (isHidden() && std::all_of(m_rows.cbegin(), m_rows.cend(), [](JobRow* r) { return r->job()->isFinished(); }))
        m_since.start();
    auto* row = new JobRow(job, m_manager, this);
    m_rows.append(row);
    row->refresh();
    arrange();
    if (!m_timer.isActive())
        m_timer.start();
    tick();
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
        m_mainLine->removeWidget(row);
        row->hide();
        row->deleteLater();
        break;
    }
    if (m_rows.isEmpty()) {
        hide();
        m_timer.stop();
        m_expanded = false;
    }
    arrange();
}

void JobsPanel::tick()
{
    bool busy = false, attention = false, othersNeed = false, allPaused = true;
    int running = 0;
    for (JobRow* r : std::as_const(m_rows)) {
        Job* j = r->job();
        if (!j->isFinished()) {
            r->refresh();
            busy = true;
            ++running;
            allPaused &= j->snapshot().paused;
        }
        if (needsAttention(j)) {
            attention = true;
            othersNeed |= r != m_main;
        }
    }
    // Quick operations come and go without it; questions and problems show at once.
    if (isHidden() && !m_rows.isEmpty() && (attention || (busy && m_since.elapsed() >= kShowDelay)))
        show();
    if (pickMain() != m_main)
        arrange();
    const int others = int(m_rows.size()) - 1;
    if (others > 0) {
        m_more->setText(m_expanded ? tr("Less") : plural(tr("%n more", nullptr, others), others));
        m_more->setIcon(IconCache::themed(m_expanded ? "go-down" : "go-up"));
        m_more->setToolTip(m_expanded ? tr("Hide the other operations") : tr("Show all operations"));
        const int alert = othersNeed && !m_expanded ? 1 : 0;
        if (alert != m_moreAlert) {
            m_moreAlert = alert;
            setThemeStyle(m_more, alert ? QStringLiteral("QToolButton { color: @error; }") : QString());
        }
    }
    m_pauseAll->setText(running && allPaused ? tr("Resume all") : tr("Pause all"));
}

}  // namespace tandem
