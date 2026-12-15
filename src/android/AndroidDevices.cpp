#include "android/AndroidDevices.h"

#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QDateTime>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

#include <iterator>
#include <memory>
#include <utility>

QString AndroidDevices::Device::label() const
{
    QString name = !avd.isEmpty() ? avd : model;
    name.replace(QLatin1Char('_'), QLatin1Char(' '));
    return name.isEmpty() ? serial : name;
}

AndroidDevices::AndroidDevices(QObject *parent)
    : QObject(parent), m_timer(new QTimer(this))
{
    m_timer->setInterval(3000);
    connect(m_timer, &QTimer::timeout, this, &AndroidDevices::refresh);
    m_error = notFound(); // no adb until setAdb names one (setAdb("") then changes nothing)
}

QString AndroidDevices::notFound()
{
    return tr("adb not found: install Platform-Tools in Project > Android SDK…");
}

AndroidDevices::~AndroidDevices()
{
    stopTracking();
}

void AndroidDevices::startTracking()
{
    if (m_adb.isEmpty() || m_track || !m_timer->isActive())
        return;
    auto *p = new QProcess(this);
    m_track = p;
    p->setProcessChannelMode(QProcess::MergedChannels);
    // Each report is the whole list, length-prefixed; listing again with -l (model, product) is simpler than reading it.
    connect(p, &QProcess::readyRead, this, [this, p] {
        p->readAll();
        if (p != m_track)
            return;
        if (!m_tracking) {
            m_tracking = true;
            m_timer->setInterval(15000);
        }
        refresh();
    });
    auto ended = [this, p] {
        if (p != m_track)
            return;
        m_track = nullptr;
        p->deleteLater();
        m_tracking = false;
        m_timer->setInterval(3000);
        const int gen = m_generation;
        QTimer::singleShot(30000, this, [this, gen] {
            if (gen == m_generation)
                startTracking();
        });
    };
    connect(p, &QProcess::finished, this, ended);
    connect(p, &QProcess::errorOccurred, this, [ended](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            ended();
    });
    Platform::setCommand(p, m_adb, {QStringLiteral("track-devices")});
    ProcessTree::track(p);
    p->start();
}

void AndroidDevices::stopTracking()
{
    QProcess *p = std::exchange(m_track, nullptr);
    m_tracking = false;
    m_timer->setInterval(3000);
    if (!p)
        return;
    p->disconnect(this);
    p->kill();
    p->waitForFinished(500);
    p->deleteLater();
}

void AndroidDevices::setAdb(const QString &adb)
{
    if (adb == m_adb)
        return;
    m_adb = adb;
    ++m_generation; // a listing of the previous adb is dropped
    stopTracking();
    m_running = false;
    m_again = false;
    m_listed = false;
    m_devices.clear();
    m_boot.clear();
    m_error = adb.isEmpty() ? notFound() : QString();
    if (adb.isEmpty()) {
        const QList<std::function<void()>> waiting = std::exchange(m_waiting, {});
        for (const auto &f : waiting)
            f();
    }
    emit changed();
    bootChanged();
    if (m_timer->isActive()) {
        startTracking();
        refresh();
    }
}

void AndroidDevices::setActive(bool active)
{
    if (active == m_timer->isActive())
        return;
    if (active) {
        m_timer->start();
        startTracking();
        refresh();
    } else {
        m_timer->stop();
        stopTracking();
    }
}

void AndroidDevices::whenListed(const std::function<void()> &then)
{
    if (m_listed || m_adb.isEmpty()) {
        then();
        return;
    }
    m_waiting << then;
    refresh();
}

void AndroidDevices::whenBooted(const QString &serial, const std::function<void()> &then, int timeoutMs)
{
    const Device *d = find(serial);
    const bool starting = d && (d->online() ? m_boot.value(serial, -1) != 1 : d->emulator && d->state == QLatin1String("offline"));
    if (!starting) {
        then();
        return;
    }
    m_bootWaits << BootWait{serial, then, QDateTime::currentMSecsSinceEpoch() + timeoutMs};
    QTimer::singleShot(timeoutMs + 50, this, &AndroidDevices::bootChanged);
}

void AndroidDevices::bootChanged()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<std::function<void()>> ready;
    for (int i = m_bootWaits.size() - 1; i >= 0; --i) {
        const BootWait &w = m_bootWaits.at(i);
        // Offline for a moment while it starts (adbd restarts) is still starting: only gone, ready or too long ends it.
        const Device *d = find(w.serial);
        if (!d || (d->online() && m_boot.value(w.serial, -1) == 1) || now >= w.until) {
            ready.prepend(w.then);
            m_bootWaits.removeAt(i);
        }
    }
    for (const auto &f : ready)
        f();
}

