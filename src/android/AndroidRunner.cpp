#include "android/AndroidRunner.h"

#include "android/AndroidProject.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QTimer>

#include <utility>

namespace {
const char kDeployScript[] = R"GROOVY(// Written by QODE (Android Run / live reload). `qodeDeploy` installs the APK(s) assemble<Variant> wrote for the
// current user only (adb install --user current: Gradle's install<Variant> installs for every user on the device, a
// work profile or Samsung's Secure Folder too) and starts the app. Only active with -Pqode.deploy.module.
import groovy.json.JsonSlurper

abstract class QodeDeployTask extends DefaultTask {
    @Internal abstract Property<String> getAdb()
    @Internal abstract Property<String> getSerial()
    @Internal abstract Property<String> getApkDir()
    @Internal abstract Property<String> getComponent()
    @Internal abstract Property<Boolean> getWaitForDebugger()
    @Internal abstract Property<String> getComposable()
    @Internal abstract Property<String> getProvider()

    @TaskAction
    void deploy() {
        File dir = new File(apkDir.get())
        List<File> apks = []
        File meta = new File(dir, 'output-metadata.json')
        if (meta.isFile()) {
            def json = new JsonSlurper().parse(meta)
            json.elements.each { e ->
                File f = new File(dir, e.outputFile as String)
                if (f.isFile())
                    apks.add(f)
            }
        }
        if (apks.isEmpty())
            apks = (dir.listFiles() ?: new File[0]).findAll { it.name.endsWith('.apk') } as List<File>
        if (apks.isEmpty())
            throw new GradleException('QODE: no APK in ' + dir)
        List<String> device = [adb.get()]
        if (!serial.getOrElse('').isEmpty())
            device.addAll(['-s', serial.get()])
        List<String> install = new ArrayList<String>(device)
        install.addAll([apks.size() > 1 ? 'install-multiple' : 'install', '-r', '-t', '--user', 'current'])
        install.addAll(apks.collect { it.absolutePath })
        run(install, 'adb install')
        println('QODE-DEPLOY installed ' + apks.collect { it.name }.join(', '))
        String c = component.getOrElse('')
        if (!c.isEmpty()) {
            List<String> start = new ArrayList<String>(device)
            start.addAll(['shell', 'am', 'start', '-S'])
            if (waitForDebugger.getOrElse(false))
                start.add('-D')
            start.addAll(['-n', c])
            // A Compose preview (ui-tooling's PreviewActivity). adb hands the words to the device's shell: quoted, so a
            // nested class's '$' stays.
            if (!composable.getOrElse('').isEmpty())
                start.addAll(['--es', 'composable', "'" + composable.get() + "'"])
            if (!provider.getOrElse('').isEmpty())
                start.addAll(['--es', 'parameterProviderClassName', "'" + provider.get() + "'"])
            run(start, 'am start')
            println('QODE-DEPLOY started ' + c)
        }
    }

    private static void run(List<String> cmd, String what) {
        Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start()
        String out = p.inputStream.getText('UTF-8')
        int code = p.waitFor()
        if (!out.trim().isEmpty())
            println(out.trim())
        if (code != 0 || out.contains('Failure [') || out.readLines().any { it.startsWith('Error:') })
            throw new GradleException('QODE: ' + what + ' failed (exit code ' + code + ')')
    }
}

def qodeProps = gradle.startParameter.projectProperties
def qodeModule = qodeProps['qode.deploy.module']
if (qodeModule) {
    gradle.allprojects { p ->
        if (p.path != qodeModule)
            return
        p.tasks.register('qodeDeploy', QodeDeployTask) { t ->
            t.group = 'install'
            t.description = 'Installs the app for the current user and starts it (QODE)'
            t.dependsOn(qodeProps['qode.deploy.task'])
            t.adb.set(qodeProps['qode.deploy.adb'] ?: 'adb')
            t.serial.set(qodeProps['qode.deploy.serial'] ?: '')
            t.apkDir.set(qodeProps['qode.deploy.apkDir'])
            t.component.set(qodeProps['qode.deploy.component'] ?: '')
            t.waitForDebugger.set(qodeProps['qode.deploy.debug'] == 'true')
            t.composable.set(qodeProps['qode.deploy.composable'] ?: '')
            t.provider.set(qodeProps['qode.deploy.provider'] ?: '')
        }
    }
}
)GROOVY";
} // namespace

AndroidRunner::AndroidRunner(QObject *parent)
    : QObject(parent)
{
}

AndroidRunner::~AndroidRunner()
{
    if (m_proc) {
        m_proc->disconnect(this);
        ProcessTree::kill(m_proc->processId());
        m_proc->waitForFinished(2000);
    }
}

