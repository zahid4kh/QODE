// MainWindow's Python debugging: a script, a module or the project's run configuration started under debugpy (the
// project venv's `python -m debugpy.adapter`), with the same panel, gutter and chat tools as the other debuggers. A
// missing debugpy is offered for install into the venv. See dev-docs/debug.md.
#include "MainWindow.h"

#include "android/AndroidAppDebug.h"
#include "debug/DebugAdapters.h"
#include "debug/DebugPanel.h"
#include "debug/DebugSession.h"
#include "dialogs/PackagesDialog.h"
#include "editor/EditorManager.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "project/PythonEnv.h"
#include "project/PythonProject.h"
#include "python/PythonBar.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStatusBar>

#include <utility>

bool MainWindow::pythonDebugContext(const QString &path) const
{
    if (DebugAdapters::languageOf(path) == QLatin1String("python"))
        return true;
    // What PythonProject::detect starts from, without its venv lookups (this runs on every action update).
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    if (root.isEmpty())
        return false;
    const QDir dir(root);
    return dir.exists(QStringLiteral("pyproject.toml")) || dir.exists(QStringLiteral("setup.py")) || dir.exists(QStringLiteral("requirements.txt"))
           || !dir.entryList({QStringLiteral("*.py")}, QDir::Files).isEmpty();
}

QString MainWindow::debugPythonInterpreter() const
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    const QString venv = root.isEmpty() ? QString() : PythonEnv::activeVenv(root);
    const QString inVenv = venv.isEmpty() ? QString() : PythonEnv::venvPython(root, venv);
    return !inVenv.isEmpty() ? inVenv : Platform::pythonInterpreter();
}

bool MainWindow::offerDebugpy(const QString &problem, const QString &install, NativeDebugRequest &req)
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    const bool venv = !root.isEmpty() && !PythonEnv::activeVenv(root).isEmpty();
    req.error = QStringLiteral("%1. To get it: %2").arg(problem, install);
    if (!req.interactive)
        return false;
    if (!venv) {
        QMessageBox::information(this, tr("Debug"),
                                 tr("%1.\n\nPython debugging uses debugpy in the project's virtual environment. Create one in "
                                    "Python Packages (it offers to make .venv), then Debug again.")
                                     .arg(problem));
        showPythonPackages();
        return false;
    }
    QMessageBox box(QMessageBox::Question, tr("Debug"), tr("%1. Python debugging needs it in the virtual environment.").arg(problem),
                    QMessageBox::NoButton, this);
    QPushButton *installBtn = box.addButton(tr("Install debugpy"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(installBtn);
    box.exec();
    if (box.clickedButton() != installBtn)
        return false;
    showPythonPackages();
    if (m_pkgDialog)
        m_pkgDialog->installNow({QStringLiteral("debugpy")});
    statusBar()->showMessage(tr("Debug again when debugpy is installed"), 8000);
    return false;
}

void MainWindow::debugPython(const QString &file, NativeDebugRequest &req)
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    // A web application: Debug on its files (or with program "server") debugs the running server, unless the file is a
    // script of its own (an `if __name__ == "__main__"` guard).
    if (m_pythonBar && m_pythonBar->isAvailable() && (req.program == QLatin1String("server") || req.program.isEmpty())) {
        bool script = false;
        if (req.program.isEmpty() && DebugAdapters::languageOf(file) == QLatin1String("python") && !Platform::samePath(file, m_pythonBar->app().file)) {
            QFile f(file);
            const QString text = f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(256 * 1024)) : QString();
            script = text.contains(QLatin1String("__name__")) && text.contains(QLatin1String("__main__"));
        }
        if (!script) {
            debugPythonServer(req);
            return;
        }
    }
    const QString interpreter = debugPythonInterpreter();
    const DebugAdapters::Found adapter = DebugAdapters::python(interpreter);
    if (!adapter.ok()) {
        offerDebugpy(adapter.problem, adapter.install, req);
        return;
    }
    if (m_debug->isActive() || m_debugBuild) {
        if (req.interactive) {
            const auto answer = QMessageBox::question(this, tr("Debug"), tr("A debug session is running. Stop it and start a new one?"));
            if (answer != QMessageBox::Yes)
                return;
        }
        if (m_debugBuild) {
            Platform::killTree(m_debugBuild);
            m_debugBuild->deleteLater();
            m_debugBuild = nullptr;
        }
        if (m_debug->isActive())
            m_debug->stop(true);
    }

    // What to run: the given program ("app.py", "-m pkg"), the current .py file, else the project's run configuration.
    QString target = req.program;
    QStringList args = req.args;
    bool module = false;
    if (target.startsWith(QLatin1String("-m "))) {
        module = true;
        target = target.mid(3).trimmed();
    } else if (target.isEmpty() && DebugAdapters::languageOf(file) == QLatin1String("python")) {
        target = file;
    } else if (target.isEmpty() && !root.isEmpty()) {
        // "<python> -m pkg args" / "<python> script.py args" (PythonProject's commands start with the interpreter).
        const QStringList words = QProcess::splitCommand(PythonProject::detect(root).runCommand());
        if (words.size() >= 3 && words.at(1) == QLatin1String("-m")) {
            module = true;
            target = words.at(2);
            args = words.mid(3);
        } else if (words.size() >= 2) {
            target = words.at(1);
            args = words.mid(2);
        }
    }
    if (target.isEmpty()) {
        req.error = QStringLiteral("nothing to debug: pass path (a .py file) or program (\"-m module\")");
        if (req.interactive)
            statusBar()->showMessage(tr("Open the Python file to debug"), 5000);
        return;
    }
    const QString workDir = !root.isEmpty() ? root : QFileInfo(target).absolutePath();
    if (!module) {
        target = QDir(workDir).absoluteFilePath(target);
        if (!QFileInfo(target).isFile()) {
            req.error = QStringLiteral("%1 does not exist").arg(target);
            return;
        }
    }
    if (!m_editors->saveAll())
        return;
    if (std::exchange(m_androidSession, false))
        m_androidDebug->cancel();
    m_debugLanguage = QStringLiteral("python");
    m_debugOutput.clear();
    m_debugFile.clear();
    m_debugEndReason.clear();
    debugPanel()->setTarget(module ? target : QFileInfo(target).fileName());
    m_debugPanel->setExceptionOptionVisible(true);
    breakpointsEdited(nullptr, nullptr); // the panel's list is current
    m_debug->startDap(DebugAdapters::pythonLaunch(adapter, interpreter, target, module, args, workDir), breakpointSpecs(),
                      m_debugPanel->breakOnUncaught());
    showDebugPanel();
}
