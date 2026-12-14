// MainWindow's Python web server: the toolbar strip for a Django / Flask / FastAPI application (python/PythonBar), and
// debugging it: the server runs under `python -m debugpy --listen`, and once it printed its address the debugger
// attaches, so breakpoints in its code stop on a request. See dev-docs/python.md and dev-docs/debug.md.
#include "MainWindow.h"

#include "android/AndroidAppDebug.h"
#include "debug/DebugAdapters.h"
#include "debug/DebugPanel.h"
#include "debug/DebugSession.h"
#include "editor/EditorManager.h"
#include "python/PythonBar.h"
#include "python/PythonServer.h"
#include "webdev/WebPreview.h"

#include <QMessageBox>
#include <QStatusBar>
#include <QToolBar>

#include <utility>

void MainWindow::setupPythonBar(QToolBar *tb)
{
    m_pythonBar = new PythonBar(this);
    m_pythonBarAct = tb->addWidget(m_pythonBar);
    m_pythonBarAct->setVisible(false);
    connect(m_pythonBar, &PythonBar::availabilityChanged, this, [this] {
        updateRunToolbar();
        updateActions();
        updatePreviewTargets();
    });
    connect(m_pythonBar, &PythonBar::stateChanged, this, [this] {
        updateActions();
        updatePreviewTargets();
        if (m_pythonAttachPending) {
            const DevServer::State s = m_pythonBar->server()->state();
            if (s == DevServer::State::Running)
                attachPythonServer();
            else if (s == DevServer::State::Stopped || s == DevServer::State::Failed) {
                m_pythonAttachPending = false;
                m_debugEndReason = tr("the server stopped before the debugger attached: %1").arg(m_pythonBar->server()->errorString());
                if (m_debugPanel)
                    m_debugPanel->setStatus(m_debugEndReason);
            }
        }
    });
    connect(m_pythonBar, &PythonBar::previewRequested, this, [this] {
        if (rightPanelShows(m_webPreview) && m_webPreview->currentTarget() == QLatin1String("python"))
            hideMedia();
        else
            showPreviewTarget(QStringLiteral("python"), false);
    });
    connect(m_pythonBar, &PythonBar::debugRequested, this, [this] {
        NativeDebugRequest req;
        debugPythonServer(req);
    });
}

void MainWindow::debugPythonServer(NativeDebugRequest &req)
{
    if (!m_pythonBar || !m_pythonBar->isAvailable()) {
        req.error = QStringLiteral("the project has no Django / Flask / FastAPI application");
        return;
    }
    const PythonWebApp &app = m_pythonBar->app();
    if (!app.problem.isEmpty()) {
        req.error = app.problem;
        if (req.interactive)
            QMessageBox::warning(this, tr("Debug"), app.problem);
        return;
    }
    const DebugAdapters::Found adapter = DebugAdapters::python(app.interpreter);
    if (!adapter.ok()) {
        offerDebugpy(adapter.problem, adapter.install, req);
        return;
    }
    if (m_debug->isActive() || m_debugBuild) {
        if (req.interactive && !m_pythonAttachPending) {
            const auto answer = QMessageBox::question(this, tr("Debug"), tr("A debug session is running. Stop it and start a new one?"));
            if (answer != QMessageBox::Yes)
                return;
        }
        if (m_debugBuild) {
            m_debugBuild->deleteLater();
            m_debugBuild = nullptr;
        }
        if (m_debug->isActive())
            m_debug->stop(true);
    }
    if (!m_editors->saveAll())
        return;
    // A running server restarts under debugpy (one process: no auto-reload, which would start a second one).
    m_pythonBar->stop();
    m_pythonAttachPending = true;
    m_debugLanguage = QStringLiteral("python");
    m_debugOutput.clear();
    m_debugEndReason.clear();
    debugPanel()->setTarget(tr("the %1 server").arg(app.framework));
    m_debugPanel->setExceptionOptionVisible(true);
    m_debugPanel->setStatus(tr("Starting the %1 server under the debugger…").arg(app.framework));
    showDebugPanel();
    m_pythonBar->startDebug(DebugSession::freePort());
}

// The server printed its address, so debugpy (started before the application's code) listens: attach.
void MainWindow::attachPythonServer()
{
    m_pythonAttachPending = false;
    PythonServer *server = m_pythonBar->server();
    if (!server || server->debugPort() <= 0)
        return;
    const PythonWebApp &app = m_pythonBar->app();
    const DebugAdapters::Found adapter = DebugAdapters::python(app.interpreter);
    if (!adapter.ok())
        return;
    if (std::exchange(m_androidSession, false))
        m_androidDebug->cancel();
    m_debugLanguage = QStringLiteral("python");
    debugPanel()->setTarget(tr("the %1 server").arg(app.framework));
    breakpointsEdited(nullptr, nullptr);
    m_debug->startDap(DebugAdapters::pythonAttach(adapter, server->debugPort(), app.workDir), breakpointSpecs(), m_debugPanel->breakOnUncaught());
    statusBar()->showMessage(tr("Debugging the %1 server on %2: breakpoints stop on a request").arg(app.framework, server->url()), 8000);
}
