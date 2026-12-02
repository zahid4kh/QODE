#include "media/GifExportDialog.h"

#include "dialogs/FileDialogs.h"
#include "media/GifWriter.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#ifdef QODE_HAS_MULTIMEDIA
#include <QMediaPlayer>
#include <QVideoFrame>
#include <QVideoSink>
#endif

#include <memory>

GifExportDialog::GifExportDialog(const QString &video, qint64 durationMs, const QSize &videoSize, QWidget *parent)
    : QDialog(parent), m_video(video), m_duration(durationMs), m_videoSize(videoSize)
{
    setWindowTitle(tr("Save as GIF"));
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("An animated picture of a part of the video, for a pull request, an issue or a chat."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto *form = new QFormLayout;
    const double seconds = qMax<qint64>(durationMs, 100) / 1000.0;
    m_from = new QDoubleSpinBox(this);
    m_from->setRange(0, seconds);
    m_from->setDecimals(1);
    m_from->setSingleStep(0.5);
    m_from->setSuffix(tr(" s"));
    m_to = new QDoubleSpinBox(this);
    m_to->setRange(0, seconds);
    m_to->setDecimals(1);
    m_to->setSingleStep(0.5);
    m_to->setSuffix(tr(" s"));
    m_to->setValue(qMin(seconds, 15.0));
    m_width = new QSpinBox(this);
    const int maxWidth = videoSize.isValid() && videoSize.width() > 0 ? videoSize.width() : 1080;
    m_width->setRange(120, maxWidth);
    m_width->setValue(qMin(360, maxWidth));
    m_width->setSuffix(tr(" px"));
    m_fps = new QSpinBox(this);
    m_fps->setRange(2, 30);
    m_fps->setValue(10);
    m_fps->setSuffix(tr(" fps"));
    form->addRow(tr("From:"), m_from);
    form->addRow(tr("To:"), m_to);
    form->addRow(tr("Width:"), m_width);
    form->addRow(tr("Frame rate:"), m_fps);
    layout->addLayout(form);
    m_estimate = new QLabel(this);
    m_estimate->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::byName(SettingsManager::instance().theme()).textMuted.name()));
    layout->addWidget(m_estimate);
    m_progress = new QProgressBar(this);
    m_progress->hide();
    layout->addWidget(m_progress);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_save = buttons->addButton(tr("Save…"), QDialogButtonBox::AcceptRole);
    m_save->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_save, &QPushButton::clicked, this, &GifExportDialog::start);
    for (QDoubleSpinBox *s : {m_from, m_to})
        connect(s, &QDoubleSpinBox::valueChanged, this, &GifExportDialog::updateEstimate);
    for (QSpinBox *s : {m_width, m_fps})
        connect(s, &QSpinBox::valueChanged, this, &GifExportDialog::updateEstimate);
    updateEstimate();
}

void GifExportDialog::updateEstimate()
{
    const double length = m_to->value() - m_from->value();
    if (length <= 0) {
        m_estimate->setText(tr("The end must come after the start."));
        m_save->setEnabled(false);
        return;
    }
    const int frames = int(length * m_fps->value());
    QString height;
    if (m_videoSize.isValid() && m_videoSize.width() > 0)
        height = tr(" × %1 px").arg(m_videoSize.height() * m_width->value() / m_videoSize.width());
    m_estimate->setText(tr("%1 s, about %2 frames of %3 px%4").arg(QString::number(length, 'f', 1)).arg(frames).arg(m_width->value()).arg(height));
    m_save->setEnabled(frames > 0 && frames <= 1200);
    if (frames > 1200)
        m_estimate->setText(m_estimate->text() + tr(": too many (1200 at most), shorten the range or lower the rate"));
}

void GifExportDialog::setBusy(bool busy)
{
    m_save->setEnabled(!busy);
    for (QWidget *w : {static_cast<QWidget *>(m_from), static_cast<QWidget *>(m_to), static_cast<QWidget *>(m_width), static_cast<QWidget *>(m_fps)})
        w->setEnabled(!busy);
    m_progress->setVisible(busy);
}

