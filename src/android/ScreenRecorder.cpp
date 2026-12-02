#include "android/ScreenRecorder.h"

#include "android/AndroidDevices.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

namespace {
// SIGINT makes screenrecord finish the MP4 (its moov atom); pkill is in toybox since Android 7, pidof before that.
const QString kStop = QStringLiteral("pkill -INT screenrecord || kill -INT $(pidof screenrecord)");
} // namespace

ScreenRecorder::ScreenRecorder(QObject *parent)
    : QObject(parent)
{
}

ScreenRecorder::~ScreenRecorder()
{
    if (m_process && !m_stopping) {
        // QODE closes while recording: the device stops too (the file stays in /data/local/tmp).
        QProcess stop;
        Platform::setCommand(&stop, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("shell"), kStop});
        Platform::setNoConsole(&stop);
        stop.startDetached();
    }
}

QString ScreenRecorder::localFile() const
{
    const QString dir = AppPaths::cache(QStringLiteral("android/recordings"));
    QDir().mkpath(dir);
    QString base = m_label;
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("-"));
    return QStringLiteral("%1/%2-%3.mp4").arg(dir, base, QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
}

void ScreenRecorder::start(const QString &adb, const QString &serial, const QString &label)
{
    if (m_process)
        return;
    m_adb = adb;
    m_serial = serial;
    m_label = label;
    m_stopping = false;
    m_remote = QStringLiteral("/data/local/tmp/qode-screen-%1.mp4").arg(QDateTime::currentMSecsSinceEpoch());
    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    Platform::setCommand(m_process, adb,
                         {QStringLiteral("-s"), serial, QStringLiteral("shell"), QStringLiteral("screenrecord"), QStringLiteral("--bit-rate"),
                          QStringLiteral("8000000"), QStringLiteral("--time-limit"), QString::number(kLimitSeconds), m_remote});
    QProcess *p = m_process;
    connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus status) {
        if (p == m_process)
            recorded(status == QProcess::NormalExit && code == 0, Platform::decodeOutput(p->readAll()).trimmed());
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && p == m_process)
            fail(tr("adb did not start"));
    });
    m_clock.start();
    p->start();
    emit stateChanged();
}

void ScreenRecorder::stop()
{
    if (!m_process || m_stopping)
        return;
    m_stopping = true;
    emit stateChanged();
    AndroidDevices::run(this, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("shell"), kStop}, [](int, const QString &) {});
    // screenrecord ends within a second of SIGINT; when it does not, adb is stopped and the file pulled as it is.
    QProcess *p = m_process;
    QTimer::singleShot(8000, this, [this, p] {
        if (p == m_process && p->state() != QProcess::NotRunning)
            Platform::killTree(p);
    });
}

void ScreenRecorder::recorded(bool ok, const QString &output)
{
    // A device that rejects the size or the encoder answers at once ("ERROR: unable to …").
    if (!ok && !m_stopping && output.contains(QLatin1String("ERROR"))) {
        fail(output.section(QLatin1Char('\n'), -1));
        return;
    }
    m_stopping = true;
    emit stateChanged();
    const QString file = localFile();
    AndroidDevices::run(
        this, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("pull"), m_remote, file},
        [this, file, output](int code, const QString &out) {
            AndroidDevices::run(this, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("rm"), QStringLiteral("-f"), m_remote},
                                [](int, const QString &) {});
            if (code != 0 || !QFileInfo(file).isFile() || QFileInfo(file).size() == 0) {
                QFile::remove(file);
                const QString why = (output.isEmpty() ? out : output).section(QLatin1Char('\n'), -1).trimmed();
                fail(why.isEmpty() ? tr("the device gave no recording") : why);
                return;
            }
            // The newest 10 recordings stay.
            QDir dir(QFileInfo(file).absolutePath());
            const QFileInfoList all = dir.entryInfoList({QStringLiteral("*.mp4")}, QDir::Files, QDir::Time);
            for (int i = 10; i < all.size(); ++i)
                QFile::remove(all.at(i).absoluteFilePath());
            m_process->deleteLater();
            m_process = nullptr;
            m_stopping = false;
            m_clock.invalidate();
            emit stateChanged();
            emit finished(file, QString());
        },
        120000);
}

void ScreenRecorder::fail(const QString &error)
{
    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_stopping = false;
    m_clock.invalidate();
    emit stateChanged();
    emit finished(QString(), error);
}
