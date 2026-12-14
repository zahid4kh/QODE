#include "python/PythonBar.h"

#include "filesystem/WatchGuard.h"
#include "jvm/JvmTools.h"
#include "python/PythonServer.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"
#include "webdev/ServerDialogs.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QToolButton>
#include <QUrl>

PythonBar::PythonBar(QWidget *parent)
    : QWidget(parent), m_server(new PythonServer(this)), m_watcher(new QFileSystemWatcher(this)), m_redetect(new QTimer(this))
{
    m_redetect->setSingleShot(true);
    m_redetect->setInterval(500);
    connect(m_redetect, &QTimer::timeout, this, &PythonBar::redetect);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, m_redetect, qOverload<>(&QTimer::start));
    connect(m_watcher, &QFileSystemWatcher::fileChanged, m_redetect, qOverload<>(&QTimer::start));
    WatchGuard::registerWatcher(m_watcher, [this] { m_redetect->start(); }); // Windows: let go while a folder is renamed

    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(4, 0, 4, 0);
    l->setSpacing(2);
    m_dot = new QLabel(this);
    m_dot->setFixedSize(8, 8);
    m_text = new QLabel(this);
    m_text->setContentsMargins(4, 0, 6, 0);
    l->addWidget(m_dot, 0, Qt::AlignVCenter);
    l->addWidget(m_text, 0, Qt::AlignVCenter);
    auto button = [this, l](const QString &tip) {
        auto *b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setIconSize(QSize(16, 16));
        b->setToolTip(tip);
        l->addWidget(b);
        return b;
    };
    m_toggle = button(QString());
    m_restart = button(tr("Restart the server"));
    m_debug = button(tr("Debug the server: breakpoints in its code stop on a request (debugpy)"));
    m_preview = button(tr("Show the live preview of the page"));
    m_log = button(tr("Show the server log"));
    Icons::bind(m_preview, QStringLiteral(":/new-icons/globe.svg"));
    Icons::bind(m_restart, QStringLiteral(":/new-icons/refresh-cw.svg"));
    Icons::bind(m_debug, QStringLiteral(":/new-icons/bug.svg"));
    Icons::bind(m_log, QStringLiteral(":/new-icons/scroll-text.svg"));
    connect(m_toggle, &QToolButton::clicked, this, &PythonBar::toggle);
    connect(m_restart, &QToolButton::clicked, this, &PythonBar::restart);
    connect(m_debug, &QToolButton::clicked, this, &PythonBar::debugRequested);
    connect(m_preview, &QToolButton::clicked, this, &PythonBar::previewRequested);
#ifndef QODE_HAS_WEBENGINE
    m_preview->hide(); // no live preview in a build without Qt WebEngine
#endif
    connect(m_log, &QToolButton::clicked, this, &PythonBar::showLog);
    connect(m_text, &QLabel::linkActivated, this, [](const QString &url) { QDesktopServices::openUrl(QUrl(url)); });
    connect(m_server, &DevServer::stateChanged, this, [this] {
        if (!m_server->isActive())
            m_server->setDebugPort(0);
        refresh();
        emit stateChanged();
    });
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] { refresh(); });
    refresh();
}

bool PythonBar::isActive() const
{
    return m_server && m_server->isActive();
}

QString PythonBar::command() const
{
    return m_app.command(true);
}

void PythonBar::setProjectRoot(const QString &root)
{
    if (m_server)
        m_server->stop();
    m_root = root;
    redetect();
}

void PythonBar::redetect()
{
    const bool was = isAvailable();
    m_app = PythonWebApp::detect(m_root);
    const QStringList watched = m_watcher->files() + m_watcher->directories();
    if (!watched.isEmpty())
        m_watcher->removePaths(watched);
    if (!m_root.isEmpty()) {
        m_watcher->addPath(m_root); // a manage.py / app.py appearing
        if (!m_app.file.isEmpty())
            m_watcher->addPath(m_app.file);
    }
    refresh();
    if (was != isAvailable())
        emit availabilityChanged(isAvailable());
}

