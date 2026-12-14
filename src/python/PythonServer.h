#pragma once

#include "webdev/DevServer.h"

// A Python web application (Django, Flask, FastAPI; see PythonWebApp) run by QODE. DevServer's handling (process
// group, the port from the first address it prints); Python's output unbuffered, so the address arrives at once, and
// a busy port as a readable reason. `debugPort()` is set while it runs under debugpy for the debugger to attach.
class PythonServer : public DevServer
{
    Q_OBJECT
public:
    explicit PythonServer(QObject *parent = nullptr) : DevServer(parent) {}

    int debugPort() const { return m_debugPort; }
    void setDebugPort(int port) { m_debugPort = port; } // 0 = a normal run

protected:
    void scan(const QString &line) override;
    void adjustEnvironment(QProcessEnvironment &env) override;

private:
    int m_debugPort = 0;
};
