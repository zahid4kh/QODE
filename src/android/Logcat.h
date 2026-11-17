#pragma once

#include <QList>
#include <QObject>
#include <QString>

class QProcess;
class QTimer;

// A device's log (Qt Core): `adb -s <serial> logcat -v threadtime -T 500` as a child process (the last 500 lines, then
// what comes), parsed into entries and handed out in batches. Started again a few seconds after it ends while a device
// is set (the device rebooted or was unplugged and comes back).
class Logcat : public QObject
{
    Q_OBJECT
public:
    struct Entry {
        QString date, time; // "11-17", "17:40:01.123"
        int pid = 0, tid = 0;
        QChar level;        // V D I W E F A; ' ' for a line that is not a log line ("--------- beginning of main")
        QString tag, message;
    };

    explicit Logcat(QObject *parent = nullptr);
    ~Logcat() override;

    void setDevice(const QString &adb, const QString &serial); // "" stops
    QString serial() const { return m_serial; }
    bool isRunning() const { return m_proc != nullptr; }
    void clearOnDevice(); // `adb logcat -c`: the device's buffers too

    // One `-v threadtime` line; false for anything else.
    static bool parse(const QString &line, Entry *entry);
    // "Start proc 12345:com.example.app/u0a190 for …" (ActivityManager): the pid and process name, else 0.
    static int startedProcess(const Entry &entry, QString *process);

signals:
    void entries(const QList<Logcat::Entry> &batch);
    void stateChanged(); // started or ended

private:
    void launch();
    void flush();

    QString m_adb, m_serial;
    QProcess *m_proc = nullptr;
    QTimer *m_retry, *m_batch;
    QByteArray m_pending;
    QList<Entry> m_queue;
};
