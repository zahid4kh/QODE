#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

class QTimer;

// The Android Virtual Devices of the SDK's emulator (Qt Core): `emulator -list-avds`, and starting one.
//
// An emulator is started detached (QProcess::startDetached), so it keeps running after QODE ends, as one started from
// a shell would; the device menu stops it (`adb emu kill`). Its output goes to AppPaths::cache("android")/
// emulator-<avd>.log (each start overwrites it). While it starts, QODE checks every second whether the process still
// runs: if it ends before adb lists it (no hardware acceleration, a missing system image), failed() names the
// emulator's ERROR / FATAL / PANIC line from that log.
class AndroidEmulators : public QObject
{
    Q_OBJECT
public:
    explicit AndroidEmulators(QObject *parent = nullptr);

    void setEmulator(const QString &file); // the SDK's emulator program; "" = not installed (the list empties)
    QString emulator() const { return m_emulator; }
    void refresh(); // lists the AVDs again (unless a listing runs)
    bool listed() const { return m_listed; }
    const QStringList &avds() const { return m_avds; }
    QString error() const { return m_error; } // why there is no list; "" when fine
    static QString notInstalled();            // error() while there is no emulator

    void start(const QString &avd);
    bool isStarting(const QString &avd) const { return m_starting.contains(avd); }
    void appeared(const QString &avd); // adb lists the emulator of `avd`: it started

    static QString logFile(const QString &avd);
    // `emulator -list-avds` output → AVD names (the emulator's own INFO / WARNING lines skipped).
    static QStringList parseList(const QString &output);
    // What an emulator log says about why it ended (its PANIC / FATAL line, else its last ERROR line); "" when nothing.
    static QString failureLine(const QString &log);

signals:
    void changed();
    void failed(const QString &avd, const QString &message);

private:
    void watch();

    struct Start {
        qint64 pid = 0;
        qint64 since = 0;
    };
    QString m_emulator, m_error;
    QStringList m_avds;
    QHash<QString, Start> m_starting;
    QTimer *m_watch;
    bool m_listed = false, m_running = false;
    int m_generation = 0;
};
