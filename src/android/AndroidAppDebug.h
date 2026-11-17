#pragma once

#include <QObject>
#include <QString>

#include <functional>

class QElapsedTimer;
class QTimer;

// Connects QODE's JDWP debugger (debug/DebugSession) to an app on a device (Qt Core). The app is started by the
// caller's terminal command with `am start -D` (or an instrumented test run with debug=true), which makes it wait for a
// debugger. This object:
//   1. force-stops the app first, so the process found next is the new one, then calls `prepared` (the caller starts
//      the build in the terminal now; a later begin() or cancel() drops it);
//   2. asks `adb shell pidof <appId>` (older devices: `ps`) until the app's process appears;
//   3. forwards tcp:<port> on this machine to that process's JDWP (`adb forward tcp:<port> jdwp:<pid>`) and emits
//      forwarded(); the DebugSession, connecting to 127.0.0.1:<port> all along, gets through then;
//   4. removes the forward again on cancel() (the session ended).
class AndroidAppDebug : public QObject
{
    Q_OBJECT
public:
    explicit AndroidAppDebug(QObject *parent = nullptr);
    ~AndroidAppDebug() override;

    void begin(const QString &adb, const QString &serial, const QString &appId, int port, const std::function<void()> &prepared,
               int waitMs = 10 * 60 * 1000);
    void cancel(); // stops waiting and removes the forward
    bool isActive() const { return m_active; }
    QString appId() const { return m_appId; }
    QString serial() const { return m_serial; }

    // The app's process id in `adb shell pidof` / `adb shell ps` output; 0 when it is not there.
    static int pidFromPidof(const QString &output);
    static int pidFromPs(const QString &output, const QString &appId);

signals:
    void forwarded(int pid);
    void failed(const QString &reason);

private:
    void poll();
    void removeForward();

    QString m_adb, m_serial, m_appId;
    int m_port = 0, m_waitMs = 0, m_generation = 0;
    bool m_active = false, m_forwarded = false, m_usePs = false, m_polling = false;
    QTimer *m_timer;
    QElapsedTimer *m_clock;
};
