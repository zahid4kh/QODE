#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>

class QProcess;

// Record Screen (the device menu): `adb shell screenrecord` into /data/local/tmp on the device (at most three minutes,
// screenrecord's own limit), stopped with SIGINT so the MP4 is finished properly, then pulled into
// QODE's cache (`android/recordings`, the newest 10 kept) and removed from the device.
class ScreenRecorder : public QObject
{
    Q_OBJECT
public:
    explicit ScreenRecorder(QObject *parent = nullptr);
    ~ScreenRecorder() override;

    void start(const QString &adb, const QString &serial, const QString &label);
    void stop();                       // finishes the file and pulls it
    bool isActive() const { return m_process; } // recording or saving
    bool isStopping() const { return m_stopping; }
    QString serial() const { return m_serial; }
    QString label() const { return m_label; }
    qint64 elapsedMs() const { return m_clock.isValid() ? m_clock.elapsed() : 0; }

    static constexpr int kLimitSeconds = 180;

signals:
    void stateChanged();
    void finished(const QString &file, const QString &error); // the local MP4, or why there is none

private:
    void recorded(bool ok, const QString &output);
    void fail(const QString &error);
    QString localFile() const;

    QProcess *m_process = nullptr;
    QString m_adb, m_serial, m_label, m_remote;
    QElapsedTimer m_clock;
    bool m_stopping = false;
};
