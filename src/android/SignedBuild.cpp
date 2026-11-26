#include "android/SignedBuild.h"

#include "android/AndroidProject.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include <utility>

namespace {
const char kSigningScript[] = R"GROOVY(// Written by QODE (Generate Signed Bundle / APK). Signs one build type of one module with the key QODE hands over
// in its environment; only active when QODE_SIGNING_MODULE is set. Nothing of the project changes.
def qodeEnv = System.getenv()
def qodeModule = qodeEnv['QODE_SIGNING_MODULE']
if (qodeModule) {
    gradle.allprojects { p ->
        if (p.path != qodeModule)
            return
        p.pluginManager.withPlugin('com.android.application') {
            p.extensions.getByName('androidComponents').finalizeDsl { android ->
                def sc = android.signingConfigs.maybeCreate('qodeSigning')
                sc.storeFile = new File(qodeEnv['QODE_SIGNING_STORE_FILE'])
                sc.storePassword = qodeEnv['QODE_SIGNING_STORE_PASSWORD']
                sc.keyAlias = qodeEnv['QODE_SIGNING_KEY_ALIAS']
                sc.keyPassword = qodeEnv['QODE_SIGNING_KEY_PASSWORD']
                android.buildTypes.getByName(qodeEnv['QODE_SIGNING_BUILD_TYPE']).signingConfig = sc
            }
        }
    }
}
)GROOVY";
} // namespace

SignedBuild::SignedBuild(QObject *parent)
    : QObject(parent)
{
}

SignedBuild::~SignedBuild()
{
    if (m_proc) {
        m_proc->disconnect(this);
        ProcessTree::kill(m_proc->processId());
        m_proc->waitForFinished(2000);
    }
}

QString SignedBuild::signingInitScript()
{
    const QString dir = AppPaths::cache(QStringLiteral("android"));
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/qode-signing.init.gradle");
    const QByteArray body(kSigningScript);
    QFile cur(path);
    if (!cur.open(QIODevice::ReadOnly) || cur.readAll() != body) {
        cur.close();
        QSaveFile out(path);
        if (out.open(QIODevice::WriteOnly)) {
            out.write(body);
            out.commit();
        }
    }
    return path;
}

QStringList SignedBuild::arguments(const Options &o)
{
    QStringList args{QStringLiteral("--console=plain"), QStringLiteral("--init-script"), signingInitScript()};
    for (const QString &s : o.initScripts)
        args << QStringLiteral("--init-script") << s;
    const QString pre = o.module == QLatin1String(":") ? QStringLiteral(":") : o.module + QLatin1Char(':');
    args << pre + AndroidProject::task(o.bundle ? QStringLiteral("bundle") : QStringLiteral("assemble"), o.variant);
    return args;
}

QStringList SignedBuild::environment(const Options &o)
{
    return {QStringLiteral("QODE_SIGNING_MODULE=") + o.module, QStringLiteral("QODE_SIGNING_BUILD_TYPE=") + o.buildType,
            QStringLiteral("QODE_SIGNING_STORE_FILE=") + o.storeFile, QStringLiteral("QODE_SIGNING_STORE_PASSWORD=") + o.storePassword,
            QStringLiteral("QODE_SIGNING_KEY_ALIAS=") + o.keyAlias, QStringLiteral("QODE_SIGNING_KEY_PASSWORD=") + o.keyPassword};
}

void SignedBuild::start(const Options &options)
{
    stop();
    m_options = options;
    m_pending.clear();
    m_success = false;
    m_started = QDateTime::currentMSecsSinceEpoch();
    auto *p = new QProcess(this);
    m_proc = p;
    p->setWorkingDirectory(options.root);
    p->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const QString &e : environment(options))
        env.insert(e.section(QLatin1Char('='), 0, 0), e.section(QLatin1Char('='), 1));
    p->setProcessEnvironment(env);
    QString program = Platform::wrapperFile(options.root, QStringLiteral("gradlew"));
    QStringList args = arguments(options);
    if (program.isEmpty() && Platform::wrapperNeedsExecBit(options.root, QStringLiteral("gradlew"))) {
        program = QStringLiteral("sh");
        args.prepend(options.root + QStringLiteral("/gradlew"));
    } else if (program.isEmpty()) {
        program = QStringLiteral("gradle");
    }
    auto onLine = [this](const QString &l) {
        if (l.startsWith(QLatin1String("BUILD SUCCESSFUL")))
            m_success = true;
        emit line(l);
    };
    connect(p, &QProcess::readyRead, this, [p, this, onLine] {
        m_pending += p->readAll();
        int nl;
        while ((nl = m_pending.indexOf('\n')) >= 0) {
            const QString l = Platform::decodeOutput(m_pending.left(nl)).trimmed();
            m_pending.remove(0, nl + 1);
            onLine(l);
        }
    });
    connect(p, &QProcess::finished, this, [this, p, onLine](int code, QProcess::ExitStatus status) {
        if (p != m_proc)
            return;
        if (!m_pending.isEmpty())
            onLine(Platform::decodeOutput(std::exchange(m_pending, {})).trimmed());
        m_proc = nullptr;
        p->deleteLater();
        emit finished(m_success && status == QProcess::NormalExit && code == 0);
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || p != m_proc)
            return;
        emit line(tr("Could not start Gradle (%1)").arg(p->errorString()));
        m_proc = nullptr;
        p->deleteLater();
        emit finished(false);
    });
    Platform::setCommand(p, program, args);
    ProcessTree::track(p);
    emit started();
    p->start();
}

void SignedBuild::stop()
{
    if (!m_proc)
        return;
    QProcess *p = m_proc;
    ProcessTree::stop(p);
    QTimer::singleShot(3000, p, [p] {
        if (p->state() != QProcess::NotRunning)
            ProcessTree::kill(p->processId());
    });
}
