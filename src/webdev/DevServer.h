#pragma once

#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>

class QTimer;

// One dev server (`npm run dev`, `bun dev`, ...) running as a child of QODE in its own process group, so stopping it
// also stops the node/bun processes it spawned. The port is read from what the server prints.
class DevServer : public QObject
{
    Q_OBJECT
public:
    enum class State { Stopped, Starting, Running, Failed };

    explicit DevServer(QObject *parent = nullptr);
    ~DevServer() override;

    // `port` > 0 is also exported as $PORT (the flag, if any, is already part of the command).
    void start(const QString &command, const QString &workDir, int port);
    void stop();
    void restart();

    State state() const { return m_state; }
    bool isActive() const { return m_state == State::Starting || m_state == State::Running; }
    int port() const { return m_port; }
    QString url() const;
    QString command() const { return m_command; }
    QString errorString() const { return m_error; }
    QString log() const { return m_log; }
    int starts() const { return m_starts; } // how many times the command was started (a restart counts)
    // Output counted since the start (log() keeps only the last 150k characters), for "what did it print since …".
    qint64 outputTotal() const { return m_outputTotal; }
    QString outputSince(qint64 mark) const; // all of log() when the mark is from before a restart or was trimmed away
    qint64 lastOutputAt() const { return m_lastOutputAt; } // ms since the epoch, 0 = nothing yet

signals:
    void stateChanged();
    void output(const QString &text);
    // The server runs but could not build the page (a bundler error); the preview shows it in its console.
    void buildError(const QString &message);

protected:
    // Looks at one output line; while Starting it decides when the server counts as Running (and on which port).
    virtual void scan(const QString &line);
    // Last chance to change the environment the command runs in (subclasses).
    virtual void adjustEnvironment(QProcessEnvironment &env);
    void setState(State s);

    State m_state = State::Stopped;
    QString m_error;
    int m_port = 0;

private:
    void onOutput();
    void onFinished(int code, QProcess::ExitStatus status);
    void stopTree(); // ProcessTree::stop / kill on the running process
    void killTree();

    QProcess *m_proc;
    QTimer *m_killTimer;
    QString m_command, m_workDir, m_log, m_pending;
    int m_wantedPort = 0;
    int m_starts = 0;
    qint64 m_outputTotal = 0, m_lastOutputAt = 0;
    bool m_stopping = false, m_restart = false;
};
