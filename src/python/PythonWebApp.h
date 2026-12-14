#pragma once

#include <QString>
#include <QStringList>

// A Python web application QODE can run as a server: Django (manage.py), Flask (a module that makes `x = Flask(…)`) or
// FastAPI (`x = FastAPI(…)`, served by uvicorn), with the project's virtual environment interpreter. Only the project's
// top level and its top-level packages are looked at. Nothing is written into the project.
struct PythonWebApp {
    QString framework;   // "Django", "Flask", "FastAPI"; empty = no web app
    QString interpreter; // absolute path of the python that runs it (the active venv's, else the system one)
    QString target;      // Django: "manage.py"; Flask / FastAPI: "module:variable" ("app:app", "api.main:app")
    QString file;        // the file that makes the app (absolute)
    QString problem;     // why it cannot start ("uvicorn is not installed in .venv"), empty when it can
    QString workDir;     // the project root

    bool isValid() const { return !framework.isEmpty(); }
    // The interpreter's arguments: with `reload` the framework's auto-reload (and Flask's debug mode); without, one
    // process, as a debugger needs. `port` 0 = the framework's default.
    QStringList arguments(bool reload, int port = 0) const;
    QString command(bool reload, int port = 0) const; // the same as one shell line, quoted for sh

    static PythonWebApp detect(const QString &root);
};
