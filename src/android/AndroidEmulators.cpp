#include "android/AndroidEmulators.h"

#include "android/AndroidDevices.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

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

void AndroidEmulators::start(const QString &avd)
{
    if (m_emulator.isEmpty() || m_starting.contains(avd))
        return;
    const QString log = logFile(avd);
    QDir().mkpath(QFileInfo(log).absolutePath());
    QFile::remove(log); // both channels append to it: one file, in the order the emulator writes
    QProcess p;
    Platform::setCommand(&p, m_emulator, {QStringLiteral("-avd"), avd});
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
    if (m_starting.remove(avd) > 0)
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
