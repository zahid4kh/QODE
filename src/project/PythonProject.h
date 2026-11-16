#pragma once

#include <QList>
#include <QString>

// Recognises Python projects and proposes the commands that run and test them: a package with a __main__.py
// (python -m pkg), a main.py / app.py style script, console scripts installed into the venv, the tests (pytest when the
// venv has it, else unittest). The commands use the project's virtual environment interpreter when it has one, so
// they work whether or not a shell activated it. Also finds the system Python for the New Project dialog.
class PythonProject
{
public:
    struct Config {
        QString name;    // e.g. "Run package myapp"
        QString command; // shell command, run from the project root
    };

    // Invalid when `root` has no Python files at its top level or nothing runnable.
    static PythonProject detect(const QString &root);

    bool isValid() const { return !m_configs.isEmpty(); }
    // Runnable configurations first, then the tests.
    const QList<Config> &configs() const { return m_configs; }
    QString runCommand() const { return m_configs.isEmpty() ? QString() : m_configs.first().command; }
    // "package myapp" / "script main.py" / "project".
    QString kind() const { return m_kind; }
    // What the commands start with: ".venv/bin/python" (root-relative) or the system command (python3 / py).
    QString interpreter() const { return m_interpreter; }

    // The system Python 3 (Platform::pythonInterpreter) and its version ("3.12.3"); both empty when there is none.
    // Asked once per QODE process.
    struct Interpreter {
        QString path;
        QString version;
    };
    static Interpreter systemPython();
    // Whether the system Python can create a virtual environment with pip in it (`python -m venv`): Debian and Ubuntu
    // ship the venv module's ensurepip in a separate package (python3-venv). Asked once per QODE process.
    static bool systemCanMakeVenv();

private:
    QList<Config> m_configs;
    QString m_kind;
    QString m_interpreter;
};
