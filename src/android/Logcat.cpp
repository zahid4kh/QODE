#include "android/Logcat.h"

#include "android/AndroidDevices.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QDateTime>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

#include <utility>

Logcat::Logcat(QObject *parent)
    : QObject(parent), m_retry(new QTimer(this)), m_batch(new QTimer(this))
{
    m_retry->setSingleShot(true);
    m_retry->setInterval(3000);
    connect(m_retry, &QTimer::timeout, this, &Logcat::launch);
    m_batch->setSingleShot(true);
    m_batch->setInterval(100); // a busy device logs hundreds of lines a second: the view gets them ten times a second
    connect(m_batch, &QTimer::timeout, this, &Logcat::flush);
}

Logcat::~Logcat()
{
    if (m_proc) {
        m_proc->disconnect(this);
        m_proc->kill();
        m_proc->waitForFinished(1000);
    }
}

void Logcat::setDevice(const QString &adb, const QString &serial)
{
    if (adb == m_adb && serial == m_serial)
        return;
    m_adb = adb;
    m_serial = serial;
    m_sdk = 0;
    m_asking = false;
    m_lastStamp.clear();
    m_listing = false;
    ++m_generation;
    m_retry->stop();
    if (m_proc) {
        QProcess *p = std::exchange(m_proc, nullptr);
        p->disconnect(this);
        p->kill();
        p->deleteLater();
        emit stateChanged();
    }
    launch();
}

void Logcat::clearOnDevice()
{
    if (m_serial.isEmpty())
        return;
    AndroidDevices::run(this, m_adb, {QStringLiteral("-s"), m_serial, QStringLiteral("logcat"), QStringLiteral("-c")}, [](int, const QString &) {});
}

void Logcat::listProcesses()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_serial.isEmpty() || m_sdk <= 0 || m_listing)
        return;
    if (now - m_listedAt < 5000) { // listed a moment ago: once more when the 5 s are up
        const int gen = m_generation;
        if (!m_listLater) {
            m_listLater = true;
            QTimer::singleShot(int(5000 - (now - m_listedAt)), this, [this, gen] {
                m_listLater = false;
                if (gen == m_generation)
                    listProcesses();
            });
        }
        return;
    }
    m_listing = true;
    m_listedAt = now;
    const int gen = m_generation;
    const bool pidFirst = m_sdk >= 26; // toybox ps (Android 8): -A -o; older: the toolbox ps lists all with fixed columns
    QStringList args = {QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("ps")};
    if (pidFirst)
        args << QStringLiteral("-A") << QStringLiteral("-o") << QStringLiteral("PID,NAME");
    AndroidDevices::run(this, m_adb, args, [this, gen, pidFirst](int code, const QString &out) {
        if (gen != m_generation)
            return;
        m_listing = false;
        if (code == 0)
            emit processesListed(parseProcesses(out, pidFirst));
    });
}

QHash<int, QString> Logcat::parseProcesses(const QString &output, bool pidFirst)
{
    QHash<int, QString> out;
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QStringList cols = line.trimmed().split(ws, Qt::SkipEmptyParts);
        if (cols.size() < (pidFirst ? 2 : 3))
            continue;
        bool ok = false;
        const int pid = cols.at(pidFirst ? 0 : 1).toInt(&ok);
        if (ok && pid > 0)
            out.insert(pid, cols.last());
    }
    return out;
}

void Logcat::launch()
{
    if (m_adb.isEmpty() || m_serial.isEmpty() || m_proc || m_asking)
        return;
    // First the device's API level (`-v uid` came with Android 7: an older logcat refuses it and would end at once,
    // again and again) and its clock: replayed lines older than that are history (no crash notice for them).
    m_asking = true;
    const int gen = m_generation;
    AndroidDevices::run(this, m_adb,
                        {QStringLiteral("-s"), m_serial, QStringLiteral("shell"), QStringLiteral("getprop ro.build.version.sdk; date +%m-%d_%H:%M:%S")},
                        [this, gen](int code, const QString &out) {
                            if (gen != m_generation)
                                return;
                            m_asking = false;
                            const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                            const int sdk = code == 0 && !lines.isEmpty() ? lines.first().trimmed().toInt() : 0;
                            if (sdk <= 0) {
                                m_retry->start(); // the device is not ready
                                return;
                            }
                            m_sdk = sdk;
                            m_liveFrom = lines.size() > 1 ? lines.at(1).trimmed().replace(QLatin1Char('_'), QLatin1Char(' ')) : QString();
                            start();
                            m_listedAt = 0;
                            listProcesses();
                        });
}