void AndroidDevices::checkBoot(const QString &serial)
{
    if (!m_boot.contains(serial))
        m_boot.insert(serial, 0);
    const int gen = m_generation;
    run(this, m_adb, {QStringLiteral("-s"), serial, QStringLiteral("shell"), QStringLiteral("getprop"), QStringLiteral("sys.boot_completed")},
        [this, serial, gen](int code, const QString &out) {
            if (gen != m_generation || !m_boot.contains(serial))
                return; // another adb, or the device went away meanwhile
            const int state = code == 0 && out.trimmed() == QLatin1String("1") ? 1 : 2;
            const bool was = m_boot.value(serial) == 2;
            m_boot.insert(serial, state);
            if (state == 2)
                QTimer::singleShot(2000, this, [this, serial, gen] {
                    if (gen == m_generation && m_boot.value(serial, -1) == 2)
                        checkBoot(serial);
                });
            if (was != (state == 2)) {
                for (Device &d : m_devices)
                    if (d.serial == serial)
                        d.booting = state == 2;
                emit changed();
            }
            bootChanged();
        },
        5000);
}

void AndroidDevices::refresh()
{
    if (m_adb.isEmpty())
        return;
    if (m_running) {
        m_again = true; // a change came in while listing: list once more after
        return;
    }
    m_running = true;
    const int gen = m_generation;
    run(this, m_adb, {QStringLiteral("devices"), QStringLiteral("-l")}, [this, gen](int code, const QString &out) {
        if (gen != m_generation)
            return;
        m_running = false;
        onListed(code, out);
        if (std::exchange(m_again, false))
            refresh();
    });
}

void AndroidDevices::onListed(int code, const QString &out)
{
    const QList<Device> before = m_devices;
    const QString errorBefore = m_error;
    if (code != 0) {
        m_devices.clear();
        m_error = out.isEmpty() ? tr("adb did not answer") : out.section(QLatin1Char('\n'), -1).trimmed();
    } else {
        m_error.clear();
        m_devices = parse(out);
        for (Device &d : m_devices) {
            if (d.online()) {
                if (!m_boot.contains(d.serial)) {
                    m_boot.insert(d.serial, 0); // asked once it is listed (checkBoot)
                    const int gen = m_generation;
                    QTimer::singleShot(0, this, [this, serial = d.serial, gen] {
                        if (gen == m_generation && m_boot.contains(serial))
                            checkBoot(serial);
                    });
                }
                d.booting = m_boot.value(d.serial) == 2;
            }
            if (d.emulator)
                d.avd = m_avds.value(d.serial); // known from before: the name stays while it restarts (offline)
            if (!d.emulator || !d.online())
                continue;
            if (m_avds.contains(d.serial)) {
                d.avd = m_avds.value(d.serial);
                continue;
            }
            m_avds.insert(d.serial, QString()); // asking
            const QString serial = d.serial;
            const int gen = m_generation;
            run(this, m_adb, {QStringLiteral("-s"), serial, QStringLiteral("emu"), QStringLiteral("avd"), QStringLiteral("name")},
                [this, serial, gen](int c, const QString &name) {
                    if (gen != m_generation)
                        return;
                    const QString avd = c == 0 ? name.section(QLatin1Char('\n'), 0, 0).trimmed() : QString();
                    if (avd.isEmpty() || avd == QLatin1String("OK") || avd.startsWith(QLatin1String("KO"))) {
                        // Asked again at the next listing: without the name, a started emulator never counts as up
                        // (and its normal shutdown later read as "did not start").
                        if (m_avds.value(serial).isEmpty())
                            m_avds.remove(serial);
                        return;
                    }
                    m_avds.insert(serial, avd);
                    for (Device &x : m_devices)
                        if (x.serial == serial)
                            x.avd = avd;
                    emit changed();
                });
        }
    }
    // An emulator serial that is gone may come back as another AVD (emulator-5554 is the first free port).
    for (auto it = m_avds.begin(); it != m_avds.end();)
        it = code == 0 && !find(it.key()) ? m_avds.erase(it) : std::next(it);
    if (code != 0)
        m_boot.clear();
    else
        for (auto it = m_boot.begin(); it != m_boot.end();) {
            const Device *d = find(it.key());
            if (!d || !d->online())
                it = m_boot.erase(it); // asked again when it is back
            else
                ++it;
        }
    // The first listing is news even when it found nothing: the bar stops saying it asks adb.
    bool same = m_listed && before.size() == m_devices.size() && errorBefore == m_error;
    m_listed = true;
    for (int i = 0; same && i < before.size(); ++i)
        same = before[i].serial == m_devices[i].serial && before[i].state == m_devices[i].state && before[i].avd == m_devices[i].avd &&
               before[i].booting == m_devices[i].booting;
    if (!same)
        emit changed();
    bootChanged();
    const QList<std::function<void()>> waiting = std::exchange(m_waiting, {});
    for (const auto &f : waiting)
        f();
}

