#include "android/AndroidEmulators.h"

#include "android/AndroidDevices.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QPointer>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTimer>

#include <memory>

AndroidEmulators::AndroidEmulators(QObject *parent)
    : QObject(parent), m_watch(new QTimer(this))
{
    m_watch->setInterval(1000);
    connect(m_watch, &QTimer::timeout, this, &AndroidEmulators::watch);
    m_error = notInstalled(); // until setEmulator names one
}

QString AndroidEmulators::notInstalled()
{
    return tr("The Android Emulator is not installed: install it in Project > Android SDK…");
}

void AndroidEmulators::setEmulator(const QString &file)
{
    if (file == m_emulator)
        return;
    m_emulator = file;
    ++m_generation;
    m_running = false;
    m_listed = false;
    m_avds.clear();
    m_error = file.isEmpty() ? notInstalled() : QString();
    emit changed();
    // Listed now, not only when the device menu opens: the chat's android_status / android_run name AVDs too.
    refresh();
}

void AndroidEmulators::refresh()
{
    if (m_emulator.isEmpty() || m_running)
        return;
    m_running = true;
    const int gen = m_generation;
    AndroidDevices::run(this, m_emulator, {QStringLiteral("-list-avds")}, [this, gen](int code, const QString &out) {
        if (gen != m_generation)
            return;
        m_running = false;
        m_listed = true;
        const QStringList avds = code == 0 ? parseList(out) : QStringList();
        const QString error = code == 0 ? QString() : (out.isEmpty() ? tr("The emulator did not answer") : out.section(QLatin1Char('\n'), -1).trimmed());
        if (avds == m_avds && error == m_error)
            return;
        m_avds = avds;
        m_error = error;
        emit changed();
    });
}

QString AndroidEmulators::logFile(const QString &avd)
{
    QString name = avd;
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
    return AppPaths::cache(QStringLiteral("android/emulator-%1.log").arg(name));
}

void AndroidEmulators::start(const QString &avd, const QStringList &extra)
{
    if (m_emulator.isEmpty() || m_starting.contains(avd))
        return;
    const QString log = logFile(avd);
    QDir().mkpath(QFileInfo(log).absolutePath());
    QFile::remove(log); // both channels append to it: one file, in the order the emulator writes
    QProcess p;
    Platform::setCommand(&p, m_emulator, QStringList{QStringLiteral("-avd"), avd} + extra);
    Platform::setNoConsole(&p); // Windows: no console window next to the emulator's own
    p.setStandardOutputFile(log, QIODevice::Append);
    p.setStandardErrorFile(log, QIODevice::Append);
    p.setWorkingDirectory(QFileInfo(m_emulator).absolutePath());
    qint64 pid = 0;
    if (!p.startDetached(&pid)) {
        emit failed(avd, tr("could not start %1: %2").arg(QDir::toNativeSeparators(m_emulator), p.errorString()));
        return;
    }
    m_starting.insert(avd, Start{pid, QDateTime::currentMSecsSinceEpoch()});
    m_watch->start();
    emit changed();
}

void AndroidEmulators::appeared(const QString &avd)
{
    if (m_starting.remove(avd))
        emit changed();
}

void AndroidEmulators::watch()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QStringList ended, gaveUp;
    for (auto it = m_starting.cbegin(); it != m_starting.cend(); ++it) {
        if (!Platform::processAlive(it.value().pid))
            ended << it.key();
        else if (now - it.value().since > 5 * 60 * 1000)
            gaveUp << it.key(); // still running but never listed by adb: no longer shown as starting
    }
    for (const QString &avd : std::as_const(gaveUp))
        m_starting.remove(avd);
    for (const QString &avd : std::as_const(ended)) {
        m_starting.remove(avd);
        QFile f(logFile(avd));
        QString line;
        if (f.open(QIODevice::ReadOnly))
            line = failureLine(Platform::decodeOutput(f.readAll()));
        emit failed(avd, line.isEmpty() ? tr("the emulator ended") : line);
    }
    if (m_starting.isEmpty())
        m_watch->stop();
    if (!ended.isEmpty() || !gaveUp.isEmpty())
        emit changed();
}

QStringList AndroidEmulators::parseList(const QString &output)
{
    QStringList out;
    static const QRegularExpression name(QStringLiteral("^[A-Za-z0-9._-]+$"));
    for (const QString &raw : output.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (name.match(line).hasMatch())
            out << line;
    }
    return out;
}

