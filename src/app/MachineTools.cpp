#include "MachineTools.h"

#include "android/AndroidSdk.h"
#include "claudecode/ClaudeCodeCli.h"
#include "jvm/JdkScanner.h"
#include "platform/Platform.h"

#include <QDateTime>
#include <QDir>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

namespace {

constexpr qint64 kMinGapMs = 30000;

// PATH plus the per-user folders a desktop-launched QODE may not have on it (rustup, bun, pipx, Volta, nvm's newest
// Node), then Platform::extraBinDirs.
QStringList searchPath()
{
    QStringList path = qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    const QString home = QDir::homePath();
    QStringList extra = {home + QStringLiteral("/.local/bin"), home + QStringLiteral("/.cargo/bin"), home + QStringLiteral("/.bun/bin"),
                         home + QStringLiteral("/.volta/bin")};
    const QDir nvm(home + QStringLiteral("/.nvm/versions/node"));
    const QStringList nodes = nvm.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
    if (!nodes.isEmpty())
        extra << nvm.filePath(nodes.first() + QStringLiteral("/bin"));
    extra << Platform::extraBinDirs();
    for (const QString &dir : extra) {
        const QString native = QDir::toNativeSeparators(dir);
        if (!path.contains(native, Qt::CaseInsensitive) && QDir(dir).exists())
            path << native;
    }
    return path;
}

// The first line of `program args`, merged channels; empty when it did not run or took over 4 s.
QString firstLineOf(const QString &program, const QStringList &args)
{
    if (program.isEmpty())
        return {};
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    Platform::setCommand(&p, program, args);
    p.start();
    if (!p.waitForFinished(4000)) {
        Platform::killTree(&p);
        p.waitForFinished(1000);
        return {};
    }
    const QStringList lines = Platform::decodeOutput(p.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    return lines.isEmpty() ? QString() : lines.first().trimmed();
}

MachineTool versionTool(const QString &id, const QString &name, const QString &program, const QStringList &args = {QStringLiteral("--version")})
{
    MachineTool t{id, name, {}, false};
    if (program.isEmpty())
        return t;
    t.found = true;
    t.detail = MachineTools::versionIn(firstLineOf(program, args)); // "" when it printed none (rustup without a toolchain)
    return t;
}

// The newest platform under <sdk>/platforms: "android-36" → "API 36" (preview names such as android-Baklava are skipped).
QString newestApi(const QString &sdk)
{
    int best = 0;
    const QStringList dirs = QDir(sdk + QStringLiteral("/platforms")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    static const QRegularExpression re(QStringLiteral("^android-(\\d+)"));
    for (const QString &d : dirs) {
        const QRegularExpressionMatch m = re.match(d);
        if (m.hasMatch())
            best = qMax(best, m.captured(1).toInt());
    }
    return best > 0 ? QStringLiteral("API %1").arg(best) : QString();
}

} // namespace

MachineTools::MachineTools(QObject *parent)
    : QObject(parent)
{
}

MachineTools::~MachineTools()
{
    if (m_thread) {
        m_thread->wait(); // each tool run is capped at a few seconds
        delete m_thread;
    }
}

QString MachineTools::versionIn(const QString &output)
{
    static const QRegularExpression re(QStringLiteral("(\\d+(?:\\.\\d+)+)"));
    const QRegularExpressionMatch m = re.match(output);
    return m.hasMatch() ? m.captured(1) : QString();
}

QString MachineTools::firstDevice(const QString &listing, int *ready)
{
    QString first;
    int count = 0;
    const QStringList lines = listing.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QStringList parts = line.simplified().split(QLatin1Char(' '));
        if (parts.size() < 2 || parts.at(1) != QLatin1String("device"))
            continue;
        ++count;
        if (!first.isEmpty())
            continue;
        first = parts.first();
        for (const QString &p : parts)
            if (p.startsWith(QLatin1String("model:")))
                first = p.mid(6).replace(QLatin1Char('_'), QLatin1Char(' '));
    }
    if (ready)
        *ready = count;
    return first;
}

void MachineTools::refresh(bool force)
{
    if (m_thread || m_adb)
        return;
    if (!force && m_lastEnd > 0 && QDateTime::currentMSecsSinceEpoch() - m_lastEnd < kMinGapMs)
        return;
    m_threadDone = m_adbDone = false;
    m_device = MachineTool{QStringLiteral("device"), {}, {}, false};

    // Read here: these look at QODE's settings, which are not for other threads.
    const QString sdk = AndroidSdk::root();
    const QString claude = claudecode::executable();
    const QString git = Platform::gitExecutable();
    const QStringList path = searchPath();
    m_thread = QThread::create([this, sdk, claude, git, path] {
        QList<MachineTool> tools;
        const QList<JdkScanner::Jdk> jdks = JdkScanner::scan();
        JdkScanner::Jdk jdk = JdkScanner::defaultJdk(jdks);
        if (!jdk.isValid() && !jdks.isEmpty())
            jdk = jdks.first();
        tools << MachineTool{QStringLiteral("jdk"), QStringLiteral("JDK"), jdk.version, jdk.isValid()};
        const QString api = sdk.isEmpty() ? QString() : newestApi(sdk);
        tools << MachineTool{QStringLiteral("android"), QStringLiteral("Android SDK"), api, !sdk.isEmpty() && QDir(sdk).exists()};
        tools << versionTool(QStringLiteral("python"), QStringLiteral("Python"), Platform::pythonInterpreter());
        tools << versionTool(QStringLiteral("node"), QStringLiteral("Node"), QStandardPaths::findExecutable(QStringLiteral("node"), path));
        tools << versionTool(QStringLiteral("git"), QStringLiteral("git"), git);
        tools << versionTool(QStringLiteral("claude"), QStringLiteral("Claude Code"), claude);
        QString rust = QStandardPaths::findExecutable(QStringLiteral("rustc"), path);
        tools << versionTool(QStringLiteral("rust"), QStringLiteral("Rust"), rust);
        QMetaObject::invokeMethod(this, [this, tools] {
            m_tools = tools;
            m_threadDone = true;
            finish();
        }, Qt::QueuedConnection);
    });
    m_thread->start(QThread::LowPriority);
    askAdb();
}

// The adb server's host protocol: "<4 hex digits: length>host:devices-l", answered with OKAY, a 4-digit length and
// the `adb devices -l` lines. Nothing listens when no adb server runs; then there is no device chip.
void MachineTools::askAdb()
{
    m_adb = new QTcpSocket(this);
    auto *timer = new QTimer(m_adb);
    timer->setSingleShot(true);
    auto done = [this] {
        if (!m_adb)
            return;
        QTcpSocket *socket = m_adb;
        m_adb = nullptr; // abort() below emits disconnected again
        const QByteArray reply = socket->readAll();
        socket->abort();
        socket->deleteLater();
        if (reply.startsWith("OKAY") && reply.size() >= 8) {
            int ready = 0;
            const QString name = firstDevice(QString::fromUtf8(reply.mid(8)), &ready);
            if (!name.isEmpty()) {
                m_device.found = true;
                m_device.name = name;
                m_device.detail = ready > 1 ? tr("+%1 more").arg(ready - 1) : tr("connected");
            }
        }
        m_adbDone = true;
        finish();
    };
    connect(m_adb, &QTcpSocket::connected, this, [this] { m_adb->write("000ehost:devices-l"); });
    connect(m_adb, &QTcpSocket::disconnected, this, done);
    connect(m_adb, &QTcpSocket::errorOccurred, this, done);
    connect(timer, &QTimer::timeout, this, done);
    timer->start(1500);
    m_adb->connectToHost(QStringLiteral("127.0.0.1"), 5037);
}

void MachineTools::finish()
{
    if (!m_threadDone || !m_adbDone)
        return;
    if (m_thread) {
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }
    m_lastEnd = QDateTime::currentMSecsSinceEpoch();
    QList<MachineTool> tools = m_tools;
    if (m_device.found)
        tools.insert(2, m_device); // after the Android SDK
    emit ready(tools);
}
