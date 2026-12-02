#include "android/PreviewRenderer.h"

#include "android/LayoutlibSetup.h"
#include "jvm/JdkScanner.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>

#include <utility>

namespace {

constexpr int kIdleMs = 5 * 60 * 1000;     // the helper holds a few hundred MB: gone when nobody looks at previews
constexpr int kRenderTimeoutMs = 90 * 1000; // a first render loads the libraries; a composable that never returns ends here

QByteArray helperSource()
{
    QFile f(QStringLiteral(":/compose-preview/QodePreview.java"));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString classPath(const QStringList &parts)
{
    QStringList native;
    for (const QString &p : parts)
        native << QDir::toNativeSeparators(p);
    return native.join(QDir::listSeparator());
}

} // namespace

PreviewRenderer::PreviewRenderer(QObject *parent)
    : QObject(parent), m_idle(new QTimer(this)), m_watchdog(new QTimer(this))
{
    m_idle->setSingleShot(true);
    m_idle->setInterval(kIdleMs);
    connect(m_idle, &QTimer::timeout, this, &PreviewRenderer::stop);
    m_watchdog->setSingleShot(true);
    m_watchdog->setInterval(kRenderTimeoutMs);
    connect(m_watchdog, &QTimer::timeout, this, [this] {
        const Request r = m_current;
        stop(); // a render that does not end: the helper is restarted for the next one
        Result res;
        res.key = r.key;
        res.errors << Error{tr("The preview did not finish within %1 seconds (an endless loop or a blocking call in the composable?)")
                                .arg(kRenderTimeoutMs / 1000),
                            {}};
        emit rendered(res);
    });
}

PreviewRenderer::~PreviewRenderer()
{
    for (QProcess *p : {m_proc, m_javac})
        if (p) {
            p->disconnect(this);
            ProcessTree::kill(p->processId());
            p->waitForFinished(1000);
        }
}

QString PreviewRenderer::findJdk()
{
    for (const JdkScanner::Jdk &j : JdkScanner::scan())
        if (j.major >= 21 && !j.jre)
            return j.home;
    return {};
}

QString PreviewRenderer::helperDir() const
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    h.addData(helperSource());
    h.addData(LayoutlibSetup::version().toUtf8());
    return AppPaths::cache(QStringLiteral("compose-preview/helper-") + QString::fromLatin1(h.result().toHex().left(12)));
}

void PreviewRenderer::setProject(const QJsonObject &project)
{
    if (project == m_project)
        return;
    m_project = project;
    m_projectSent = false;
}

bool PreviewRenderer::isBusy() const
{
    return m_busy || !m_queue.isEmpty();
}

void PreviewRenderer::render(const Request &request)
{
    for (int i = 0; i < m_queue.size(); ++i)
        if (m_queue.at(i).key == request.key) {
            m_queue[i] = request;
            ensureStarted();
            return;
        }
    m_queue << request;
    ensureStarted();
}

void PreviewRenderer::cancelQueued()
{
    m_queue.clear();
}

void PreviewRenderer::stop()
{
    m_idle->stop();
    m_watchdog->stop();
    m_ready = false;
    m_busy = false;
    m_projectSent = false;
    for (QProcess *p : {std::exchange(m_proc, nullptr), std::exchange(m_javac, nullptr)})
        if (p) {
            p->disconnect(this);
            p->closeWriteChannel(); // the helper ends at the end of its input
            QTimer::singleShot(2000, p, [p] {
                if (p->state() != QProcess::NotRunning)
                    ProcessTree::kill(p->processId());
            });
            connect(p, &QProcess::finished, p, &QObject::deleteLater);
        }
    emit stateChanged(QString());
}

void PreviewRenderer::failAll(const QString &message)
{
    m_queue.clear();
    m_busy = false;
    emit stateChanged(QString());
    emit failed(message);
}

void PreviewRenderer::ensureStarted()
{
    m_idle->stop();
    if (m_proc) {
        if (m_ready)
            sendNext();
        return;
    }
    if (m_javac)
        return;
    if (!LayoutlibSetup::installed()) {
        failAll(tr("The rendering library is not installed"));
        return;
    }
    if (m_jdk.isEmpty() || !QFileInfo::exists(m_jdk))
        m_jdk = findJdk();
    if (m_jdk.isEmpty()) {
        failAll(tr("Rendering previews needs a JDK 21 or newer (layoutlib is built for Java 21): install one in Project > Project JDK…"));
        return;
    }
    if (QFileInfo::exists(helperDir() + QStringLiteral("/QodePreview.class")))
        launch();
    else
        compileHelper();
}

