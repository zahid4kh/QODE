#include "android/AndroidDevices.h"

#include "platform/Platform.h"

#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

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
}

void AndroidDevices::setAdb(const QString &adb)
{
    if (adb == m_adb)
        return;
    m_adb = adb;
    ++m_generation; // a listing of the previous adb is dropped
    m_running = false;
    m_listed = false;
    m_devices.clear();
    m_error = adb.isEmpty() ? tr("adb not found: install Platform-Tools in Project > Android SDK…") : QString();
    if (adb.isEmpty()) {
        const QList<std::function<void()>> waiting = std::exchange(m_waiting, {});
        for (const auto &f : waiting)
            f();
    }
    emit changed();
    if (m_timer->isActive())
        refresh();
}

void AndroidDevices::setActive(bool active)
{
    if (active == m_timer->isActive())
        return;
    if (active) {
        m_timer->start();
        refresh();
    } else {
        m_timer->stop();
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

void AndroidDevices::refresh()
{
    if (m_adb.isEmpty() || m_running)
        return;
    m_running = true;
    const int gen = m_generation;
    run(this, m_adb, {QStringLiteral("devices"), QStringLiteral("-l")}, [this, gen](int code, const QString &out) {
        if (gen != m_generation)
            return;
        m_running = false;
        onListed(code, out);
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
            if (!d.emulator || !d.online())
                continue;
            if (m_avds.contains(d.serial)) {
                d.avd = m_avds.value(d.serial);
                continue;
            }
            m_avds.insert(d.serial, QString()); // asked once
            const QString serial = d.serial;
            const int gen = m_generation;
            run(this, m_adb, {QStringLiteral("-s"), serial, QStringLiteral("emu"), QStringLiteral("avd"), QStringLiteral("name")},
                [this, serial, gen](int c, const QString &name) {
                    if (gen != m_generation || c != 0)
                        return;
                    const QString avd = name.section(QLatin1Char('\n'), 0, 0).trimmed();
                    if (avd.isEmpty() || avd == QLatin1String("OK") || avd.startsWith(QLatin1String("KO")))
                        return;
                    m_avds.insert(serial, avd);
                    for (Device &x : m_devices)
                        if (x.serial == serial)
                            x.avd = avd;
                    emit changed();
                });
        }
    }
    m_listed = true;
    bool same = before.size() == m_devices.size() && errorBefore == m_error;
    for (int i = 0; same && i < before.size(); ++i)
        same = before[i].serial == m_devices[i].serial && before[i].state == m_devices[i].state && before[i].avd == m_devices[i].avd;
    if (!same)
        emit changed();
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
