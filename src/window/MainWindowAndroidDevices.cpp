// The Android bar's device menu: actions on the device in use and the SDK's emulators (see dev-docs/android.md).

#include "MainWindow.h"
#include "android/AndroidBar.h"
#include "android/AndroidDevices.h"
#include "android/AndroidEmulators.h"
#include "android/AndroidRunner.h"
#include "android/AndroidSdk.h"
#include "android/AppDataDialog.h"
#include "android/AvdDialog.h"
#include "android/ScreenRecorder.h"
#include "android/WirelessDebugDialog.h"
#include "dialogs/FileDialogs.h"
#include "jvm/JdkScanner.h"
#include "jvm/JvmTools.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"
#include "terminal/TerminalPanel.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTimer>

#include <memory>

namespace {

// adb's answer to install / uninstall / pm clear: "Success", else its last line ("Failure [DELETE_FAILED_INTERNAL_ERROR]").
bool adbSucceeded(int code, const QString &out)
{
    return code == 0 && out.contains(QLatin1String("Success"));
}

QString lastLine(const QString &out)
{
    const QString line = out.section(QLatin1Char('\n'), -1).trimmed();
    return line.isEmpty() ? QCoreApplication::translate("MainWindow", "adb did not answer") : line;
}

} // namespace

void MainWindow::androidDeviceAction(int actionValue, const QString &serial)
{
    const auto action = AndroidBar::DeviceAction(actionValue);
    const AndroidDevices::Device *d = m_androidDevices->find(serial);
    if (!d || !d->online()) {
        statusBar()->showMessage(tr("%1 is not connected").arg(serial), 6000);
        return;
    }
    const QString label = d->label();
    const QString adb = m_androidDevices->adb();
    const QString appId = m_androidAppId;
    auto needApp = [this]() {
        if (!m_androidAppId.isEmpty())
            return true;
        statusBar()->showMessage(tr("No application id found: set applicationId or namespace in the app's build file"), 8000);
        return false;
    };
    auto confirm = [this](const QString &title, const QString &text, const QString &button) {
        QMessageBox box(QMessageBox::Question, title, text, QMessageBox::Cancel, this);
        QPushButton *yes = box.addButton(button, QMessageBox::AcceptRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        return box.clickedButton() == yes;
    };

    switch (action) {
    case AndroidBar::DeviceAction::Launch:
        showAndroidLaunch();
        return;
    case AndroidBar::DeviceAction::InstallApk: {
        const QStringList built = androidOutputs();
        QString dir = m_projects->hasProject() ? m_projects->root() : QDir::homePath();
        for (const QString &f : built)
            if (f.endsWith(QLatin1String(".apk"))) {
                dir = QFileInfo(f).absolutePath();
                break;
            }
        const QString apk = FileDialogs::getOpenFileName(this, tr("Install APK on %1").arg(label), dir, tr("Android packages (*.apk)"));
        if (apk.isEmpty())
            return;
        const QString name = QFileInfo(apk).fileName();
        statusBar()->showMessage(tr("Installing %1 on %2…").arg(name, label));
        // --user current: only for the user in front, not a work profile or Samsung's Secure Folder (as Run does).
        AndroidDevices::run(
            this, adb, {QStringLiteral("-s"), serial, QStringLiteral("install"), QStringLiteral("-r"), QStringLiteral("-t"), QStringLiteral("--user"), QStringLiteral("current"), apk},
            [this, name, label](int code, const QString &out) {
                statusBar()->showMessage(adbSucceeded(code, out) ? tr("Installed %1 on %2").arg(name, label)
                                                                 : tr("Could not install %1: %2").arg(name, lastLine(out)),
                                         adbSucceeded(code, out) ? 6000 : 15000);
            },
            300000);
        return;
    }
    case AndroidBar::DeviceAction::Uninstall:
        if (!needApp()
            || !confirm(tr("Uninstall the App"),
                        tr("Uninstall %1 from %2?\n\nIts data on the device is deleted too (for every user of the device, Secure Folder and work "
                           "profile included).")
                            .arg(appId, label),
                        tr("Uninstall")))
            return;
        if (m_androidRunner && m_androidRunner->isLive())
            stopAndroid(); // live reload would install it again on the next save
        AndroidDevices::run(this, adb, {QStringLiteral("-s"), serial, QStringLiteral("uninstall"), appId}, [this, appId, label](int code, const QString &out) {
            statusBar()->showMessage(adbSucceeded(code, out) ? tr("Uninstalled %1 from %2").arg(appId, label)
                                     : out.contains(QLatin1String("DELETE_FAILED_INTERNAL_ERROR")) || out.contains(QLatin1String("Unknown package"))
                                         ? tr("%1 is not installed on %2").arg(appId, label)
                                         : tr("Could not uninstall %1: %2").arg(appId, lastLine(out)),
                                     8000);
            pollAndroidApp();
        });
        return;
    case AndroidBar::DeviceAction::ClearData:
        if (!needApp()
            || !confirm(tr("Clear App Data"),
                        tr("Delete the data and cache of %1 on %2?\n\nThe app starts as freshly installed: settings, databases, files and "
                           "sign-ins are gone.")
                            .arg(appId, label),
                        tr("Clear Data")))
            return;
        AndroidDevices::run(this, adb, {QStringLiteral("-s"), serial, QStringLiteral("shell"), QStringLiteral("pm"), QStringLiteral("clear"), appId},
                            [this, appId, label](int code, const QString &out) {
                                statusBar()->showMessage(adbSucceeded(code, out) ? tr("Cleared the data of %1 on %2").arg(appId, label)
                                                                                 : tr("Could not clear the data of %1: %2").arg(appId, lastLine(out)),
                                                         8000);
                                pollAndroidApp(); // pm clear also stops the app
                            });
        return;
    case AndroidBar::DeviceAction::AppData:
        showAndroidAppData(serial);
        return;
    case AndroidBar::DeviceAction::Screenshot:
        takeAndroidScreenshot(serial, label);
        return;
    case AndroidBar::DeviceAction::Shell:
        showTerminal();
        m_terminal->newSession();
        m_terminal->runCommand(QStringLiteral("%1 -s %2 shell").arg(JvmTools::shellQuote(adb), JvmTools::shellQuote(serial)));
        m_terminal->focusTerminal();
        return;
    case AndroidBar::DeviceAction::Reboot:
        if (!confirm(tr("Reboot"), tr("Restart %1?").arg(label), tr("Reboot")))
            return;
        AndroidDevices::run(this, adb, {QStringLiteral("-s"), serial, QStringLiteral("reboot")}, [this, label](int code, const QString &out) {
            statusBar()->showMessage(code == 0 ? tr("%1 is restarting").arg(label) : tr("Could not restart %1: %2").arg(label, lastLine(out)), 8000);
        });
        return;
    case AndroidBar::DeviceAction::RecordScreen:
        recordAndroidScreen(serial, label);
        return;
    case AndroidBar::DeviceAction::Disconnect:
        AndroidDevices::run(this, adb, {QStringLiteral("disconnect"), serial}, [this, label](int code, const QString &out) {
            statusBar()->showMessage(code == 0 ? tr("Disconnected from %1").arg(label) : tr("Could not disconnect %1: %2").arg(label, lastLine(out)), 6000);
            m_androidDevices->refresh();
        });
        return;
    case AndroidBar::DeviceAction::StopEmulator:
        AndroidDevices::run(this, adb, {QStringLiteral("-s"), serial, QStringLiteral("emu"), QStringLiteral("kill")}, [this, label](int code, const QString &out) {
            statusBar()->showMessage(code == 0 ? tr("Stopping the %1 emulator").arg(label) : tr("Could not stop %1: %2").arg(label, lastLine(out)), 6000);
            m_androidDevices->refresh();
        });
        return;
    }
}

void MainWindow::showAndroidAppData(const QString &chosen)
{
    const QString serial = chosen.isEmpty() ? androidDeviceSerial() : chosen;
    const AndroidDevices::Device *d = serial.isEmpty() || !m_androidDevices ? nullptr : m_androidDevices->find(serial);
    if (!d || !d->online()) {
        statusBar()->showMessage(m_androidDevices && m_androidDevices->online().size() > 1
                                     ? tr("Pick the device in the Android bar first")
                                     : tr("No device: connect a phone or start an emulator, then Run the app's debug build"),
                                 8000);
        return;
    }
    if (m_androidAppId.isEmpty()) {
        statusBar()->showMessage(tr("No application id found: set applicationId or namespace in the app's build file"), 8000);
        return;
    }
    if (!m_appDataDialog) {
        m_appDataDialog = new AppDataDialog(this);
        m_appDataDialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (m_appDataDialog->serial() != serial || m_appDataDialog->appId() != m_androidAppId)
        m_appDataDialog->setTarget(m_androidDevices->adb(), serial, d->label(), m_androidAppId);
    m_appDataDialog->show();
    m_appDataDialog->raise();
    m_appDataDialog->activateWindow();
}

void MainWindow::recordAndroidScreen(const QString &serial, const QString &label)
{
    if (!m_screenRecorder) {
        m_screenRecorder = new ScreenRecorder(this);
        auto *tick = new QTimer(m_screenRecorder);
        tick->setInterval(500);
        auto show = [this, tick] {
            ScreenRecorder *r = m_screenRecorder;
            if (!r->isActive()) {
                tick->stop();
                m_androidBar->setRecording(QString(), QString(), false);
                return;
            }
            const int secs = int(r->elapsedMs() / 1000);
            m_androidBar->setRecording(r->serial(), QStringLiteral("%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QLatin1Char('0')), r->isStopping());
        };
        connect(tick, &QTimer::timeout, this, show);
        connect(m_screenRecorder, &ScreenRecorder::stateChanged, this, [tick, show] {
            if (!tick->isActive())
                tick->start();
            show();
        });
        connect(m_androidBar, &AndroidBar::recordStopRequested, m_screenRecorder, &ScreenRecorder::stop);
        connect(m_screenRecorder, &ScreenRecorder::finished, this, [this](const QString &file, const QString &error) {
            if (file.isEmpty()) {
                statusBar()->showMessage(tr("No recording of %1: %2").arg(m_screenRecorder->label(), error), 10000);
                return;
            }
            showMedia(file);
            statusBar()->showMessage(tr("Screen recording of %1: Save as GIF… in the media panel trims it to an animated picture")
                                         .arg(m_screenRecorder->label()),
                                     10000);
        });
    }
    if (m_screenRecorder->isActive())
        return;
    m_screenRecorder->start(m_androidDevices->adb(), serial, label);
    statusBar()->showMessage(tr("Recording the screen of %1: the red button in the Android bar stops it (three minutes at most)").arg(label), 8000);
}

void MainWindow::pairAndroidWireless()
{
    const QString adb = m_androidDevices->adb();
    if (adb.isEmpty())
        return;
    auto *dialog = new WirelessDebugDialog(adb, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &WirelessDebugDialog::connected, this, [this](const QString &serial) {
        m_androidDevices->refresh();
        m_androidBar->chooseDevice(serial);
        statusBar()->showMessage(tr("Connected over Wi-Fi: Run uses this device now"), 8000);
    });
    dialog->open();
}

void MainWindow::startAndroidEmulator(const QString &avd, bool wipeData)
{
    m_androidPendingAvd = avd;
    m_androidEmulators->start(avd, wipeData ? QStringList{QStringLiteral("-wipe-data")} : QStringList());
    if (m_androidEmulators->isStarting(avd))
        statusBar()->showMessage((wipeData ? tr("Wiping and starting the %1 emulator: Run uses it once it is up") : tr("Starting the %1 emulator: Run uses it once it is up"))
                                     .arg(QString(avd).replace(QLatin1Char('_'), QLatin1Char(' '))),
                                 15000);
}

void MainWindow::showAndroidEmulators(bool create)
{
    if (auto *open = qobject_cast<AvdDialog *>(m_avdDialog.data())) {
        open->raise();
        open->activateWindow();
        if (create)
            open->showNew();
        return;
    }
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    AvdTools tools;
    tools.sdk = AndroidSdk::root(root);
    tools.avdmanager = AndroidSdk::tool(tools.sdk, QStringLiteral("avdmanager"));
    tools.emulator = m_androidEmulators->emulator();
    // avdmanager (the Command-line Tools') runs on Java 17 or newer: the project's Gradle JDK, else the system default,
    // else the newest installed one.
    const QList<JdkScanner::Jdk> all = JdkScanner::scan();
    JdkScanner::Jdk jdk;
    if (!root.isEmpty())
        jdk = JdkScanner::needsOf(root, all, SettingsManager::instance().projectJdk()).runner;
    if (!jdk.isValid() || jdk.major < 17)
        jdk = JdkScanner::defaultJdk(all);
    if ((!jdk.isValid() || jdk.major < 17) && !all.isEmpty() && all.first().major >= 17)
        jdk = all.first();
    tools.javaHome = jdk.isValid() && jdk.major >= 17 ? jdk.home : QString();
    tools.running = [this](const QString &avd) {
        if (m_androidEmulators->isStarting(avd))
            return true;
        for (const AndroidDevices::Device &d : m_androidDevices->devices())
            if (d.emulator && d.avd == avd)
                return true;
        return false;
    };
    auto *dlg = new AvdDialog(tools, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &AvdDialog::startRequested, this, &MainWindow::startAndroidEmulator);
    connect(dlg, &AvdDialog::changed, m_androidEmulators, &AndroidEmulators::refresh);
    connect(dlg, &AvdDialog::runCommand, this, [this](const QString &line) { runInTerminal(line); });
    connect(dlg, &AvdDialog::sdkRequested, this, &MainWindow::showAndroidSdk);
    connect(m_androidEmulators, &AndroidEmulators::changed, dlg, &AvdDialog::refresh);
    connect(m_androidDevices, &AndroidDevices::changed, dlg, &AvdDialog::refresh);
    m_avdDialog = dlg;
    dlg->show();
    if (create)
        dlg->showNew();
}

// Screenshots are kept in QODE's cache (the media panel's Show in Folder finds them); the newest 30 stay.
QString MainWindow::androidScreenshotFile(const QString &label) const
{
    const QString dir = AppPaths::cache(QStringLiteral("android/screenshots"));
    QDir().mkpath(dir);
    QString base = label;
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("-"));
    return QStringLiteral("%1/%2-%3.png").arg(dir, base, QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
}

void MainWindow::pruneAndroidScreenshots()
{
    const QFileInfoList shots = QDir(AppPaths::cache(QStringLiteral("android/screenshots"))).entryInfoList({QStringLiteral("*.png")}, QDir::Files, QDir::Time);
    for (int i = 30; i < shots.size(); ++i)
        QFile::remove(shots.at(i).filePath());
}

void MainWindow::takeAndroidScreenshot(const QString &serial, const QString &label)
{
    const QString file = androidScreenshotFile(label);

    auto *p = new QProcess(this);
    Platform::setCommand(p, m_androidDevices->adb(), {QStringLiteral("-s"), serial, QStringLiteral("exec-out"), QStringLiteral("screencap"), QStringLiteral("-p")});
    auto done = std::make_shared<bool>(false);
    auto finish = [this, p, file, label, done](bool ok) {
        if (std::exchange(*done, true))
            return;
        const QString err = Platform::decodeOutput(p->readAllStandardError()).trimmed();
        const QByteArray data = ok ? AndroidDevices::screenshotPng(p->readAllStandardOutput()) : QByteArray();
        p->deleteLater();
        QFile f(file);
        const bool png = !data.isEmpty() && f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
        f.close();
        if (!png) {
            QFile::remove(file);
            statusBar()->showMessage(tr("No screenshot of %1: %2").arg(label, err.isEmpty() ? tr("adb gave no picture") : err.section(QLatin1Char('\n'), -1)),
                                     10000);
            return;
        }
        pruneAndroidScreenshots();
        showMedia(file);
        QGuiApplication::clipboard()->setImage(QImage(file));
        statusBar()->showMessage(tr("Screenshot of %1, also copied to the clipboard").arg(label), 6000);
    };
    connect(p, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) { finish(status == QProcess::NormalExit && code == 0); });
    connect(p, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            finish(false);
    });
    QTimer::singleShot(20000, p, [p, finish] {
        Platform::killTree(p);
        finish(false);
    });
    statusBar()->showMessage(tr("Taking a screenshot of %1…").arg(label));
    p->start();
}
