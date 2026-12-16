#pragma once

#include <QList>
#include <QObject>
#include <QString>

class QThread;
class QTcpSocket;

// One tool on the welcome page's "Your machine" strip.
struct MachineTool {
    QString id;     // "jdk", "android", "device", "python", "node", "git", "claude", "rust"
    QString name;   // "JDK", "Android SDK", the device's model, …
    QString detail; // "21.0.5", "API 36", "connected"; empty when not found
    bool found = false;
};

// What the welcome page shows under "Your machine": the JDK, Android SDK, a connected Android device, Python, Node,
// git, the Claude Code CLI and Rust. The versions come from the tools' own files and `--version` runs on a worker
// thread, so nothing waits on them. The device is asked of an adb server that already runs (its port, 5037): QODE never
// starts one for this page.
class MachineTools : public QObject
{
    Q_OBJECT
public:
    explicit MachineTools(QObject *parent = nullptr);
    ~MachineTools() override;

    // Looks again, unless a look runs or the last one ended less than 30 s ago (`force` skips that wait).
    void refresh(bool force = false);

    // `--version` output → the version in it: "git version 2.43.0" → "2.43.0", "v22.11.0" → "22.11.0",
    // "rustc 1.83.0 (90b35a623 2024-11-26)" → "1.83.0", "2.1.3 (Claude Code)" → "2.1.3". Empty when there is none.
    static QString versionIn(const QString &output);
    // An adb host-protocol answer to "host:devices-l" (after OKAY and the 4-digit length) → the first ready device's
    // name ("Pixel 8"; '_' as spaces) and how many are ready.
    static QString firstDevice(const QString &listing, int *ready = nullptr);

signals:
    void ready(const QList<MachineTool> &tools);

private:
    void askAdb();
    void finish();

    QThread *m_thread = nullptr;
    QTcpSocket *m_adb = nullptr;
    QList<MachineTool> m_tools;   // the worker's results
    MachineTool m_device;         // from the adb server; found = false when none answers
    bool m_threadDone = false, m_adbDone = false;
    qint64 m_lastEnd = 0;
};
