#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QTimer>
#include <QWidget>

class QLabel;
class QProgressBar;
class QToolButton;
class QHBoxLayout;
class QVBoxLayout;

namespace tandem {

class Job;
class JobManager;

// One operation: what it does and how it's going on one line, its
// buttons, and a thin progress bar below.
class JobRow : public QWidget {
    Q_OBJECT
public:
    JobRow(Job* job, JobManager* manager, QWidget* parent);
    void refresh();
    Job* job() const { return m_job; }
    double speed() const;  // bytes/s, 0 once finished
    QString text() const { return m_titleText + QLatin1Char(' ') + m_detailText; }

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    void showTexts();  // shortened in the middle to fit

    Job* m_job;
    JobManager* m_manager;
    QLabel* m_label;
    QProgressBar* m_bar;
    QToolButton* m_pause;
    QToolButton* m_startNow;
    QToolButton* m_close;
    QElapsedTimer m_clock;
    int64_t m_lastBytes = 0;
    qint64 m_lastMs = 0;
    double m_speed = 0;
    QString m_titleText, m_detailText;
    int m_attention = -1;  // bar in the error colour; -1 not styled yet
};

// The bar above the F-keys while operations run. It shows the one that
// matters most; the others open above it. Quick ones never show.
class JobsPanel : public QWidget {
    Q_OBJECT
public:
    explicit JobsPanel(JobManager* manager, QWidget* parent);
    bool isExpanded() const { return m_expanded; }
    void setExpanded(bool on);
    JobRow* mainRow() const { return m_main; }

private:
    void onAdded(Job* job);
    void onFinished(Job* job);
    void onRemoved(Job* job);
    void tick();
    void arrange();  // the main row at the bottom, the others above it
    JobRow* pickMain() const;

    JobManager* m_manager;
    QVBoxLayout* m_layout;
    QWidget* m_listHeader;
    QToolButton* m_pauseAll;
    QHBoxLayout* m_mainLine;
    QToolButton* m_more;
    QList<JobRow*> m_rows;  // in the order they were started
    JobRow* m_main = nullptr;
    QTimer m_timer;
    QElapsedTimer m_since;  // since operations began; the bar waits a moment
    bool m_expanded = false;
    int m_moreAlert = -1;
    static constexpr qint64 kShowDelay = 800;  // ms
};

}  // namespace tandem
