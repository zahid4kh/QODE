#include "android/AndroidCheck.h"

#include "android/AndroidProject.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QProcess>
#include <QTimer>

#include <utility>

AndroidCheck::AndroidCheck(QObject *parent)
    : QObject(parent), m_timeout(new QTimer(this))
{
    m_timeout->setSingleShot(true);
    m_timeout->setInterval(10 * 60 * 1000); // a first build downloads dependencies: generous, but not forever
    connect(m_timeout, &QTimer::timeout, this, &AndroidCheck::cancel);
}

AndroidCheck::~AndroidCheck()
{
    if (m_proc) {
        m_proc->disconnect(this);
        Platform::killTree(m_proc); // Windows: gradlew.bat runs in cmd
        m_proc->waitForFinished(1000);
    }
}

QStringList AndroidCheck::tasksOf(const QString &module, const QString &variant, bool application)
{
    const QString prefix = (module == QLatin1String(":") ? QString() : module) + QLatin1Char(':');
    QStringList out{prefix + AndroidProject::task(QStringLiteral("compile"), variant, QStringLiteral("JavaWithJavac"))};
    if (application)
        out << prefix + AndroidProject::task(QStringLiteral("process"), variant, QStringLiteral("Resources"));
    return out;
}

void AndroidCheck::check(const QString &root, const QString &module, const QString &variant, bool application, const QStringList &extraArgs)
{
    cancel();
    if (root != m_root)
        m_problems.clear();
    m_root = root;
    m_module = module;
    m_found.clear();
    m_output.clear();
    m_pending.clear();
    m_scanner.reset();
    m_scanner.setFolders([root] { return QStringList{root}; });
    m_scanner.setResourceResolver(m_resolver);

    auto *p = new QProcess(this);
    m_proc = p;
    p->setWorkingDirectory(root);
    p->setProcessChannelMode(QProcess::MergedChannels);
    QString program = Platform::wrapperFile(root, QStringLiteral("gradlew"));
    QStringList args = QStringList{QStringLiteral("--console=plain"), QStringLiteral("--continue")} + extraArgs + tasksOf(module, variant, application);
    if (program.isEmpty() && Platform::wrapperNeedsExecBit(root, QStringLiteral("gradlew"))) {
        program = QStringLiteral("sh");
        args.prepend(root + QStringLiteral("/gradlew"));
    } else if (program.isEmpty()) {
        program = QStringLiteral("gradle");
    }
    connect(p, &QProcess::readyRead, this, [this, p] {
        const QByteArray chunk = p->readAll();
        for (const BuildProblem &b : m_scanner.feed(chunk))
            if (b.error)
                m_found << b;
        if (m_output.size() < 64 * 1024)
            m_output += Platform::decodeOutput(chunk);
    });
    connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus status) {
        if (p != m_proc)
            return;
        for (const BuildProblem &b : m_scanner.feed("\n"))
            if (b.error)
                m_found << b;
        m_proc = nullptr;
        m_timeout->stop();
        p->deleteLater();
        const bool compiled = status == QProcess::NormalExit && code == 0;
        // Failed without a compiler error: Gradle stopped before compiling. Its "What went wrong" says why.
        QString reason;
        if (!compiled && m_found.isEmpty()) {
            const int at = int(m_output.indexOf(QLatin1String("* What went wrong:")));
            if (at >= 0)
                reason = m_output.mid(at + 18).trimmed().section(QLatin1Char('\n'), 0, 1).simplified();
        }
        const bool failedToRun = !compiled && m_found.isEmpty();
        if (!failedToRun) // a run that compiled nothing keeps the last list: nothing new is known
            m_problems = std::exchange(m_found, {});
        emit finished(compiled, failedToRun, reason);
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || p != m_proc)
            return;
        m_proc = nullptr;
        m_timeout->stop();
        p->deleteLater();
        emit finished(false, true, p->errorString());
    });
    Platform::setCommand(p, program, args);
    ProcessTree::track(p);
    m_timeout->start();
    emit started();
    p->start();
}

void AndroidCheck::cancel()
{
    if (!m_proc)
        return;
    QProcess *p = std::exchange(m_proc, nullptr);
    m_timeout->stop();
    p->disconnect(this);
    // Gradle's client ends at once on Ctrl+C / SIGTERM and the daemon cancels the build; kill what is left after a moment.
    ProcessTree::stop(p);
    QTimer::singleShot(3000, p, [p] {
        if (p->state() != QProcess::NotRunning)
            ProcessTree::kill(p->processId());
    });
    connect(p, &QProcess::finished, p, &QObject::deleteLater);
}
