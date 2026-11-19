#include "android/AndroidAppDebug.h"

#include "android/AndroidDevices.h"
#include "platform/Platform.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

AndroidAppDebug::AndroidAppDebug(QObject *parent)
    : QObject(parent), m_timer(new QTimer(this)), m_clock(new QElapsedTimer)
{
    m_timer->setInterval(700);
    connect(m_timer, &QTimer::timeout, this, &AndroidAppDebug::poll);
}

AndroidAppDebug::~AndroidAppDebug()
{
    delete m_clock;
    if (m_forwarded) { // QODE is closing during a session: the forward must not outlive it
        QProcess p;
        Platform::setCommand(&p, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("forward"), QStringLiteral("--remove"), QStringLiteral("tcp:%1").arg(m_port)});
        Platform::setNoConsole(&p); // Windows: no console flashing up while QODE closes
        p.startDetached();
    }
}

void AndroidAppDebug::begin(const QString &adb, const QString &serial, const QString &appId, int port, const std::function<void()> &prepared,
                            int waitMs)
{
    cancel();
    m_adb = adb;
    m_serial = serial;
    m_appId = appId;
    m_port = port;
    m_waitMs = waitMs;
    m_active = true;
    m_usePs = false;
    const int gen = ++m_generation;
    AndroidDevices::run(this, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("am"), QStringLiteral("force-stop"), m_appId},
                        [this, gen, prepared](int, const QString &) {
                            if (gen != m_generation)
                                return;
                            m_clock->start();
                            m_timer->start();
                            prepared();
                        });
}

void AndroidAppDebug::cancel()
{
    ++m_generation;
    m_timer->stop();
    m_polling = false;
    m_active = false;
    removeForward();
}

void AndroidAppDebug::removeForward()
{
    if (!m_forwarded)
        return;
    m_forwarded = false;
    // Owned by the parent (the window): the forward goes even when this object is being destroyed.
    AndroidDevices::run(parent() ? parent() : this, m_adb,
                        {QStringLiteral("-s"), m_serial, QStringLiteral("forward"), QStringLiteral("--remove"), QStringLiteral("tcp:%1").arg(m_port)},
                        [](int, const QString &) {});
}

void AndroidAppDebug::poll()
{
    if (!m_active || m_polling)
        return;
    if (m_clock->elapsed() > m_waitMs) {
        cancel();
        emit failed(tr("The app's process did not appear on the device."));
        return;
    }
    m_polling = true;
    const int gen = m_generation;
    const QStringList args = m_usePs ? QStringList{QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("ps")}
                                     : QStringList{QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("pidof"), m_appId};
    AndroidDevices::run(this, m_adb, args, [this, gen](int code, const QString &out) {
        if (gen != m_generation)
            return;
        m_polling = false;
        if (!m_usePs && out.contains(QLatin1String("not found"))) {
            m_usePs = true; // Android 6 and older have no pidof
            return;
        }
        if (code != 0 && out.contains(QLatin1String("device"))) // "device 'X' not found", "device offline"
            return;
        const int pid = m_usePs ? pidFromPs(out, m_appId) : pidFromPidof(out);
        if (pid <= 0)
            return;
        m_timer->stop();
        AndroidDevices::run(this, m_adb,
                            {QStringLiteral("-s"), m_serial, QStringLiteral("forward"), QStringLiteral("tcp:%1").arg(m_port), QStringLiteral("jdwp:%1").arg(pid)},
                            [this, gen, pid](int c, const QString &why) {
                                if (gen != m_generation)
                                    return;
                                if (c != 0) {
                                    cancel();
                                    emit failed(tr("adb could not forward the app's debug port: %1").arg(why));
                                    return;
                                }
                                m_forwarded = true;
                                emit forwarded(pid);
                            });
    });
}

int AndroidAppDebug::pidFromPidof(const QString &output)
{
    static const QRegularExpression first(QStringLiteral("^\\s*(\\d+)"));
    const QRegularExpressionMatch m = first.match(output);
    return m.hasMatch() ? m.captured(1).toInt() : 0;
}

int AndroidAppDebug::pidFromPs(const QString &output, const QString &appId)
{
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QStringList cols = line.trimmed().split(ws, Qt::SkipEmptyParts);
        if (cols.size() >= 3 && cols.last() == appId)
            return cols.at(1).toInt(); // USER PID PPID … NAME
    }
    return 0;
}
