#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

class QProcess;
class QTimer;

// A device's log (Qt Core): `adb -s <serial> logcat -v threadtime -T 5000` as a child process (the last 5000 lines, then
// what comes), parsed into entries and handed out in batches. Android 7 (API 24) and newer also get `-v uid`, so each
// line names the uid of the process that logged it (the app's lines are then known without its pid). Started again a
// few seconds after it ends while a device is set (the device rebooted or was unplugged and comes back).
class Logcat : public QObject
{
    Q_OBJECT
public:
    struct Entry {
        QString date, time; // "11-17", "17:40:01.123"
        int pid = 0, tid = 0;
        QChar level;        // V D I W E F A; ' ' for a line that is not a log line ("--------- beginning of main")
        QString uid;        // "10190" (older devices: "u0_a190"); "" without `-v uid`
        QString tag, message; // a message of several lines: one entry (see continues())
        qint64 seq = 0;     // set by LogcatView: its running number
        bool aboutApp = false; // set by LogcatView: a system notice about the app (its ANR)
        bool history = false;  // logged before logcat started (the replayed last lines): not announced
    };

    explicit Logcat(QObject *parent = nullptr);
    ~Logcat() override;

    void setDevice(const QString &adb, const QString &serial); // "" stops
    QString serial() const { return m_serial; }
    bool isRunning() const { return m_proc != nullptr; }
    void clearOnDevice(); // `adb logcat -c`: the device's buffers too
    // The device's processes (`ps`) → processesListed(): the names of processes started before the log's first line
    // (package: in the filter). Done when logcat starts; again on request, at most every 5 s.
    void listProcesses();

    // One `-v threadtime` line (with or without the uid column); false for anything else.
    static bool parse(const QString &line, Entry *entry);
    // logcat prints each line of a message with the same header: `next` is one more line of `prev` (same time, process,
    // thread, level and tag). Two log calls of one thread with one tag in the same millisecond look the same and join.
    static bool continues(const Entry &prev, const Entry &next);
    // Whether a logcat uid column ("10190", "u0_a190") is the uid `uid`.
    static bool sameUid(const QString &column, qint64 uid);
    // `pm list packages -U --user current <appId>` → the app's uid ("package:<appId> uid:10190"); -1 when not listed.
    static qint64 uidFromPackageList(const QString &output, const QString &appId);
    // `ps -A -o PID,NAME` (pidFirst) or an old device's plain `ps` (USER PID … NAME) → pid → process name.
    static QHash<int, QString> parseProcesses(const QString &output, bool pidFirst);
    // "Start proc 12345:com.example.app/u0a190 for …" (ActivityManager): the pid and process name, else 0.
    static int startedProcess(const Entry &entry, QString *process);

signals:
    void entries(const QList<Logcat::Entry> &batch);
    void stateChanged(); // started or ended
    void processesListed(const QHash<int, QString> &processes);

private:
    void launch(); // asks the device's API level and clock, then start()s
    void start();
    void flush();

    QString m_adb, m_serial;
    QString m_liveFrom;  // the device's clock when logcat started ("11-17 19:02:20"): older lines are history
    QString m_lastStamp; // the newest line handed out: after a restart, the replayed lines up to it are dropped
    int m_sdk = 0;       // the device's API level
    int m_generation = 0;
    bool m_asking = false, m_replaying = false, m_listing = false, m_listLater = false;
    qint64 m_listedAt = 0;
    QProcess *m_proc = nullptr;
    QTimer *m_retry, *m_batch;
    QByteArray m_pending;
    QList<Entry> m_queue;
};
