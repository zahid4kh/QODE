#include "android/Logcat.h"

#include "android/AndroidDevices.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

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

void Logcat::launch()
{
    if (m_adb.isEmpty() || m_serial.isEmpty() || m_proc)
        return;
    auto *p = new QProcess(this);
    m_proc = p;
    m_pending.clear();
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
    Platform::setCommand(p, m_adb,
                         {QStringLiteral("-s"), m_serial, QStringLiteral("logcat"), QStringLiteral("-v"), QStringLiteral("threadtime"), QStringLiteral("-T"),
                          QStringLiteral("500")});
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
    static const QRegularExpression re(QStringLiteral(R"(^(\d\d-\d\d)\s+(\d\d:\d\d:\d\d\.\d+)\s+(\d+)\s+(\d+)\s+([VDIWEFA])\s(.*?)\s*: (.*)$)"));
    static const QRegularExpression empty(QStringLiteral(R"(^(\d\d-\d\d)\s+(\d\d:\d\d:\d\d\.\d+)\s+(\d+)\s+(\d+)\s+([VDIWEFA])\s(.*?)\s*:?$)"));
    QRegularExpressionMatch m = re.match(line);
    if (!m.hasMatch())
        m = empty.match(line); // a message that is empty
    if (!m.hasMatch())
        return false;
    e->date = m.captured(1);
    e->time = m.captured(2);
    e->pid = m.captured(3).toInt();
    e->tid = m.captured(4).toInt();
    e->level = m.captured(5).at(0);
    e->tag = m.captured(6).trimmed();
    e->message = m.lastCapturedIndex() >= 7 ? m.captured(7) : QString();
    return true;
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
