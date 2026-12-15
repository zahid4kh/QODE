#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QProcess;
class QTimer;

// The devices and emulators adb sees (Qt Core), while active (the Android bar is shown and QODE's window is in front):
// `adb track-devices` runs as a child and each change it reports lists the devices again (`adb devices -l`) at once;
// when it cannot run or ends, `adb devices -l` every 3 s instead (and every 15 s besides, in case a report was missed).
// The first listing starts adb's server if it is not running (as Android Studio does); that server keeps running after
// QODE ends, like adb's own. A device that is online but still starting (an emulator that just came up, a phone after
// a reboot: `getprop sys.boot_completed` is not 1) shows as booting, asked every 2 s until it is ready.
class AndroidDevices : public QObject
{
    Q_OBJECT
public:
    struct Device {
        QString serial;  // "emulator-5554", "R5CR10ABCDE", "192.168.1.5:5555"
        QString state;   // "device" (ready), "offline", "unauthorized", "no permissions", "authorizing", "recovery", …
        QString detail;  // adb's full state text ("no permissions (missing udev rules? …)")
        QString model, product, device, avd; // avd: an emulator's AVD name ("Pixel_9"), read once per emulator
        bool emulator = false;
        bool booting = false; // online, but Android has not finished starting: installing fails
        bool online() const { return state == QLatin1String("device"); }
        QString label() const; // "Pixel 9" (AVD or model, '_' as spaces), else the serial
    };

    explicit AndroidDevices(QObject *parent = nullptr);
    ~AndroidDevices() override;

    void setAdb(const QString &adb); // the adb file; "" = none (the list empties)
    QString adb() const { return m_adb; }
    void setActive(bool active);     // polls while active
    void refresh();                  // lists now (unless a listing runs)
    // Calls `then` once a listing finished: at once when one did since setAdb, else after the next one.
    void whenListed(const std::function<void()> &then);
    // Calls `then` once `serial` has finished starting, or is gone, or after `timeoutMs` (at once when not booting). A
    // device that goes offline for a moment meanwhile (adbd restarting during boot) is still waited for.
    void whenBooted(const QString &serial, const std::function<void()> &then, int timeoutMs = 180000);

    bool listed() const { return m_listed; }
    const QList<Device> &devices() const { return m_devices; }
    const Device *find(const QString &serial) const;
    QList<Device> online() const;
    QString error() const { return m_error; } // why there is no list ("adb not found", adb's message); "" when fine
    static QString notFound();                // error() while there is no adb

    // `adb devices -l` output → devices (the "List of devices attached" header and daemon messages skipped).
    static QList<Device> parse(const QString &output);

    // `adb exec-out screencap -p` output → the PNG in it. Phones with a second screen (Samsung's flip phones) print
    // "Multiple displays were found…" to stdout before the picture: anything before the PNG signature is dropped.
    // Empty when there is no PNG.
    static QByteArray screenshotPng(const QByteArray &output);

    // The `dumpsys activity activities` / `dumpsys window` lines about what is on screen → {activity, window}.
    // activity: the resumed activity's component (topResumedActivity= on Android 10+, mResumedActivity: before);
    // window: the focused window's title (mCurrentFocus=) when it is not the activity's own; it names a crash dialog ("Application Error: <app>")
    // or an ANR dialog that is not an activity. Either is empty when the output does not say.
    struct Screen { QString activity, window; };
    static Screen parseScreen(const QString &output);

    // Runs adb with `args` (no shell) and calls `done` with the exit code (-1: did not start or timed out) and the
    // decoded output (stdout + stderr, trimmed). The process belongs to `owner` and ends with it.
    static void run(QObject *owner, const QString &adb, const QStringList &args, const std::function<void(int, const QString &)> &done,
                    int timeoutMs = 15000);

signals:
    void changed();

private:
    void onListed(int code, const QString &out);
    void startTracking();
    void stopTracking();
    void checkBoot(const QString &serial);
    void bootChanged();

    QString m_adb, m_error;
    QList<Device> m_devices;
    QHash<QString, QString> m_avds; // emulator serial → AVD name
    QHash<QString, int> m_boot;     // serial → 0 asking, 1 ready, 2 booting (absent: not asked yet)
    QList<std::function<void()>> m_waiting;
    struct BootWait {
        QString serial;
        std::function<void()> then;
        qint64 until;
    };
    QList<BootWait> m_bootWaits;
    QTimer *m_timer;
    QProcess *m_track = nullptr;
    bool m_tracking = false; // track-devices runs and has answered
    bool m_running = false, m_listed = false, m_again = false;
    int m_generation = 0;
};