QString AndroidEmulators::failureLine(const QString &log)
{
    // "ERROR   | x86_64 emulation currently requires hardware acceleration!", "PANIC: Unknown AVD name [x]",
    // "emulator: ERROR: …" (older emulators), "FATAL | …". A PANIC / FATAL line, else the last ERROR line: every start
    // also prints "ERROR | Setting read-only feature 'GLAsyncSwap' to '0'", which is not why it ended.
    static const QRegularExpression re(QStringLiteral(R"(^(?:emulator:\s*)?(PANIC|FATAL|ERROR)\s*[|:]\s*(.+)$)"));
    QString error, fatal;
    for (const QString &raw : log.split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch m = re.match(raw.trimmed());
        if (!m.hasMatch())
            continue;
        const QString text = m.captured(2).trimmed();
        if (m.captured(1) != QLatin1String("ERROR")) {
            if (fatal.isEmpty())
                fatal = text;
        } else if (!text.startsWith(QLatin1String("Setting read-only feature"))) {
            error = text;
        }
    }
    QString line = !fatal.isEmpty() ? fatal : error;
    if (line.contains(QLatin1String("requires hardware acceleration"))) {
        // The next line says why ("CPU acceleration status: This user doesn't have permissions to use KVM (/dev/kvm)."),
        // then what to do on this OS.
        static const QRegularExpression status(QStringLiteral(R"(CPU acceleration status:\s*(.+))"), QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch s = status.match(log);
        if (s.hasMatch())
            line += QLatin1Char(' ') + s.captured(1).trimmed();
        const QString hint = Platform::emulatorAccelerationHint();
        if (!hint.isEmpty())
            line += QLatin1Char(' ') + hint;
    }
    return line;
}

// --- AVDs on disk ---

QString AndroidEmulators::avdHome()
{
    const QString avdHome = qEnvironmentVariable("ANDROID_AVD_HOME");
    if (!avdHome.isEmpty())
        return QDir::cleanPath(avdHome);
    const QString user = qEnvironmentVariable("ANDROID_USER_HOME");
    if (!user.isEmpty())
        return QDir::cleanPath(user + QStringLiteral("/avd"));
    const QString sdkHome = qEnvironmentVariable("ANDROID_SDK_HOME"); // deprecated, still read by the emulator
    if (!sdkHome.isEmpty())
        return QDir::cleanPath(sdkHome + QStringLiteral("/.android/avd"));
    return QDir::homePath() + QStringLiteral("/.android/avd");
}

namespace {
// key=value lines (the AVD's .ini files); later keys win.
QHash<QString, QString> readIni(const QString &file)
{
    QHash<QString, QString> out;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    for (const QString &raw : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
        const int eq = raw.indexOf(QLatin1Char('='));
        if (eq > 0)
            out.insert(raw.left(eq).trimmed(), raw.mid(eq + 1).trimmed());
    }
    return out;
}
} // namespace

AndroidEmulators::Avd AndroidEmulators::details(const QString &name)
{
    Avd a;
    a.name = name;
    const QString home = avdHome();
    const QHash<QString, QString> top = readIni(home + QLatin1Char('/') + name + QStringLiteral(".ini"));
    QString folder = top.value(QStringLiteral("path"));
    if (folder.isEmpty() || !QFileInfo(folder).isDir())
        folder = home + QLatin1Char('/') + name + QStringLiteral(".avd");
    if (!QFileInfo(folder).isDir())
        return a;
    a.folder = folder;
    const QHash<QString, QString> c = readIni(folder + QStringLiteral("/config.ini"));
    a.device = c.value(QStringLiteral("hw.device.name"));
    if (a.device.startsWith(QLatin1String("pixel"))) // "pixel_9_pro" → "Pixel 9 pro" reads better than the id
        a.device = QStringLiteral("Pixel") + a.device.mid(5).replace(QLatin1Char('_'), QLatin1Char(' '));
    // image.sysdir.1=system-images/android-36/google_apis_playstore/x86_64/
    const QStringList dir = c.value(QStringLiteral("image.sysdir.1")).split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts);
    if (dir.size() == 4 && dir.first() == QLatin1String("system-images")) {
        a.image = dir.join(QLatin1Char(';'));
        static const QRegularExpression api(QStringLiteral("^android-(\\d+)"));
        const QRegularExpressionMatch m = api.match(dir.at(1));
        if (m.hasMatch())
            a.api = m.captured(1).toInt();
    }
    // hw.ramSize: "2048", "2048M" or "2G" (avdmanager copies the device profile's)
    const QString ram = c.value(QStringLiteral("hw.ramSize")).trimmed().toUpper();
    a.ramMb = ram.endsWith(QLatin1Char('G')) ? ram.chopped(1).toInt() * 1024 : QString(ram).remove(QLatin1Char('M')).toInt();
    a.storage = c.value(QStringLiteral("disk.dataPartition.size"));
    return a;
}

