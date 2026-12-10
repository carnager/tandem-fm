#include "ui/viewer/MediaControls.h"

#include "ui/IconCache.h"
#include "ui/Theme.h"

#include <QAudioOutput>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMediaPlayer>
#include <QSettings>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QToolButton>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>

#include <algorithm>
#include <functional>

namespace tandem {

namespace {

bool g_muted = false;  // for every player, until Tandem quits

QString clockText(qint64 ms)
{
    const qint64 s = ms / 1000;
    return s >= 3600 ? QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

}  // namespace

// Where the file is: a click anywhere jumps there, dragging scrubs, and the
// mouse shows the time it points at.
class SeekBar : public QWidget {
public:
    explicit SeekBar(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("seekBar"));
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setMinimumWidth(60);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    std::function<void(double)> seeked;  // to this fraction of the length

    void setDuration(qint64 ms)
    {
        m_duration = ms;
        update();
    }
    void setPosition(qint64 ms)
    {
        if (m_dragging)
            return;
        m_position = ms;
        update();
    }
    QSize sizeHint() const override { return {200, 22}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const Theme& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        const bool active = m_hover || m_dragging;
        const qreal h = active ? 6 : 4;
        const QRectF track(kInset, (height() - h) / 2, width() - 2 * kInset, h);
        p.setBrush(t.control);  // @border is too faint on the bar
        p.drawRoundedRect(track, h / 2, h / 2);
        const double done = m_duration > 0 ? std::clamp(double(m_position) / m_duration, 0.0, 1.0) : 0.0;
        QRectF played = track;
        played.setWidth(track.width() * done);
        p.setBrush(t.accent);
        p.drawRoundedRect(played, h / 2, h / 2);
        if (active && m_duration > 0) {
            p.drawEllipse(QPointF(played.right(), track.center().y()), 6, 6);
            if (m_hover && !m_dragging) {  // where a click would go
                QColor c = t.text;
                c.setAlphaF(0.5);
                p.setBrush(c);
                p.drawRect(QRectF(m_hoverX - 0.5, track.top() - 3, 1, track.height() + 6));
            }
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton)
            return;
        m_dragging = true;
        scrub(e->position().x());
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        m_hoverX = std::clamp(e->position().x(), qreal(kInset), qreal(width() - kInset));
        if (m_dragging)
            scrub(e->position().x());
        if (m_duration > 0)
            QToolTip::showText(e->globalPosition().toPoint() - QPoint(0, 40), clockText(qint64(fractionAt(m_hoverX) * m_duration)), this);
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            m_dragging = false;
        update();
    }
    void enterEvent(QEnterEvent*) override
    {
        m_hover = true;
        update();
    }
    void leaveEvent(QEvent*) override
    {
        m_hover = false;
        QToolTip::hideText();
        update();
    }

private:
    static constexpr int kInset = 6;  // room for the knob at both ends

    double fractionAt(qreal x) const
    {
        return std::clamp((x - kInset) / qMax<qreal>(1, width() - 2 * kInset), 0.0, 1.0);
    }
    void scrub(qreal x)
    {
        const double f = fractionAt(x);
        if (m_duration > 0)
            m_position = qint64(f * m_duration);
        update();
        if (seeked)
            seeked(f);
    }

    qint64 m_duration = 0;
    qint64 m_position = 0;
    qreal m_hoverX = 0;
    bool m_hover = false;
    bool m_dragging = false;
};

MediaControls::MediaControls(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("mediaControls"));
    setAttribute(Qt::WA_StyledBackground);
    setThemeStyle(this, QStringLiteral(
        "#mediaControls { background: @header; border-top: 1px solid @border; }"
        "QToolButton { border: none; border-radius: 6px; padding: 3px; }"
        "QToolButton:hover { background: @border; }"
        "QLabel { color: @dimText; }"));
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(8, 4, 10, 4);
    l->setSpacing(8);
    auto button = [this](const QString& tip) {
        auto* b = new QToolButton(this);
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoRaise(true);
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        return b;
    };
    m_play = button(tr("Play / pause (Space)"));
    m_play->setAccessibleName(tr("Play or pause"));
    m_bar = new SeekBar(this);
    m_bar->seeked = [this](double f) { seekTo(f); };
    m_time = new QLabel(this);
    m_mute = button(tr("Sound on / off (M)"));
    m_mute->setAccessibleName(tr("Mute"));
    l->addWidget(m_play);
    l->addWidget(m_bar, 1);
    l->addWidget(m_time);
    l->addWidget(m_mute);
    connect(m_play, &QToolButton::clicked, this, &MediaControls::togglePlay);
    connect(m_mute, &QToolButton::clicked, this, &MediaControls::toggleMute);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &MediaControls::updateButtons);
    updateButtons();
    updateTime();
}

