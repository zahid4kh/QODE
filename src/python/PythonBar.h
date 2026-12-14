#pragma once

#include "python/PythonWebApp.h"

#include <QWidget>

class PythonServer;
class ServerLogDialog;
class QFileSystemWatcher;
class QLabel;
class QTimer;
class QToolButton;

// Toolbar strip for a Python web application (Django, Flask, FastAPI): status dot, the address it listens on, start /
// stop, restart, debug (the window runs it under debugpy and attaches), the live preview and the log. Hidden (isAvailable() false) when
// the project is no such application. It owns the server process.
class PythonBar : public QWidget
{
    Q_OBJECT
public:
    explicit PythonBar(QWidget *parent = nullptr);

    void setProjectRoot(const QString &root); // re-detects; stops a running server of the previous project
    bool isAvailable() const { return m_app.isValid(); }
    bool isActive() const;
    PythonServer *server() const { return m_server; }
    const PythonWebApp &app() const { return m_app; }
    QString command() const; // what start() runs

    void start();    // with auto-reload; restarts when it runs
    // Under debugpy (`python -m debugpy --listen 127.0.0.1:<port> …`, one process): the window attaches to `port`.
    void startDebug(int port);
    void stop();
    void restart();  // the same way it runs now (a debug run asks the window again: debugRequested)
    void toggle();
    void showLog();
    void shutdown(); // blocks briefly until the server is gone (app closing)

signals:
    void availabilityChanged(bool available);
    void stateChanged();
    void starting();
    void debugRequested(); // the Debug button, or a restart of a debug run
    void previewRequested();

private:
    void redetect();
    void refresh();

    PythonServer *m_server;
    PythonWebApp m_app;
    QString m_root;
    QFileSystemWatcher *m_watcher;
    QTimer *m_redetect;
    QLabel *m_dot, *m_text;
    QToolButton *m_toggle, *m_restart, *m_debug, *m_preview, *m_log;
    ServerLogDialog *m_logDialog = nullptr;
};
