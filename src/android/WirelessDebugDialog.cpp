#include "android/WirelessDebugDialog.h"

#include "android/AndroidDevices.h"
#include "android/QrCode.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {
const QString kPairing = QStringLiteral("_adb-tls-pairing._tcp");
const QString kConnect = QStringLiteral("_adb-tls-connect._tcp");

QString randomText(int length, const char *alphabet)
{
    const int n = int(qstrlen(alphabet));
    QString s;
    for (int i = 0; i < length; ++i)
        s += QLatin1Char(alphabet[QRandomGenerator::system()->bounded(n)]);
    return s;
}

// The QR code as a picture: dark modules on white with a quiet zone of four modules, as scanners need whatever the theme.
QPixmap qrPixmap(const QString &text, int side, qreal dpr)
{
    const QrCode qr = QrCode::encode(text.toUtf8());
    QPixmap pm(QSize(side, side) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::white);
    if (qr.size() == 0)
        return pm;
    const int modules = qr.size() + 8;
    const qreal cell = qreal(side) / modules;
    QPainter p(&pm);
    for (int y = 0; y < qr.size(); ++y)
        for (int x = 0; x < qr.size(); ++x)
            if (qr.dark(x, y))
                p.fillRect(QRectF((x + 4) * cell, (y + 4) * cell, cell + 0.02, cell + 0.02), Qt::black);
    return pm;
}

QLabel *note(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    return l;
}
} // namespace

QList<WirelessDebugDialog::Service> WirelessDebugDialog::parseServices(const QString &output)
{
    // "List of discovered mdns services" then "<name>\t<type>\t<address>" lines (some versions use spaces).
    QList<Service> out;
    static const QRegularExpression re(QStringLiteral(R"re(^(\S+)\s+(_adb[\w-]*\._tcp)\.?\s+(\S+:\d+)\s*$)re"));
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch m = re.match(line.trimmed());
        if (m.hasMatch())
            out << Service{m.captured(1), m.captured(2), m.captured(3)};
    }
    return out;
}

QString WirelessDebugDialog::pairingString(const QString &name, const QString &password)
{
    return QStringLiteral("WIFI:T:ADB;S:%1;P:%2;;").arg(name, password);
}