MediaControls::~MediaControls()
{
    clear();
}

void MediaControls::setShortcutHints(bool show)
{
    m_play->setToolTip(show ? tr("Play / pause (Space)") : tr("Play / pause"));
    m_mute->setToolTip(show ? tr("Sound on / off (M)") : tr("Sound on / off"));
}

bool MediaControls::available()
{
    return true;
}

bool MediaControls::autoplay()
{
    return QSettings().value(QStringLiteral("viewer/autoplay"), false).toBool();
}

void MediaControls::setSource(const QString& path)
{
    if (path == m_path)
        return;
    clear();
    m_path = path;
}

void MediaControls::clear()
{
    if (m_player) {
        m_player->disconnect(this);
        m_sink->disconnect(this);
        m_player->stop();
        m_player->deleteLater();
        m_audio->deleteLater();
        m_sink->deleteLater();
        m_player = nullptr;
        m_audio = nullptr;
        m_sink = nullptr;
    }
    m_path.clear();
    m_pendingSeek = -1;
    m_bar->setDuration(0);
    m_bar->setPosition(0);
    updateButtons();
    updateTime();
}

// The player is made on the first play: browsing past videos costs nothing.
void MediaControls::ensurePlayer()
{
    if (m_player || m_path.isEmpty())
        return;
    m_player = new QMediaPlayer(this);
    m_audio = new QAudioOutput(this);
    m_audio->setMuted(g_muted);
    m_player->setAudioOutput(m_audio);
    m_sink = new QVideoSink(this);
    m_player->setVideoSink(m_sink);
    connect(m_sink, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame& f) {
        if (f.isValid())
            emit frame(f.toImage());
    });
    connect(m_player, &QMediaPlayer::durationChanged, this, [this](qint64 ms) {
        m_bar->setDuration(ms);
        if (m_pendingSeek >= 0 && ms > 0) {
            m_player->setPosition(qint64(m_pendingSeek * ms));
            m_pendingSeek = -1;
        }
        updateTime();
    });
    connect(m_player, &QMediaPlayer::positionChanged, this, [this](qint64 ms) {
        m_bar->setPosition(ms);
        updateTime();
    });
    connect(m_player, &QMediaPlayer::playbackStateChanged, this, &MediaControls::updateButtons);
    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString& text) {
        m_time->setText(text.isEmpty() ? tr("Cannot play this file") : text);
    });
    m_player->setSource(QUrl::fromLocalFile(m_path));
}

bool MediaControls::isPlaying() const
{
    return m_player && m_player->playbackState() == QMediaPlayer::PlayingState;
}

void MediaControls::togglePlay()
{
    ensurePlayer();
    if (!m_player)
        return;
    if (isPlaying())
        m_player->pause();
    else
        m_player->play();
}

void MediaControls::pause()
{
    if (isPlaying())
        m_player->pause();
}

void MediaControls::seekBy(qint64 ms)
{
    if (!m_player)
        return;
    const qint64 to = m_player->position() + ms;
    m_player->setPosition(qBound<qint64>(0, to, qMax<qint64>(0, m_player->duration())));
}

qint64 MediaControls::position() const
{
    return m_player ? m_player->position() : 0;
}

// Before playing, the length isn't known yet: a click starts playing from
// there once it is.
void MediaControls::seekTo(double fraction)
{
    if (m_player && m_player->duration() > 0) {
        m_player->setPosition(qint64(fraction * m_player->duration()));
        return;
    }
    if (m_path.isEmpty())
        return;
    m_pendingSeek = fraction;
    if (!isPlaying())
        togglePlay();
}

void MediaControls::toggleMute()
{
    g_muted = !g_muted;
    if (m_audio)
        m_audio->setMuted(g_muted);
    updateButtons();
}

void MediaControls::updateButtons()
{
    m_play->setIcon(IconCache::themed(isPlaying() ? "media-playback-pause" : "media-playback-start"));
    m_mute->setIcon(IconCache::themed(g_muted ? "audio-volume-muted" : "audio-volume-high"));
}

void MediaControls::updateTime()
{
    if (!m_player) {
        m_time->clear();
        return;
    }
    m_time->setText(QStringLiteral("%1 / %2").arg(clockText(m_player->position()), clockText(m_player->duration())));
}

}  // namespace tandem