const AndroidDevices::Device *AndroidDevices::find(const QString &serial) const
{
    for (const Device &d : m_devices)
        if (d.serial == serial)
            return &d;
    return nullptr;
}

QList<AndroidDevices::Device> AndroidDevices::online() const
{
    QList<Device> out;
    for (const Device &d : m_devices)
        if (d.online())
            out << d;
    return out;
}

QByteArray AndroidDevices::screenshotPng(const QByteArray &output)
{
    const int at = output.indexOf(QByteArray("\x89PNG\r\n\x1a\n", 8));
    return at < 0 ? QByteArray() : output.mid(at);
}

AndroidDevices::Screen AndroidDevices::parseScreen(const QString &output)
{
    // topResumedActivity=ActivityRecord{8f2c1a u0 com.example.app/.MainActivity t12}
    // mResumedActivity: ActivityRecord{8f2c1a u0 com.example.app/.MainActivity t12}
    // mCurrentFocus=Window{4b1e0f u0 Application Error: com.example.app}
    static const QRegularExpression top(QStringLiteral("topResumedActivity=ActivityRecord\\{\\S+ u\\d+ (\\S+)"));
    static const QRegularExpression resumed(QStringLiteral("mResumedActivity: ActivityRecord\\{\\S+ u\\d+ (\\S+)"));
    static const QRegularExpression focus(QStringLiteral("mCurrentFocus=Window\\{\\S+ u\\d+ ([^}]+)\\}"));
    Screen s;
    QRegularExpressionMatch m = top.match(output);
    if (!m.hasMatch())
        m = resumed.match(output);
    if (m.hasMatch())
        s.activity = m.captured(1);
    m = focus.match(output);
    if (m.hasMatch())
        s.window = m.captured(1).trimmed();
    // The activity's own window ("pkg/pkg.Main" for "pkg/.Main") says nothing more.
    const QString pkg = s.activity.section(QLatin1Char('/'), 0, 0);
    QString cls = s.activity.section(QLatin1Char('/'), 1);
    if (cls.startsWith(QLatin1Char('.')))
        cls.prepend(pkg);
    if (!s.activity.isEmpty() && (s.window == s.activity || s.window == pkg + QLatin1Char('/') + cls))
        s.window.clear();
    return s;
}

QList<AndroidDevices::Device> AndroidDevices::parse(const QString &output)
{
    QList<Device> out;
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    static const QRegularExpression field(QStringLiteral("^(usb|product|model|device|transport_id|features):"));
    for (const QString &raw : output.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('*')) || line.startsWith(QLatin1String("List of devices")) || line.startsWith(QLatin1String("adb ")))
            continue;
        const QStringList tokens = line.split(ws, Qt::SkipEmptyParts);
        if (tokens.size() < 2)
            continue;
        Device d;
        d.serial = tokens.first();
        QStringList state;
        int i = 1;
        for (; i < tokens.size() && !field.match(tokens.at(i)).hasMatch(); ++i)
            state << tokens.at(i);
        d.detail = state.join(QLatin1Char(' '));
        d.state = d.detail.startsWith(QLatin1String("no permissions")) ? QStringLiteral("no permissions") : state.value(0);
        for (; i < tokens.size(); ++i) {
            const QString key = tokens.at(i).section(QLatin1Char(':'), 0, 0);
            const QString value = tokens.at(i).section(QLatin1Char(':'), 1);
            if (key == QLatin1String("model"))
                d.model = value;
            else if (key == QLatin1String("product"))
                d.product = value;
            else if (key == QLatin1String("device"))
                d.device = value;
        }
        d.emulator = d.serial.startsWith(QLatin1String("emulator-"));
        out << d;
    }
    return out;
}

void AndroidDevices::run(QObject *owner, const QString &adb, const QStringList &args, const std::function<void(int, const QString &)> &done,
                         int timeoutMs)
{
    auto *p = new QProcess(owner);
    p->setProcessChannelMode(QProcess::MergedChannels);
    auto finished = std::make_shared<bool>(false);
    const QPointer<QObject> guard(owner); // cleared once the owner's destruction begins (its children's go after)
    auto finish = [p, done, finished, guard](int code) {
        if (*finished || !guard)
            return;
        *finished = true;
        const QString out = Platform::decodeOutput(p->readAll()).trimmed();
        p->deleteLater();
        done(code, out);
    };
    QObject::connect(p, &QProcess::finished, p, [p, finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit ? code : -1);
    });
    QObject::connect(p, &QProcess::errorOccurred, p, [p, finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            finish(-1);
    });
    auto *timer = new QTimer(p);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, p, [p, finish] {
        Platform::killTree(p);
        finish(-1);
    });
    timer->start(timeoutMs);
    Platform::setCommand(p, adb, args);
    p->start();
}