WirelessDebugDialog::WirelessDebugDialog(const QString &adb, QWidget *parent)
    : QDialog(parent), m_adb(adb), m_poll(new QTimer(this))
{
    setWindowTitle(tr("Pair Devices Using Wi-Fi"));
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    const QString muted = QStringLiteral("color: %1;").arg(t.textMuted.name());
    setMinimumWidth(660); // the instructions beside the QR code on lines of a readable length
    auto *layout = new QVBoxLayout(this);
    m_tabs = new QTabWidget(this);
    layout->addWidget(m_tabs);

    // QR code.
    auto *qrPage = new QWidget(m_tabs);
    auto *qrLayout = new QHBoxLayout(qrPage);
    qrLayout->setContentsMargins(14, 14, 14, 14);
    qrLayout->setSpacing(20); // the instructions away from the code
    m_qr = new QLabel(qrPage);
    m_qr->setFixedSize(220, 220);
    qrLayout->addWidget(m_qr, 0, Qt::AlignTop);
    auto *qrSide = new QVBoxLayout;
    qrSide->setSpacing(10);
    qrSide->addWidget(note(tr("<p>On the phone (Android 11 or newer):</p>"
                              "<ol><li>Settings &gt; Developer options &gt; <b>Wireless debugging</b>: turn it on.</li>"
                              "<li>Tap <b>Pair device with QR code</b> and scan this code.</li></ol>"
                              "<p>The phone and this computer must be on the same Wi-Fi network.</p>"),
                           qrPage));
    m_mdnsNote = note(QString(), qrPage);
    m_mdnsNote->setStyleSheet(QStringLiteral("color: %1;").arg(t.warning.name()));
    m_mdnsNote->hide();
    qrSide->addWidget(m_mdnsNote);
    qrSide->addStretch();
    auto *again = new QPushButton(tr("New Code"), qrPage);
    again->setToolTip(tr("Make a new pairing name and password"));
    connect(again, &QPushButton::clicked, this, &WirelessDebugDialog::newCode);
    qrSide->addWidget(again, 0, Qt::AlignLeft);
    qrLayout->addLayout(qrSide, 1);
    m_tabs->addTab(qrPage, tr("QR Code"));

    // Pairing code.
    auto *codePage = new QWidget(m_tabs);
    auto *codeLayout = new QVBoxLayout(codePage);
    codeLayout->setContentsMargins(14, 14, 14, 14);
    codeLayout->setSpacing(10);
    codeLayout->addWidget(note(tr("On the phone: Wireless debugging &gt; <b>Pair device with pairing code</b>. It shows an IP address "
                                  "and port and a six-digit code."),
                               codePage));
    auto *found = new QLabel(tr("Phones offering pairing:"), codePage);
    found->setStyleSheet(muted);
    codeLayout->addWidget(found);
    m_pairingList = new QListWidget(codePage);
    m_pairingList->setMaximumHeight(90);
    codeLayout->addWidget(m_pairingList);
    auto *codeForm = new QFormLayout;
    codeForm->setHorizontalSpacing(14);
    codeForm->setVerticalSpacing(10);
    m_pairAddress = new QLineEdit(codePage);
    m_pairAddress->setPlaceholderText(QStringLiteral("192.168.1.20:37099"));
    m_pairCode = new QLineEdit(codePage);
    m_pairCode->setPlaceholderText(QStringLiteral("123456"));
    codeForm->addRow(tr("IP address and port:"), m_pairAddress);
    codeForm->addRow(tr("Pairing code:"), m_pairCode);
    codeLayout->addLayout(codeForm);
    m_pairButton = new QPushButton(tr("Pair"), codePage);
    codeLayout->addWidget(m_pairButton, 0, Qt::AlignRight);
    codeLayout->addStretch();
    connect(m_pairingList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        m_pairAddress->setText(item->data(Qt::UserRole).toString());
        m_pairCode->setFocus();
    });
    auto pairTyped = [this] {
        const QString address = m_pairAddress->text().trimmed();
        const QString code = m_pairCode->text().trimmed();
        if (!address.contains(QLatin1Char(':')) || code.isEmpty()) {
            setStatus(tr("Enter the IP address with its port and the pairing code the phone shows"), true);
            return;
        }
        pair(address, code);
    };
    connect(m_pairButton, &QPushButton::clicked, this, pairTyped);
    connect(m_pairCode, &QLineEdit::returnPressed, this, pairTyped);
    m_tabs->addTab(codePage, tr("Pairing Code"));

    // Connect.
    auto *connectPage = new QWidget(m_tabs);
    auto *connectLayout = new QVBoxLayout(connectPage);
    connectLayout->setContentsMargins(14, 14, 14, 14);
    connectLayout->setSpacing(10);
    connectLayout->addWidget(note(tr("A phone paired before (the address under Wireless debugging &gt; IP address &amp; Port), or one "
                                     "switched to adb over the network with <code>adb tcpip 5555</code>."),
                                  connectPage));
    auto *paired = new QLabel(tr("Paired phones on this network:"), connectPage);
    paired->setStyleSheet(muted);
    connectLayout->addWidget(paired);
    m_connectList = new QListWidget(connectPage);
    m_connectList->setMaximumHeight(90);
    connectLayout->addWidget(m_connectList);
    auto *connectForm = new QFormLayout;
    connectForm->setHorizontalSpacing(14);
    m_connectAddress = new QLineEdit(connectPage);
    m_connectAddress->setPlaceholderText(QStringLiteral("192.168.1.20:5555"));
    connectForm->addRow(tr("IP address and port:"), m_connectAddress);
    connectLayout->addLayout(connectForm);
    m_connectButton = new QPushButton(tr("Connect"), connectPage);
    connectLayout->addWidget(m_connectButton, 0, Qt::AlignRight);
    connectLayout->addStretch();
    connect(m_connectList, &QListWidget::itemClicked, this,
            [this](QListWidgetItem *item) { m_connectAddress->setText(item->data(Qt::UserRole).toString()); });
    connect(m_connectList, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) { connectTo(item->data(Qt::UserRole).toString()); });
    auto connectTyped = [this] {
        QString address = m_connectAddress->text().trimmed();
        if (address.isEmpty()) {
            setStatus(tr("Enter the phone's IP address"), true);
            return;
        }
        if (!address.contains(QLatin1Char(':')))
            address += QStringLiteral(":5555");
        connectTo(address);
    };
    connect(m_connectButton, &QPushButton::clicked, this, connectTyped);
    connect(m_connectAddress, &QLineEdit::returnPressed, this, connectTyped);
    m_tabs->addTab(connectPage, tr("Connect"));

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    newCode();
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int page) {
        if (!m_busy)
            setStatus(page == 0 ? tr("Waiting for the phone to scan the code…") : QString());
    });
    // adb's own mDNS discovery finds the phone (no Avahi / Bonjour needed); some builds have it off.
    AndroidDevices::run(this, m_adb, {QStringLiteral("mdns"), QStringLiteral("check")}, [this](int code, const QString &out) {
        if (code != 0 || out.contains(QLatin1String("ERROR"), Qt::CaseInsensitive) || out.contains(QLatin1String("disabled"))) {
            m_mdnsNote->setText(tr("adb cannot look for phones on the network (%1): pair with a pairing code instead.")
                                    .arg(out.isEmpty() ? tr("adb mdns check failed") : out.section(QLatin1Char('\n'), 0, 0)));
            m_mdnsNote->show();
        }
    });
    m_poll->setInterval(1500);
    connect(m_poll, &QTimer::timeout, this, &WirelessDebugDialog::poll);
    m_poll->start();
    poll();
    resize(700, 420);
}

