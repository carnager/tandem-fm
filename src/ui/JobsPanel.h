#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QTimer>
#include <QAbstractButton>
#include <QFrame>
#include <QWidget>

class QLabel;
class QProgressBar;
class QToolButton;
class QHBoxLayout;
class QVBoxLayout;

namespace tandem {

class Job;
class JobManager;

// One operation, as a block: how far (a cell like a key's), what, its
// buttons; a bar; then the numbers and the file it is on.
class JobRow : public QWidget {
    Q_OBJECT
public:
    JobRow(Job* job, JobManager* manager, QWidget* parent);
    void refresh();
    Job* job() const { return m_job; }
    QString text() const;
    QString cellText() const;
    int look() const { return m_look; }  // 0 running, 1 waiting its turn or paused, 2 needs you

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    void showTexts();  // shortened in the middle to fit

    Job* m_job;
    JobManager* m_manager;
    QLabel* m_cell;    // "42 %", in the accent; grey while it waits, red when it needs you
    QLabel* m_label;   // the title
    QLabel* m_numbers;
    QLabel* m_detail;  // the file it is on, or what it waits for
    QProgressBar* m_bar;
    QToolButton* m_pause;
    QToolButton* m_startNow;
    QToolButton* m_close;
    QElapsedTimer m_clock;
    int64_t m_lastBytes = 0;
    qint64 m_lastMs = 0;
    double m_speed = 0;
    QString m_titleText, m_detailText;
    int m_look = -1;  // running, waiting or needing attention; -1 not styled yet
};

// The entry in the bottom bar while operations run: how far the one that
// matters most is (a cell like a key's) and what it is; it opens the list.
class JobsButton : public QAbstractButton {
    Q_OBJECT
public:
    explicit JobsButton(QWidget* parent);
    void setStatus(const QString& cell, const QString& label, int look);  // look: JobRow::look()
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString m_cell, m_label;
    int m_look = 0;
};

// The list of operations, over the window above the bottom bar's entry.
// Quick ones never show.
class JobsPanel : public QFrame {
    Q_OBJECT
public:
    JobsPanel(JobManager* manager, QWidget* window);
    static constexpr int kWidth = 620;
    JobsButton* button() const { return m_button; }  // for the bottom bar
    void setAbove(QWidget* bar) { m_above = bar; }
    bool isShowing() const;  // the entry is up: operations take a while
    bool isExpanded() const { return isVisible(); }
    void setExpanded(bool on);
    JobRow* mainRow() const { return m_main; }

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    void onAdded(Job* job);
    void onFinished(Job* job);
    void onRemoved(Job* job);
    void tick();
    void place();
    JobRow* pickMain() const;

    JobManager* m_manager;
    QVBoxLayout* m_layout;
    QToolButton* m_pauseAll;
    JobsButton* m_button;
    QWidget* m_above = nullptr;
    QList<JobRow*> m_rows;  // in the order they were started
    JobRow* m_main = nullptr;
    QTimer m_timer;
    QElapsedTimer m_since;  // since operations began; the entry waits a moment
    static constexpr qint64 kShowDelay = 800;  // ms
};

}  // namespace tandem