bool AndroidEmulators::setConfig(const QString &avdFolder, const QList<QPair<QString, QString>> &values)
{
    const QString file = avdFolder + QStringLiteral("/config.ini");
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly))
        return false;
    QStringList lines = QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'));
    in.close();
    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    for (const auto &[key, value] : values) {
        bool found = false;
        for (QString &l : lines) {
            if (l.section(QLatin1Char('='), 0, 0).trimmed() == key) {
                l = key + QLatin1Char('=') + value;
                found = true;
            }
        }
        if (!found)
            lines << key + QLatin1Char('=') + value;
    }
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return out.write((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8()) >= 0;
}

QList<QPair<QString, QString>> AndroidEmulators::parseDevices(const QString &output)
{
    // id: 53 or "pixel_9"
    //     Name: Pixel 9
    //     OEM : Google
    QList<QPair<QString, QString>> out;
    static const QRegularExpression idRe(QStringLiteral(R"re(^id:\s*\d+\s+or\s+"([^"]+)")re"));
    QString id, name, oem;
    auto flush = [&] {
        if (!id.isEmpty())
            out.append({id, oem.isEmpty() || name.isEmpty() ? (name.isEmpty() ? id : name) : QStringLiteral("%1 (%2)").arg(name, oem)});
        id.clear();
        name.clear();
        oem.clear();
    };
    for (const QString &raw : output.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        const QRegularExpressionMatch m = idRe.match(line);
        if (m.hasMatch()) {
            flush();
            id = m.captured(1);
        } else if (!id.isEmpty() && line.startsWith(QLatin1String("Name"))) {
            name = line.section(QLatin1Char(':'), 1).trimmed();
        } else if (!id.isEmpty() && line.startsWith(QLatin1String("OEM"))) {
            oem = line.section(QLatin1Char(':'), 1).trimmed();
        }
    }
    flush();
    return out;
}

QString AndroidEmulators::imageFor(int api)
{
    const QString cpu = QSysInfo::currentCpuArchitecture();
    const QString abi = cpu.startsWith(QLatin1String("arm")) ? QStringLiteral("arm64-v8a") : QStringLiteral("x86_64");
    return QStringLiteral("system-images;android-%1;google_apis;%2").arg(api).arg(abi);
}

void AndroidEmulators::runAvdManager(QObject *owner, const QString &avdmanager, const QString &javaHome, const QStringList &args,
                                     const std::function<void(int, const QString &)> &done)
{
    auto *p = new QProcess(owner);
    p->setProcessChannelMode(QProcess::MergedChannels);
    if (!javaHome.isEmpty()) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("JAVA_HOME"), QDir::toNativeSeparators(javaHome));
        p->setProcessEnvironment(env);
    }
    auto finished = std::make_shared<bool>(false);
    const QPointer<QObject> guard(owner);
    auto finish = [p, done, finished, guard](int code) {
        if (*finished || !guard)
            return;
        *finished = true;
        const QString out = Platform::decodeOutput(p->readAll()).trimmed();
        p->deleteLater();
        done(code, out);
    };
    QObject::connect(p, &QProcess::finished, p, [finish](int code, QProcess::ExitStatus status) { finish(status == QProcess::NormalExit ? code : -1); });
    QObject::connect(p, &QProcess::errorOccurred, p, [finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            finish(-1);
    });
    QObject::connect(p, &QProcess::started, p, [p] {
        p->write("no\n"); // "Do you wish to create a custom hardware profile? [no]"
        p->closeWriteChannel();
    });
    auto *timer = new QTimer(p);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, p, [p, finish] {
        Platform::killTree(p);
        finish(-1);
    });
    timer->start(120000);
    Platform::setCommand(p, avdmanager, args);
    p->start();
}