void GifExportDialog::start()
{
#ifdef QODE_HAS_MULTIMEDIA
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString suggested = QDir(pictures.isEmpty() ? QDir::homePath() : pictures).filePath(QFileInfo(m_video).completeBaseName() + QStringLiteral(".gif"));
    m_target = FileDialogs::getSaveFileName(this, tr("Save GIF"), suggested, tr("GIF images (*.gif)"));
    if (m_target.isEmpty())
        return;
    if (!m_target.endsWith(QLatin1String(".gif"), Qt::CaseInsensitive))
        m_target += QStringLiteral(".gif");
    m_startMs = qint64(m_from->value() * 1000);
    m_endMs = qint64(m_to->value() * 1000);
    m_next = m_startMs;
    m_frames.clear();
    m_times.clear();
    setBusy(true);
    m_progress->setRange(0, int(m_endMs - m_startMs));
    m_progress->setValue(0);
    m_progress->setFormat(tr("Reading frames… %p%"));
    // The range is played once (a hidden player without sound) and frames are taken as they come.
    m_player = new QMediaPlayer(this);
    m_sink = new QVideoSink(this);
    m_player->setVideoSink(m_sink);
    connect(m_sink, &QVideoSink::videoFrameChanged, this, &GifExportDialog::onFrame);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if (status == QMediaPlayer::LoadedMedia && !m_capturing) {
            m_capturing = true;
            m_player->setPosition(m_startMs);
            m_player->play();
        } else if (status == QMediaPlayer::EndOfMedia && m_capturing) {
            finishCapture();
        }
    });
    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &message) {
        m_capturing = false;
        setBusy(false);
        m_estimate->setText(tr("The video could not be read: %1").arg(message));
    });
    QTimer::singleShot(int(m_endMs - m_startMs) + 20000, this, [this] {
        if (m_capturing)
            finishCapture();
    });
    m_player->setSource(QUrl::fromLocalFile(m_video));
#endif
}

#ifdef QODE_HAS_MULTIMEDIA
void GifExportDialog::onFrame(const QVideoFrame &frame)
{
    if (!m_capturing || !frame.isValid())
        return;
    const qint64 t = frame.startTime() >= 0 ? frame.startTime() / 1000 : m_player->position();
    if (t + 20 < m_startMs)
        return; // decoded on the way to the start (from the key frame before it)
    if (t > m_endMs) {
        finishCapture();
        return;
    }
    m_progress->setValue(int(qBound<qint64>(0, t - m_startMs, m_endMs - m_startMs)));
    if (t + 5 < m_next)
        return;
    const QImage img = frame.toImage();
    if (img.isNull())
        return;
    const int w = m_width->value();
    m_frames << img.scaledToWidth(w, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    m_times << qMax(t, m_startMs);
    // Frames are evenly spaced even when the video's are not: the next one is due one step after this step.
    const qint64 step = 1000 / m_fps->value();
    while (m_next <= t)
        m_next += step;
}
#endif

void GifExportDialog::finishCapture()
{
#ifdef QODE_HAS_MULTIMEDIA
    if (!m_capturing)
        return;
    m_capturing = false;
    m_player->stop();
    m_player->deleteLater();
    m_player = nullptr;
#endif
    if (m_frames.isEmpty()) {
        setBusy(false);
        m_estimate->setText(tr("No frames could be read from the video."));
        return;
    }
    m_progress->setRange(0, 0);
    m_progress->setFormat(tr("Writing the GIF…"));
    const QList<QImage> frames = std::exchange(m_frames, {});
    // Each frame stays until the next one: a screen recording has frames only where the screen changed (an emulator's
    // can be 3 fps on average), so a fixed delay would shorten the GIF.
    QList<int> delays;
    const qint64 end = m_duration > 0 ? qMin(m_endMs, m_duration) : m_endMs;
    for (int i = 0; i < frames.size(); ++i) {
        const qint64 from = i == 0 ? m_startMs : m_times.at(i);
        const qint64 to = i + 1 < m_times.size() ? m_times.at(i + 1) : qMax(end, from + 1000 / m_fps->value());
        delays << int(qMax<qint64>(2, (to - from + 5) / 10));
    }
    auto result = std::make_shared<QByteArray>();
    QThread *thread = QThread::create([result, frames, delays] { *result = GifWriter::encode(frames, delays); });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, result] {
        QSaveFile f(m_target);
        if (result->isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(*result) != result->size() || !f.commit()) {
            setBusy(false);
            m_estimate->setText(tr("Could not write %1").arg(QDir::toNativeSeparators(m_target)));
            return;
        }
        emit saved(m_target);
        accept();
    });
    thread->start(QThread::LowPriority);
}