void PreviewRenderer::compileHelper()
{
    emit stateChanged(tr("Preparing the renderer…"));
    const QString dir = helperDir();
    const QString work = dir + QStringLiteral(".tmp");
    Platform::removeTree(work);
    QDir().mkpath(work);
    QFile src(work + QStringLiteral("/QodePreview.java"));
    if (!src.open(QIODevice::WriteOnly) || src.write(helperSource()) <= 0) {
        failAll(tr("Could not write the renderer's source to %1").arg(QDir::toNativeSeparators(work)));
        return;
    }
    src.close();
    auto *p = new QProcess(this);
    m_javac = p;
    p->setProcessChannelMode(QProcess::MergedChannels);
    const QString javac = m_jdk + QStringLiteral("/bin/javac") + Platform::exeSuffix();
    Platform::setCommand(p, javac,
                         {QStringLiteral("-nowarn"), QStringLiteral("-encoding"), QStringLiteral("UTF-8"), QStringLiteral("-d"),
                          QDir::toNativeSeparators(work), QStringLiteral("-cp"), classPath(LayoutlibSetup::classPath()),
                          QDir::toNativeSeparators(src.fileName())});
    Platform::setNoConsole(p);
    connect(p, &QProcess::finished, this, [this, p, dir, work](int code, QProcess::ExitStatus status) {
        p->deleteLater();
        if (p != m_javac)
            return;
        m_javac = nullptr;
        const QString out = Platform::decodeOutput(p->readAll());
        if (status != QProcess::NormalExit || code != 0 || !QFileInfo::exists(work + QStringLiteral("/QodePreview.class"))) {
            Platform::removeTree(work);
            failAll(tr("Could not compile the renderer with %1: %2").arg(QDir::toNativeSeparators(m_jdk), out.left(600).trimmed()));
            return;
        }
        // Older helpers (another QODE version) go.
        const QDir parent = QFileInfo(dir).dir();
        for (const QString &old : parent.entryList({QStringLiteral("helper-*")}, QDir::Dirs | QDir::NoDotAndDotDot))
            if (parent.filePath(old) != work)
                Platform::removeTree(parent.filePath(old));
        if (!QDir().rename(work, dir)) {
            failAll(tr("Could not set up the renderer in %1").arg(QDir::toNativeSeparators(dir)));
            return;
        }
        launch();
    });
    connect(p, &QProcess::errorOccurred, this, [this, p, javac](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || p != m_javac)
            return;
        m_javac = nullptr;
        p->deleteLater();
        failAll(tr("Could not run %1").arg(QDir::toNativeSeparators(javac)));
    });
    p->start();
}

void PreviewRenderer::launch()
{
    emit stateChanged(tr("Starting the renderer…"));
    m_stdout.clear();
    m_stderr.clear();
    m_ready = false;
    m_projectSent = false;
    auto *p = new QProcess(this);
    m_proc = p;
    QStringList cp{helperDir()};
    cp << LayoutlibSetup::classPath();
    const QString java = m_jdk + QStringLiteral("/bin/java") + Platform::exeSuffix();
    Platform::setCommand(p, java,
                         {QStringLiteral("-Xmx768m"), QStringLiteral("-XX:+UseSerialGC"), QStringLiteral("-Djava.awt.headless=true"),
                          QStringLiteral("-Dfile.encoding=UTF-8"), QStringLiteral("-cp"), classPath(cp), QStringLiteral("QodePreview")});
    Platform::setNoConsole(p);
    connect(p, &QProcess::readyReadStandardOutput, this, [this, p] {
        if (p != m_proc)
            return;
        m_stdout += p->readAllStandardOutput();
        int nl;
        while ((nl = int(m_stdout.indexOf('\n'))) >= 0) {
            const QByteArray line = m_stdout.left(nl).trimmed();
            m_stdout.remove(0, nl + 1);
            onLine(line);
        }
    });
    connect(p, &QProcess::readyReadStandardError, this, [this, p] {
        if (p != m_proc)
            return;
        for (const QString &l : Platform::decodeOutput(p->readAllStandardError()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            m_stderr << l;
            if (m_stderr.size() > 200)
                m_stderr.removeFirst();
        }
    });
    connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus) {
        p->deleteLater();
        if (p != m_proc)
            return;
        m_proc = nullptr;
        m_watchdog->stop();
        const bool wasReady = m_ready;
        m_ready = false;
        QStringList tail = m_stderr.mid(qMax(0, int(m_stderr.size()) - 12));
        const QString why = tail.join(QLatin1Char('\n'));
        if (m_busy) {
            m_busy = false;
            Result res;
            res.key = m_current.key;
            res.errors << Error{tr("The renderer stopped (exit code %1) while drawing this preview.\n%2").arg(code).arg(why), {}};
            emit rendered(res);
        }
        if (!wasReady)
            failAll(tr("The renderer did not start (exit code %1).\n%2").arg(code).arg(why));
        else if (!m_queue.isEmpty())
            ensureStarted(); // the next preview gets a new helper
        else
            emit stateChanged(QString());
    });
    connect(p, &QProcess::errorOccurred, this, [this, p, java](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || p != m_proc)
            return;
        m_proc = nullptr;
        p->deleteLater();
        failAll(tr("Could not run %1").arg(QDir::toNativeSeparators(java)));
    });
    ProcessTree::track(p);
    p->start();
    send(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("init")},
                     {QStringLiteral("runtime"), QDir::toNativeSeparators(LayoutlibSetup::runtimeDir())},
                     {QStringLiteral("res"), QDir::toNativeSeparators(LayoutlibSetup::resourcesDir())}});
}