void Logcat::start()
{
    if (m_proc)
        return;
    auto *p = new QProcess(this);
    m_proc = p;
    m_pending.clear();
    m_replaying = !m_lastStamp.isEmpty();
    p->setProcessChannelMode(QProcess::MergedChannels);
    connect(p, &QProcess::readyRead, this, [this, p] {
        m_pending += p->readAll();
        int nl;
        while ((nl = m_pending.indexOf('\n')) >= 0) {
            QString line = Platform::decodeOutput(m_pending.left(nl));
            m_pending.remove(0, nl + 1);
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);
            Entry e;
            if (!parse(line, &e)) {
                if (line.trimmed().isEmpty() || line.startsWith(QLatin1String("---------")))
                    continue;
                e.level = QLatin1Char(' ');
                e.message = line;
            } else {
                const QString stamp = e.date + QLatin1Char(' ') + e.time;
                if (!m_lastStamp.isEmpty() && stamp <= m_lastStamp && m_replaying)
                    continue; // started again: what the view already has
                m_replaying = false;
                m_lastStamp = stamp;
                e.history = !m_liveFrom.isEmpty() && stamp.left(14) < m_liveFrom;
            }
            m_queue << e;
        }
        if (!m_queue.isEmpty() && !m_batch->isActive())
            m_batch->start();
    });
    connect(p, &QProcess::finished, this, [this, p] {
        if (p != m_proc)
            return;
        m_proc = nullptr;
        p->deleteLater();
        flush();
        emit stateChanged();
        m_retry->start();
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || p != m_proc)
            return;
        m_proc = nullptr;
        p->deleteLater();
        emit stateChanged();
        m_retry->start();
    });
    QStringList args = {QStringLiteral("-s"), m_serial, QStringLiteral("logcat"), QStringLiteral("-v"), QStringLiteral("threadtime")};
    if (m_sdk >= 24)
        args << QStringLiteral("-v") << QStringLiteral("uid");
    // The last 5000 lines: a busy emulator logs hundreds a minute, and the app's last crash should stay in reach.
    args << QStringLiteral("-T") << QStringLiteral("5000");
    Platform::setCommand(p, m_adb, args);
    ProcessTree::track(p);
    p->start();
    emit stateChanged();
}

void Logcat::flush()
{
    if (m_queue.isEmpty())
        return;
    emit entries(std::exchange(m_queue, {}));
}

bool Logcat::parse(const QString &line, Entry *e)
{
    // 11-17 17:40:01.123  1234  1250 I ActivityManager: Start proc …   (the tag is padded: "Tag     : message")
    // 11-17 17:40:01.123 10190  1234  1250 I MainActivity: …               (-v uid: the uid comes before the pid;
    //                                                                        older devices print it as "u0_a190")
    static const QRegularExpression re(
        QStringLiteral(R"(^(\d\d-\d\d)\s+(\d\d:\d\d:\d\d\.\d+)\s+(?:([A-Za-z0-9_]+)\s+)?(\d+)\s+(\d+)\s+([VDIWEFA])\s(.*?)\s*: (.*)$)"));
    static const QRegularExpression empty(
        QStringLiteral(R"(^(\d\d-\d\d)\s+(\d\d:\d\d:\d\d\.\d+)\s+(?:([A-Za-z0-9_]+)\s+)?(\d+)\s+(\d+)\s+([VDIWEFA])\s(.*?)\s*:?$)"));
    QRegularExpressionMatch m = re.match(line);
    if (!m.hasMatch())
        m = empty.match(line); // a message that is empty
    if (!m.hasMatch())
        return false;
    e->date = m.captured(1);
    e->time = m.captured(2);
    e->uid = m.captured(3);
    e->pid = m.captured(4).toInt();
    e->tid = m.captured(5).toInt();
    e->level = m.captured(6).at(0);
    e->tag = m.captured(7).trimmed();
    e->message = m.lastCapturedIndex() >= 8 ? m.captured(8) : QString();
    return true;
}

bool Logcat::continues(const Entry &prev, const Entry &next)
{
    return prev.level != QLatin1Char(' ') && next.level == prev.level && next.pid == prev.pid && next.tid == prev.tid && next.time == prev.time
           && next.date == prev.date && next.tag == prev.tag && next.uid == prev.uid;
}

bool Logcat::sameUid(const QString &column, qint64 uid)
{
    if (column.isEmpty() || uid < 0)
        return false;
    if (column.at(0).isDigit())
        return column.toLongLong() == uid;
    // "u<user>_a<app>": uid = user * 100000 + 10000 + app
    static const QRegularExpression named(QStringLiteral(R"(^u(\d+)_a(\d+)$)"));
    const QRegularExpressionMatch m = named.match(column);
    return m.hasMatch() && m.captured(1).toLongLong() * 100000 + 10000 + m.captured(2).toLongLong() == uid;
}

qint64 Logcat::uidFromPackageList(const QString &output, const QString &appId)
{
    static const QRegularExpression re(QStringLiteral(R"(^package:(\S+)\s+uid:(\d+))"));
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch m = re.match(line.trimmed());
        if (m.hasMatch() && m.captured(1) == appId)
            return m.captured(2).toLongLong();
    }
    return -1;
}

int Logcat::startedProcess(const Entry &e, QString *process)
{
    if (e.tag != QLatin1String("ActivityManager") || !e.message.contains(QLatin1String("Start proc ")))
        return 0;
    static const QRegularExpression re(QStringLiteral(R"(Start proc (\d+):([^/\s]+))"));
    const QRegularExpressionMatch m = re.match(e.message);
    if (!m.hasMatch())
        return 0;
    if (process)
        *process = m.captured(2);
    return m.captured(1).toInt();
}