void WirelessDebugDialog::newCode()
{
    m_qrName = QStringLiteral("qode-") + randomText(6, "abcdefghijklmnopqrstuvwxyz0123456789");
    m_qrPassword = randomText(10, "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789");
    m_qr->setPixmap(qrPixmap(pairingString(m_qrName, m_qrPassword), m_qr->width(), devicePixelRatioF()));
    setStatus(tr("Waiting for the phone to scan the code…"));
}

void WirelessDebugDialog::setStatus(const QString &text, bool error)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg((error ? t.danger : t.textMuted).name()));
    m_status->setText(text);
}

void WirelessDebugDialog::poll()
{
    if (m_polling)
        return;
    m_polling = true;
    AndroidDevices::run(this, m_adb, {QStringLiteral("mdns"), QStringLiteral("services")}, [this](int code, const QString &out) {
        m_polling = false;
        if (code != 0)
            return;
        m_services = parseServices(out);
        auto fill = [this](QListWidget *list, const QString &type) {
            const QString current = list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString();
            list->clear();
            for (const Service &s : std::as_const(m_services)) {
                if (s.type != type || s.name == m_qrName)
                    continue;
                auto *item = new QListWidgetItem(QStringLiteral("%1  ·  %2").arg(s.address, s.name), list);
                item->setData(Qt::UserRole, s.address);
                if (s.address == current)
                    list->setCurrentItem(item);
            }
        };
        fill(m_pairingList, kPairing);
        fill(m_connectList, kConnect);
        // The phone that scanned the QR code announces the pairing service under the code's name.
        if (!m_busy)
            for (const Service &s : std::as_const(m_services))
                if (s.type == kPairing && s.name == m_qrName) {
                    pair(s.address, m_qrPassword);
                    break;
                }
    });
}

