#include "python/PythonWebApp.h"

#include "jvm/JvmTools.h"
#include "platform/Platform.h"
#include "project/PythonEnv.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

namespace {
QString head(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(64 * 1024)) : QString();
}

// "app = Flask(__name__)" / "api: FastAPI = FastAPI()" at the start of a line: the variable, or "".
QString appVariable(const QString &text, const QString &cls)
{
    const QRegularExpression re(QStringLiteral(R"(^(\w+)\s*(?::\s*[\w.]+\s*)?=\s*(?:\w+\.)?%1\()").arg(cls), QRegularExpression::MultilineOption);
    return re.match(text).captured(1);
}
} // namespace

PythonWebApp PythonWebApp::detect(const QString &root)
{
    PythonWebApp app;
    const QDir dir(root);
    if (root.isEmpty() || !dir.exists())
        return app;
    app.workDir = root;
    const QString venv = PythonEnv::activeVenv(root);
    app.interpreter = venv.isEmpty() ? QString() : PythonEnv::venvPython(root, venv);
    if (app.interpreter.isEmpty())
        app.interpreter = Platform::pythonInterpreter();
    const QString venvDir = venv.isEmpty() ? QString() : dir.filePath(venv);
    auto missing = [&](const QString &program, const QString &package) {
        // Only a venv is checked: a system Python may have it as a module without the script.
        if (!venvDir.isEmpty() && Platform::venvProgram(venvDir, program).isEmpty())
            return QStringLiteral("%1 is not installed in %2 (Python Packages installs it)").arg(package, venv);
        return QString();
    };

    if (dir.exists(QStringLiteral("manage.py")) && head(dir.filePath(QStringLiteral("manage.py"))).contains(QLatin1String("django"))) {
        app.framework = QStringLiteral("Django");
        app.target = QStringLiteral("manage.py");
        app.file = dir.filePath(QStringLiteral("manage.py"));
        app.problem = missing(QStringLiteral("django-admin"), QStringLiteral("Django"));
        return app;
    }

    // Candidates: the usual names first, then the other top-level modules, then top-level packages' __init__ / main / app.
    QStringList files;
    for (const char *name : {"app.py", "main.py", "wsgi.py", "server.py", "api.py", "application.py"})
        if (dir.exists(QLatin1String(name)))
            files << QLatin1String(name);
    for (const QString &f : dir.entryList({QStringLiteral("*.py")}, QDir::Files, QDir::Name))
        if (!files.contains(f) && !f.startsWith(QLatin1String("test")) && f != QLatin1String("setup.py") && f != QLatin1String("conftest.py"))
            files << f;
    for (const QString &d : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (d.startsWith(QLatin1Char('.')) || d == venv || !dir.exists(d + QStringLiteral("/__init__.py")))
            continue;
        for (const char *name : {"__init__.py", "main.py", "app.py", "api.py"})
            if (dir.exists(d + QLatin1Char('/') + QLatin1String(name)))
                files << d + QLatin1Char('/') + QLatin1String(name);
    }
    for (const QString &rel : std::as_const(files)) {
        const QString text = head(dir.filePath(rel));
        QString module = rel.chopped(3).replace(QLatin1Char('/'), QLatin1Char('.'));
        if (module.endsWith(QLatin1String(".__init__")))
            module.chop(9);
        if (text.contains(QLatin1String("FastAPI"))) {
            const QString var = appVariable(text, QStringLiteral("FastAPI"));
            if (!var.isEmpty()) {
                app.framework = QStringLiteral("FastAPI");
                app.target = module + QLatin1Char(':') + var;
                app.file = dir.filePath(rel);
                app.problem = missing(QStringLiteral("uvicorn"), QStringLiteral("uvicorn"));
                return app;
            }
        }
        if (text.contains(QLatin1String("Flask"))) {
            const QString var = appVariable(text, QStringLiteral("Flask"));
            if (!var.isEmpty()) {
                app.framework = QStringLiteral("Flask");
                app.target = module + QLatin1Char(':') + var;
                app.file = dir.filePath(rel);
                app.problem = missing(QStringLiteral("flask"), QStringLiteral("Flask"));
                return app;
            }
        }
    }
    return app;
}

QStringList PythonWebApp::arguments(bool reload, int port) const
{
    QStringList a;
    if (framework == QLatin1String("Django")) {
        a << target << QStringLiteral("runserver");
        if (port > 0)
            a << QString::number(port);
        if (!reload)
            a << QStringLiteral("--noreload");
    } else if (framework == QLatin1String("Flask")) {
        a << QStringLiteral("-m") << QStringLiteral("flask") << QStringLiteral("--app") << target << QStringLiteral("run");
        if (port > 0)
            a << QStringLiteral("--port") << QString::number(port);
        // --debug: the reloader and the error page in the browser; a debugger wants one process and the exception.
        a << (reload ? QStringList{QStringLiteral("--debug")} : QStringList{QStringLiteral("--no-reload"), QStringLiteral("--no-debugger")});
    } else if (framework == QLatin1String("FastAPI")) {
        a << QStringLiteral("-m") << QStringLiteral("uvicorn") << target;
        if (port > 0)
            a << QStringLiteral("--port") << QString::number(port);
        if (reload)
            a << QStringLiteral("--reload");
    }
    return a;
}

QString PythonWebApp::command(bool reload, int port) const
{
    QStringList words{JvmTools::shellQuote(interpreter)};
    for (const QString &a : arguments(reload, port))
        words << JvmTools::shellQuote(a);
    return words.join(QLatin1Char(' '));
}