QString AndroidRunner::deployInitScript()
{
    const QString dir = AppPaths::cache(QStringLiteral("android"));
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/qode-deploy.init.gradle");
    const QByteArray body(kDeployScript);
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

QStringList AndroidRunner::arguments(const Options &o)
{
    QStringList args{QStringLiteral("--console=plain")};
    if (o.live)
        args << QStringLiteral("--continuous");
    args << QStringLiteral("--init-script") << deployInitScript();
    for (const QString &s : o.initScripts)
        args << QStringLiteral("--init-script") << s;
    const QString pre = o.module == QLatin1String(":") ? QStringLiteral(":") : o.module + QLatin1Char(':');
    args << QStringLiteral("-Pqode.deploy.module=") + o.module
         << QStringLiteral("-Pqode.deploy.task=") + pre + AndroidProject::task(QStringLiteral("assemble"), o.variant)
         << QStringLiteral("-Pqode.deploy.apkDir=") + o.apkDir;
    if (!o.adb.isEmpty())
        args << QStringLiteral("-Pqode.deploy.adb=") + o.adb;
    if (!o.serial.isEmpty())
        args << QStringLiteral("-Pqode.deploy.serial=") + o.serial;
    if (!o.component.isEmpty())
        args << QStringLiteral("-Pqode.deploy.component=") + o.component;
    if (o.waitForDebugger)
        args << QStringLiteral("-Pqode.deploy.debug=true");
    if (!o.composable.isEmpty())
        args << QStringLiteral("-Pqode.deploy.composable=") + o.composable;
    if (!o.provider.isEmpty())
        args << QStringLiteral("-Pqode.deploy.provider=") + o.provider;
    args << pre + QStringLiteral("qodeDeploy");
    return args;
}

void AndroidRunner::start(const Options &options)
{
    stop();
    m_options = options;
    m_pending.clear();
    m_failed = false;
    auto *p = new QProcess(this);
    m_proc = p;
    p->setWorkingDirectory(options.root);
    p->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!options.serial.isEmpty())
        env.insert(QStringLiteral("ANDROID_SERIAL"), options.serial);
    p->setProcessEnvironment(env);
    QString program = Platform::wrapperFile(options.root, QStringLiteral("gradlew"));
    QStringList args = arguments(options);
    if (program.isEmpty() && Platform::wrapperNeedsExecBit(options.root, QStringLiteral("gradlew"))) {
        program = QStringLiteral("sh");
        args.prepend(options.root + QStringLiteral("/gradlew"));
    } else if (program.isEmpty()) {
        program = QStringLiteral("gradle");
    }
    connect(p, &QProcess::readyRead, this, [this, p] {
        const QByteArray chunk = p->readAll();
        emit output(Platform::decodeOutput(chunk));
        m_pending += chunk;
        int nl;
        while ((nl = m_pending.indexOf('\n')) >= 0) {
            const QString l = Platform::decodeOutput(m_pending.left(nl)).trimmed();
            m_pending.remove(0, nl + 1);
            onLine(l);
        }
    });
    connect(p, &QProcess::finished, this, [this, p] {
        if (p != m_proc)
            return;
        if (!m_pending.isEmpty())
            onLine(Platform::decodeOutput(std::exchange(m_pending, {})).trimmed());
        m_proc = nullptr;
        p->deleteLater();
        if (m_state == State::Building || m_state == State::Installing)
            emit buildFinished(true); // ended without a result line (stopped, or Gradle could not start)
        setState(State::Idle);
        emit finished();
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || p != m_proc)
            return;
        emit output(tr("Could not start Gradle (%1)\n").arg(p->errorString()));
        m_proc = nullptr;
        p->deleteLater();
        setState(State::Idle);
        emit finished();
    });
    Platform::setCommand(p, program, args);
    ProcessTree::track(p);
    setState(State::Building);
    emit buildStarted(false);
    p->start();
}

void AndroidRunner::stop()
{
    if (!m_proc)
        return;
    QProcess *p = m_proc;
    ProcessTree::stop(p);
    // Gradle's client ends at once on Ctrl+C / SIGTERM; kill what is left after a moment.
    QTimer::singleShot(3000, p, [p] {
        if (p->state() != QProcess::NotRunning)
            ProcessTree::kill(p->processId());
    });
}

void AndroidRunner::setState(State s)
{
    if (s == m_state)
        return;
    m_state = s;
    emit stateChanged();
}

void AndroidRunner::onLine(const QString &l)
{
    emit line(l);
    if (l.startsWith(QLatin1String("Change detected")) || l.contains(QLatin1String("executing build"))) {
        // live mode: a saved file starts the next build
        if (m_state != State::Building) {
            m_failed = false;
            setState(State::Building);
            emit buildStarted(true);
        }
    } else if (l.startsWith(QLatin1String("> Task ")) && l.contains(QLatin1String(":qodeDeploy"))) {
        setState(State::Installing);
    } else if (l.startsWith(QLatin1String("QODE-DEPLOY started"))) {
        emit appStarted();
    } else if (l.startsWith(QLatin1String("BUILD FAILED")) || l.startsWith(QLatin1String("FAILURE:"))) {
        if (!m_failed) {
            m_failed = true;
            emit buildFinished(true);
        }
        if (!m_options.live)
            setState(State::Idle);
    } else if (l.startsWith(QLatin1String("BUILD SUCCESSFUL"))) {
        // Done building: Gradle may end before "Waiting for changes" (its continuous build exits when it cannot watch
        // the files), which must not read as a build that ended without a result.
        setState(m_options.live ? State::Watching : State::Idle);
        emit buildFinished(false);
    } else if (l.startsWith(QLatin1String("Waiting for changes to input files"))) {
        setState(State::Watching);
    }
}