void PreviewRenderer::send(const QJsonObject &o)
{
    if (m_proc)
        m_proc->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
}

void PreviewRenderer::sendNext()
{
    if (!m_proc || !m_ready || m_busy)
        return;
    if (m_queue.isEmpty()) {
        emit stateChanged(QString());
        m_idle->start();
        return;
    }
    if (!m_projectSent) {
        QJsonObject p = m_project;
        p.insert(QStringLiteral("cmd"), QStringLiteral("project"));
        send(p);
        m_projectSent = true;
    }
    m_current = m_queue.takeFirst();
    m_busy = true;
    const ComposePreview::Config &c = m_current.config;
    QJsonObject o{{QStringLiteral("cmd"), QStringLiteral("render")},
                  {QStringLiteral("composable"), m_current.composable},
                  {QStringLiteral("provider"), m_current.provider},
                  {QStringLiteral("providerIndex"), m_current.providerIndex},
                  {QStringLiteral("out"), QDir::toNativeSeparators(m_current.out)},
                  {QStringLiteral("widthDp"), c.widthDp},
                  {QStringLiteral("heightDp"), c.heightDp},
                  {QStringLiteral("screenWidthDp"), c.screenWidthDp},
                  {QStringLiteral("screenHeightDp"), c.screenHeightDp},
                  {QStringLiteral("dpi"), c.dpi},
                  {QStringLiteral("fill"), c.fill},
                  {QStringLiteral("showBackground"), c.showBackground},
                  {QStringLiteral("background"), c.background},
                  {QStringLiteral("uiMode"), c.uiMode},
                  {QStringLiteral("fontScale"), c.fontScale},
                  {QStringLiteral("locale"), c.locale}};
    emit stateChanged(tr("Rendering…"));
    m_watchdog->start();
    send(o);
}

void PreviewRenderer::onLine(const QByteArray &line)
{
    static const QByteArray prefix("QODE-PREVIEW ");
    if (!line.startsWith(prefix)) {
        m_stderr << Platform::decodeOutput(line);
        return;
    }
    const QJsonObject o = QJsonDocument::fromJson(line.mid(prefix.size())).object();
    const QString type = o.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("ready")) {
        m_ready = true;
        sendNext();
        return;
    }
    if (type == QLatin1String("error")) { // the helper could not do a command (init: layoutlib did not start)
        const QString msg = o.value(QStringLiteral("message")).toString();
        if (!m_ready) {
            stop();
            failAll(tr("The renderer could not start layoutlib: %1").arg(msg));
        } else if (m_busy) {
            m_busy = false;
            m_watchdog->stop();
            Result res;
            res.key = m_current.key;
            res.errors << Error{msg, {}};
            emit rendered(res);
            sendNext();
        }
        return;
    }
    if (type != QLatin1String("rendered") || !m_busy)
        return;
    m_busy = false;
    m_watchdog->stop();
    Result res;
    res.key = m_current.key;
    res.ok = o.value(QStringLiteral("ok")).toBool();
    res.image = o.value(QStringLiteral("out")).toString();
    res.size = QSize(o.value(QStringLiteral("width")).toInt(), o.value(QStringLiteral("height")).toInt());
    res.count = qMax(1, o.value(QStringLiteral("count")).toInt(1));
    res.ms = o.value(QStringLiteral("ms")).toInt();
    for (const QJsonValue &v : o.value(QStringLiteral("views")).toArray()) {
        const QJsonObject x = v.toObject();
        const int l = x.value(QStringLiteral("l")).toInt(), t = x.value(QStringLiteral("t")).toInt();
        res.views << View{QRect(QPoint(l, t), QPoint(x.value(QStringLiteral("r")).toInt() - 1, x.value(QStringLiteral("b")).toInt() - 1)),
                          x.value(QStringLiteral("file")).toString(), x.value(QStringLiteral("line")).toInt(), x.value(QStringLiteral("depth")).toInt()};
    }
    for (const QJsonValue &v : o.value(QStringLiteral("errors")).toArray()) {
        const QJsonObject x = v.toObject();
        Error e;
        e.message = x.value(QStringLiteral("message")).toString();
        for (const QJsonValue &f : x.value(QStringLiteral("frames")).toArray()) {
            const QJsonObject fo = f.toObject();
            e.frames << Frame{fo.value(QStringLiteral("class")).toString(), fo.value(QStringLiteral("method")).toString(),
                              fo.value(QStringLiteral("file")).toString(), fo.value(QStringLiteral("line")).toInt()};
        }
        res.errors << e;
    }
    emit rendered(res);
    sendNext();
}
