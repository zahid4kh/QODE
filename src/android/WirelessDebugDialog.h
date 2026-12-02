#pragma once

#include <QDialog>
#include <QList>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTabWidget;
class QTimer;

// Pair Devices Using Wi-Fi (the device menu): wireless debugging of Android 11 and newer, as Android Studio does it.
// - QR code: the phone scans "WIFI:T:ADB;S:<name>;P:<password>;;"; it then announces a `_adb-tls-pairing._tcp` service
//   with that name, which adb's own mDNS discovery (`adb mdns services`, polled while the dialog is open) finds, and
//   `adb pair <address> <password>` pairs.
// - Pairing code: the address and six-digit code the phone shows (phones offering pairing are listed to pick from).
// - Connect: `adb connect <host:port>` for a phone paired before or one in `adb tcpip` mode.
// After pairing, adb connects to the phone's `_adb-tls-connect._tcp` service by itself; when it has not after a few
// seconds, the dialog runs `adb connect`. The connected device is handed out with connected().
class WirelessDebugDialog : public QDialog
{
    Q_OBJECT
public:
    struct Service {
        QString name, type, address; // "adb-R5CT…-AbCdEf", "_adb-tls-connect._tcp", "192.168.1.5:37211"
    };

    WirelessDebugDialog(const QString &adb, QWidget *parent = nullptr);

    // `adb mdns services` output → its services (the header line skipped).
    static QList<Service> parseServices(const QString &output);
    // The pairing string the QR code holds.
    static QString pairingString(const QString &name, const QString &password);

signals:
    void connected(const QString &serial);

private:
    void newCode();
    void poll();
    void pair(const QString &address, const QString &code);
    void afterPaired(const QString &guid, const QString &address);
    void waitForConnection(const QString &guid, const QString &host, int triesLeft);
    void connectTo(const QString &address);
    void finish(const QString &serial, const QString &label);
    void setStatus(const QString &text, bool error = false);

    QString m_adb;
    QTabWidget *m_tabs;
    QLabel *m_qr, *m_status, *m_mdnsNote;
    QLineEdit *m_pairAddress, *m_pairCode, *m_connectAddress;
    QListWidget *m_pairingList, *m_connectList;
    QPushButton *m_pairButton, *m_connectButton;
    QTimer *m_poll;
    QString m_qrName, m_qrPassword;
    QList<Service> m_services;
    bool m_polling = false, m_busy = false;
};