void PythonBar::start()
{
    if (!m_server)
        return;
    if (!m_server->isActive())
        redetect();
    if (!isAvailable())
        return;
    emit starting();
    m_server->setDebugPort(0);
    m_server->start(m_app.command(true), m_app.workDir, 0);
}

void PythonBar::startDebug(int port)
{
    if (!m_server || !isAvailable())
        return;
    emit starting();
    QStringList words{JvmTools::shellQuote(m_app.interpreter), QStringLiteral("-m"), QStringLiteral("debugpy"), QStringLiteral("--listen"),
                      QStringLiteral("127.0.0.1:%1").arg(port)};
    for (const QString &a : m_app.arguments(false))
        words << JvmTools::shellQuote(a);
    m_server->setDebugPort(port);
    m_server->start(words.join(QLatin1Char(' ')), m_app.workDir, 0);
}

void PythonBar::stop()
{
    if (m_server)
        m_server->stop();
}

void PythonBar::restart()
{
    if (!m_app.isValid())
        return;
    if (m_server && m_server->debugPort() > 0)
        emit debugRequested();
    else
        start();
}

void PythonBar::toggle()
{
    if (isActive())
        stop();
    else
        start();
}

void PythonBar::showLog()
{
    if (!m_server)
        return;
    if (!m_logDialog) {
        m_logDialog = new ServerLogDialog(m_server, window());
        m_logDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_logDialog, &QObject::destroyed, this, [this] { m_logDialog = nullptr; });
    }
    m_logDialog->show();
    m_logDialog->raise();
    m_logDialog->activateWindow();
}

void PythonBar::shutdown()
{
    delete m_server; // the destructor ends the process group
    m_server = nullptr;
}

void PythonBar::refresh()
{
    if (!m_server)
        return;
    const Theme theme = Theme::byName(SettingsManager::instance().theme());
    const QString green = theme.success.name(), red = theme.danger.name(), amber = theme.warning.name(), grey = theme.idle.name();
    const bool debugging = m_server->debugPort() > 0;
    QString colour = grey, text;
    bool rich = false;
    switch (m_server->state()) {
    case DevServer::State::Stopped:
        text = m_app.problem.isEmpty() ? tr("%1 stopped").arg(m_app.framework) : m_app.problem;
        break;
    case DevServer::State::Starting:
        colour = amber;
        text = debugging ? tr("Starting under the debugger…") : tr("Starting…");
        break;
    case DevServer::State::Running:
        colour = green;
        if (m_server->port() > 0) {
            rich = true;
            text = QStringLiteral("<a href=\"%1\" style=\"color:%2; text-decoration:none\">localhost:%3</a>%4")
                       .arg(m_server->url(), green)
                       .arg(m_server->port())
                       .arg(debugging ? tr(" (debugging)") : QString());
        } else {
            text = debugging ? tr("Running (debugging)") : tr("Running");
        }
        break;
    case DevServer::State::Failed:
        colour = red;
        text = m_server->errorString();
        break;
    }
    if (!rich)
        text = m_text->fontMetrics().elidedText(text, Qt::ElideRight, 260);
    m_dot->setStyleSheet(QStringLiteral("background:%1; border-radius:4px;").arg(colour));
    m_text->setTextFormat(rich ? Qt::RichText : Qt::PlainText);
    m_text->setText(text);
    m_text->setToolTip(m_server->state() == DevServer::State::Running && m_server->port() > 0
                           ? tr("%1 on %2 — click to open in the browser").arg(m_app.framework, m_server->url())
                           : (m_app.isValid() ? tr("%1 (%2)").arg(m_app.framework, command()) : QString()));
    m_text->setCursor(rich ? Qt::PointingHandCursor : Qt::ArrowCursor);
    const bool active = m_server->isActive();
    m_toggle->setIcon(Icons::tinted(active ? QStringLiteral(":/new-icons/square.svg") : QStringLiteral(":/new-icons/play.svg"),
                                    QColor(active ? red : green)));
    m_toggle->setToolTip(active ? tr("Stop the %1 server").arg(m_app.framework) : tr("Start the %1 server (%2)").arg(m_app.framework, command()));
    m_restart->setEnabled(m_server->state() != DevServer::State::Stopped);
}