void WirelessDebugDialog::pair(const QString &address, const QString &code)
{
    if (m_busy)
        return;
    m_busy = true;
    m_pairButton->setEnabled(false);
    setStatus(tr("Pairing with %1…").arg(address));
    AndroidDevices::run(
        this, m_adb, {QStringLiteral("pair"), address, code},
        [this, address](int exit, const QString &out) {
            // "Successfully paired to 192.168.1.20:37099 [guid=adb-R58N…-xyz]"
            static const QRegularExpression ok(QStringLiteral(R"re(Successfully paired to \S+ \[guid=([^\]]+)\])re"));
            const QRegularExpressionMatch m = ok.match(out);
            if (exit != 0 || !m.hasMatch()) {
                m_busy = false;
                m_pairButton->setEnabled(true);
                const QString why = out.section(QLatin1Char('\n'), -1).trimmed();
                setStatus(tr("Pairing failed: %1").arg(why.isEmpty() ? tr("adb did not answer") : why), true);
                if (m_tabs->currentIndex() == 0)
                    newCode(); // the phone dropped this code's session
                return;
            }
            afterPaired(m.captured(1), address);
        },
        30000);
}

void WirelessDebugDialog::afterPaired(const QString &guid, const QString &address)
{
    setStatus(tr("Paired. Connecting…"));
    waitForConnection(guid, address.section(QLatin1Char(':'), 0, -2), 6);
}

void WirelessDebugDialog::waitForConnection(const QString &guid, const QString &host, int triesLeft)
{
    // adb connects to a paired phone's connect service by itself (serial "adb-…._adb-tls-connect._tcp").
    AndroidDevices::run(this, m_adb, {QStringLiteral("devices"), QStringLiteral("-l")}, [this, guid, host, triesLeft](int, const QString &out) {
        for (const AndroidDevices::Device &d : AndroidDevices::parse(out))
            if (d.online() && (d.serial.startsWith(guid) || d.serial.startsWith(host + QLatin1Char(':')))) {
                finish(d.serial, d.label());
                return;
            }
        if (triesLeft > 0) {
            QTimer::singleShot(1000, this, [this, guid, host, triesLeft] { waitForConnection(guid, host, triesLeft - 1); });
            return;
        }
        for (const Service &s : std::as_const(m_services))
            if (s.type == kConnect && (s.name == guid || s.address.startsWith(host + QLatin1Char(':')))) {
                m_busy = false;
                connectTo(s.address);
                return;
            }
        m_busy = false;
        m_pairButton->setEnabled(true);
        m_tabs->setCurrentIndex(2);
        m_connectAddress->setText(host + QLatin1Char(':'));
        m_connectAddress->setFocus();
        setStatus(tr("Paired, but adb did not connect. Enter the port shown under Wireless debugging > IP address & Port and connect."), true);
    });
}

void WirelessDebugDialog::connectTo(const QString &address)
{
    if (m_busy)
        return;
    m_busy = true;
    m_connectButton->setEnabled(false);
    setStatus(tr("Connecting to %1…").arg(address));
    AndroidDevices::run(
        this, m_adb, {QStringLiteral("connect"), address},
        [this, address](int exit, const QString &out) {
            // "connected to 192.168.1.20:5555" / "already connected to …" / "failed to connect to …"
            if (exit == 0 && out.contains(QLatin1String("connected to")) && !out.contains(QLatin1String("failed"))) {
                AndroidDevices::run(this, m_adb, {QStringLiteral("devices"), QStringLiteral("-l")}, [this, address](int, const QString &list) {
                    QString label = address;
                    for (const AndroidDevices::Device &d : AndroidDevices::parse(list))
                        if (d.serial == address)
                            label = d.label();
                    finish(address, label);
                });
                return;
            }
            m_busy = false;
            m_connectButton->setEnabled(true);
            const QString why = out.section(QLatin1Char('\n'), -1).trimmed();
            setStatus(tr("Could not connect: %1").arg(why.isEmpty() ? tr("adb did not answer") : why), true);
        },
        20000);
}

void WirelessDebugDialog::finish(const QString &serial, const QString &label)
{
    m_poll->stop();
    setStatus(tr("Connected to %1").arg(label));
    emit connected(serial);
    QTimer::singleShot(800, this, &QDialog::accept);
}
