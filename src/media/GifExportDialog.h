#pragma once

#include <QDialog>
#include <QImage>
#include <QList>

class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSpinBox;
#ifdef QODE_HAS_MULTIMEDIA
class QMediaPlayer;
class QVideoFrame;
class QVideoSink;
#endif

// The media panel's Save as GIF… for a video (a device's screen recording): a time range, a width and a frame rate.
// The range is played once in a hidden player (Qt Multimedia) and frames are taken from its video sink at the chosen
// rate, then GifWriter encodes them in a worker thread. Needs Qt Multimedia (the media panel hides the button without it).
class GifExportDialog : public QDialog
{
    Q_OBJECT
public:
    GifExportDialog(const QString &video, qint64 durationMs, const QSize &videoSize, QWidget *parent = nullptr);

signals:
    void saved(const QString &path);

private:
    void start();
    void updateEstimate();
    void finishCapture();
    void setBusy(bool busy);
#ifdef QODE_HAS_MULTIMEDIA
    void onFrame(const QVideoFrame &frame);
#endif

    QString m_video, m_target;
    qint64 m_duration;
    QSize m_videoSize;
    QDoubleSpinBox *m_from, *m_to;
    QSpinBox *m_width, *m_fps;
    QLabel *m_estimate;
    QProgressBar *m_progress;
    QPushButton *m_save;
    QList<QImage> m_frames;
    QList<qint64> m_times; // each frame's time in the video (ms)
    qint64 m_startMs = 0, m_endMs = 0, m_next = 0;
    bool m_capturing = false;
#ifdef QODE_HAS_MULTIMEDIA
    QMediaPlayer *m_player = nullptr;
    QVideoSink *m_sink = nullptr;
#endif
};
