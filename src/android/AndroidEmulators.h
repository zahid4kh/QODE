#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>

#include <functional>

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

    // `extra`: more emulator options, e.g. -wipe-data (the AVD's data reset to a fresh device first).
    void start(const QString &avd, const QStringList &extra = {});
    bool isStarting(const QString &avd) const { return m_starting.contains(avd); }
    void appeared(const QString &avd); // adb lists the emulator of `avd`: it started

    static QString logFile(const QString &avd);
    // `emulator -list-avds` output → AVD names (the emulator's own INFO / WARNING lines skipped).
    static QStringList parseList(const QString &output);
    // What an emulator log says about why it ended (its PANIC / FATAL line, else its last ERROR line); "" when nothing.
    static QString failureLine(const QString &log);

    // --- AVDs on disk (no emulator needed) ---
    // Where the AVDs live, as the emulator and avdmanager find it: ANDROID_AVD_HOME, else ANDROID_USER_HOME/avd, else
    // ANDROID_SDK_HOME/.android/avd, else ~/.android/avd.
    static QString avdHome();
    struct Avd {
        QString name;     // "Pixel_9_API_36"
        QString folder;   // the .avd folder ("" when its .ini is missing)
        QString device;   // "Pixel 9" (hw.device.name: "pixel_9" when there is no display name)
        QString image;    // the system image's sdkmanager name: "system-images;android-36;google_apis;x86_64"
        int api = 0;      // 36
        int ramMb = 0;    // hw.ramSize, 0 = not set
        QString storage;  // disk.dataPartition.size: "6G", "" = not set
    };
    // What `name`'s .ini and config.ini say (name only when they cannot be read).
    static Avd details(const QString &name);
    // Sets `values` in the AVD's config.ini (keys replaced in place, new ones appended); false when it cannot be written.
    static bool setConfig(const QString &avdFolder, const QList<QPair<QString, QString>> &values);

    // `avdmanager list device` → (id, "Name (OEM)") per hardware profile, in its order.
    static QList<QPair<QString, QString>> parseDevices(const QString &output);
    // The system image that suits this computer for platform `api`: "system-images;android-<api>;google_apis;x86_64"
    // (arm64-v8a on an ARM computer).
    static QString imageFor(int api);
    // Runs avdmanager (a .bat on Windows) with JAVA_HOME = `javaHome` (when given; it needs Java 17 or newer), answers
    // "no" to its custom hardware profile question, and calls `done` with the exit code (-1: did not start or ran over
    // 2 minutes) and its output (stdout + stderr). The process belongs to `owner`.
    static void runAvdManager(QObject *owner, const QString &avdmanager, const QString &javaHome, const QStringList &args,
                              const std::function<void(int, const QString &)> &done);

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
