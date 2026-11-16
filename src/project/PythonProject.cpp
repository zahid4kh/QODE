#include "PythonProject.h"

#include "platform/Platform.h"
#include "project/PythonEnv.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

namespace {

// `python -c code` with the system interpreter: its trimmed output, or an empty string when it fails.
QString askPython(const QString &python, const QString &code, bool *ok = nullptr)
{
    if (ok)
        *ok = false;
    if (python.isEmpty())
        return {};
    QProcess p;
    p.setStandardInputFile(QProcess::nullDevice());
    p.start(python, {QStringLiteral("-c"), code});
    if (!p.waitForFinished(8000) || p.exitStatus() != QProcess::NormalExit) {
        p.kill();
        p.waitForFinished(1000);
        return {};
    }
    if (ok)
        *ok = p.exitCode() == 0;
    return Platform::decodeOutput(p.readAllStandardOutput()).trimmed();
}

// Console scripts declared in pyproject.toml ([project.scripts] name = "module:function").
QStringList consoleScripts(const QString &root)
{
    QFile f(QDir(root).filePath(QStringLiteral("pyproject.toml")));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression entry(QStringLiteral(R"(^\s*["']?([A-Za-z0-9_.-]+)["']?\s*=)"));
    QStringList out;
    bool inScripts = false;
    for (const QString &raw : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1Char('['))) {
            inScripts = line == QLatin1String("[project.scripts]");
            continue;
        }
        if (!inScripts)
            continue;
        const auto m = entry.match(line);
        if (m.hasMatch())
            out << m.captured(1);
    }
    return out;
}

} // namespace

PythonProject PythonProject::detect(const QString &root)
{
    PythonProject p;
    const QDir dir(root);
    if (root.isEmpty() || !dir.exists())
        return p;
    const bool markers = dir.exists(QStringLiteral("pyproject.toml")) || dir.exists(QStringLiteral("setup.py"))
                         || dir.exists(QStringLiteral("setup.cfg")) || dir.exists(QStringLiteral("requirements.txt"));
    const QStringList pyFiles = dir.entryList({QStringLiteral("*.py")}, QDir::Files, QDir::Name);
    if (!markers && pyFiles.isEmpty())
        return p;

    const QString venv = PythonEnv::activeVenv(root);
    if (!venv.isEmpty() && !PythonEnv::venvPython(root, venv).isEmpty())
        p.m_interpreter = venv + QLatin1Char('/') + Platform::venvBinDir() + QStringLiteral("/python") + Platform::exeSuffix();
    else
        p.m_interpreter = Platform::pythonCommand();
    const QString py = p.m_interpreter;

    // Packages at the top level with a __main__.py: python -m pkg (the project root is on sys.path, no install needed).
    for (const QString &d : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (d == venv || d.startsWith(QLatin1Char('.')) || d.startsWith(QLatin1Char('_')) || d == QLatin1String("tests"))
            continue;
        if (QFileInfo::exists(dir.filePath(d + QStringLiteral("/__main__.py")))) {
            p.m_configs.append({QStringLiteral("Run package %1").arg(d), QStringLiteral("%1 -m %2").arg(py, d)});
            if (p.m_kind.isEmpty())
                p.m_kind = QStringLiteral("package %1").arg(d);
        }
    }
    // Scripts with a conventional name.
    for (const char *name : {"main.py", "app.py", "run.py", "cli.py", "__main__.py"}) {
        const QString file = QString::fromLatin1(name);
        if (!pyFiles.contains(file))
            continue;
        p.m_configs.append({QStringLiteral("Run %1").arg(file), QStringLiteral("%1 %2").arg(py, file)});
        if (p.m_kind.isEmpty())
            p.m_kind = QStringLiteral("script %1").arg(file);
    }
    if (pyFiles.contains(QStringLiteral("manage.py"))) {
        p.m_configs.append({QStringLiteral("Django: runserver"), QStringLiteral("%1 manage.py runserver").arg(py)});
        if (p.m_kind.isEmpty())
            p.m_kind = QStringLiteral("Django project");
    }
    // Console scripts the venv has installed (pip install -e .).
    if (!venv.isEmpty()) {
        for (const QString &s : consoleScripts(root))
            if (!Platform::venvProgram(dir.filePath(venv), s).isEmpty())
                p.m_configs.append({QStringLiteral("Run script %1 (installed in %2)").arg(s, venv),
                                    venv + QLatin1Char('/') + Platform::venvBinDir() + QLatin1Char('/') + s + Platform::exeSuffix()});
    }
    // Tests.
    const bool tests = dir.exists(QStringLiteral("tests")) || dir.exists(QStringLiteral("test"))
                       || !dir.entryList({QStringLiteral("test_*.py"), QStringLiteral("*_test.py")}, QDir::Files).isEmpty();
    if (tests) {
        if (!venv.isEmpty() && !Platform::venvProgram(dir.filePath(venv), QStringLiteral("pytest")).isEmpty())
            p.m_configs.append({QStringLiteral("Run tests (pytest)"), QStringLiteral("%1 -m pytest").arg(py)});
        p.m_configs.append({QStringLiteral("Run tests (unittest)"), QStringLiteral("%1 -m unittest").arg(py)});
    }
    if (p.m_kind.isEmpty())
        p.m_kind = QStringLiteral("project");
    return p;
}

PythonProject::Interpreter PythonProject::systemPython()
{
    static bool done = false;
    static Interpreter found;
    if (done)
        return found;
    done = true;
    found.path = Platform::pythonInterpreter();
    bool ok = false;
    const QString v = askPython(found.path, QStringLiteral("import sys; print('%d.%d.%d' % sys.version_info[:3])"), &ok);
    if (!ok || v.isEmpty() || !v.at(0).isDigit()) {
        found = {};
        return found;
    }
    found.version = v;
    return found;
}

bool PythonProject::systemCanMakeVenv()
{
    static int answer = -1;
    if (answer < 0) {
        bool ok = false;
        askPython(systemPython().path, QStringLiteral("import venv, ensurepip"), &ok);
        answer = ok ? 1 : 0;
    }
    return answer == 1;
}
