#include "android/AndroidBar.h"

#include "android/AndroidDevices.h"
#include "android/AndroidEmulators.h"
#include "platform/Platform.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QActionGroup>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QToolButton>

AndroidBar::AndroidBar(AndroidDevices *devices, AndroidEmulators *emulators, QWidget *parent)
    : QWidget(parent), m_devices(devices), m_emulators(emulators), m_moduleMenu(new QMenu(this)), m_variantMenu(new QMenu(this)), m_deviceMenu(new QMenu(this)),
      m_outputsMenu(new QMenu(this)), m_emulatorMenu(new QMenu(tr("Emulators"), this))
{
    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(4, 0, 4, 0);
    l->setSpacing(2);
    // Run / Debug / Stop / Restart / live get their colours in refresh(); the rest follow the theme (Icons::bind).
    auto icon = [this, l](const QString &resource, const QString &tip, bool themed = true) {
        auto *b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setIconSize(QSize(16, 16));
        b->setToolTip(tip);
        if (themed)
            Icons::bind(b, resource);
        l->addWidget(b);
        return b;
    };
    auto picker = [this, l](QMenu *menu) {
        auto *b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setIconSize(QSize(16, 16));
        b->setPopupMode(QToolButton::InstantPopup);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setMenu(menu);
        menu->setToolTipsVisible(true);
        l->addWidget(b);
        return b;
    };
    m_moduleBtn = picker(m_moduleMenu);
    m_variantBtn = picker(m_variantMenu);
    m_deviceBtn = picker(m_deviceMenu);
    Icons::bind(m_deviceBtn, QStringLiteral(":/new-icons/smartphone.svg"));
    m_run = icon(QStringLiteral(":/new-icons/play.svg"), QString(), false);
    m_debug = icon(QStringLiteral(":/new-icons/bug.svg"), tr("Debug: build and install the app, start it waiting for the debugger and attach (Shift+F9)"), false);
    m_live = icon(QStringLiteral(":/new-icons/zap.svg"), QString(), false);
    m_live->setCheckable(true);
    m_stop = icon(QStringLiteral(":/new-icons/square.svg"), QString(), false);
    m_restart = icon(QStringLiteral(":/new-icons/rotate-ccw.svg"), tr("Restart the app on the device (the installed build, without building)"), false);
    m_record = icon(QStringLiteral(":/new-icons/square.svg"), QString(), false);
    m_record->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_record->hide();
    connect(m_record, &QToolButton::clicked, this, &AndroidBar::recordStopRequested);
    m_state = new QLabel(this);
    m_state->setContentsMargins(4, 0, 4, 0);
    l->addWidget(m_state);
    m_state->hide();
    m_lint = icon(QStringLiteral(":/new-icons/list-checks.svg"), tr("Android lint: check the variant's code and resources (findings in Problems)"));
    m_logcat = icon(QStringLiteral(":/new-icons/scroll-text.svg"), tr("Logcat: the app's log on the device (Ctrl+Alt+L)"));
    m_outputsBtn = icon(QStringLiteral(":/new-icons/package.svg"), tr("Built APK / AAB files of the variant"));
    m_outputsBtn->setPopupMode(QToolButton::InstantPopup);
    m_outputsBtn->setMenu(m_outputsMenu);
    m_debug->setCheckable(true);

    connect(m_run, &QToolButton::clicked, this, &AndroidBar::runRequested);
    connect(m_debug, &QToolButton::clicked, this, [this] {
        m_debug->setChecked(!m_debug->isChecked()); // the session's state decides (setDebugging)
        emit debugRequested();
    });
    connect(m_stop, &QToolButton::clicked, this, &AndroidBar::stopRequested);
    connect(m_restart, &QToolButton::clicked, this, &AndroidBar::restartRequested);
    connect(m_live, &QToolButton::toggled, this, [this](bool on) {
        refresh();
        emit liveToggled(on);
    });
    connect(m_logcat, &QToolButton::clicked, this, &AndroidBar::logcatRequested);
    connect(m_lint, &QToolButton::clicked, this, &AndroidBar::lintRequested);
    connect(m_deviceMenu, &QMenu::aboutToShow, this, [this] {
        m_devices->refresh();
        fillDeviceMenu();
    });
    connect(m_outputsMenu, &QMenu::aboutToShow, this, &AndroidBar::fillOutputsMenu);
    connect(m_moduleMenu, &QMenu::aboutToShow, this, [this] {
        m_moduleMenu->clear();
        auto *group = new QActionGroup(m_moduleMenu);
        for (const QString &m : std::as_const(m_modules)) {
            QAction *a = m_moduleMenu->addAction(m);
            a->setCheckable(true);
            a->setChecked(m == m_module);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, m] { emit moduleChosen(m); });
        }
    });
    connect(m_variantMenu, &QMenu::aboutToShow, this, [this] {
        m_variantMenu->clear();
        auto *group = new QActionGroup(m_variantMenu);
        for (const QString &v : std::as_const(m_variants)) {
            QAction *a = m_variantMenu->addAction(v);
            a->setCheckable(true);
            a->setChecked(v == m_variant);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, v] { emit variantChosen(v); });
        }
    });
    connect(m_devices, &AndroidDevices::changed, this, [this] {
        refresh();
        if (m_deviceMenu->isVisible())
            fillDeviceMenu();
    });
    // A submenu of the device menu kept across its refills, so an open one stays open while the AVDs are listed.
    m_emulatorMenu->setToolTipsVisible(true);
    Icons::bind(m_emulatorMenu->menuAction(), QStringLiteral(":/new-icons/tablet.svg"));
    connect(m_emulatorMenu, &QMenu::aboutToShow, this, [this] {
        fillEmulatorMenu();
        m_emulators->refresh();
    });
    connect(m_emulators, &AndroidEmulators::changed, this, [this] {
        if (m_emulatorMenu->isVisible())
            fillEmulatorMenu();
    });
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, &AndroidBar::refresh);
    refresh();
}

void AndroidBar::setTargets(const QStringList &modules, const QString &module, const QStringList &variants, const QString &variant)
{
    m_modules = modules;
    m_module = module;
    m_variants = variants;
    m_variant = variant;
    refresh();
}

void AndroidBar::setDevice(const QString &serial)
{
    m_serial = serial;
    refresh();
}

void AndroidBar::setSdkFound(bool found)
{
    if (found == m_sdkFound)
        return;
    m_sdkFound = found;
    refresh();
}

void AndroidBar::showDeviceMenu()
{
    m_deviceBtn->showMenu();
}

void AndroidBar::setDebugging(bool on)
{
    m_debug->setChecked(on);
}

void AndroidBar::setAppRunning(bool on)
{
    if (on == m_appRunning)
        return;
    m_appRunning = on;
    refresh();
}

void AndroidBar::setRunActive(bool on)
{
    if (on == m_runActive)
        return;
    m_runActive = on;
    refresh();
}

void AndroidBar::setLive(bool on)
{
    const QSignalBlocker block(m_live);
    m_live->setChecked(on);
    refresh();
}

bool AndroidBar::isLive() const
{
    return m_live->isChecked();
}

void AndroidBar::setRunState(const QString &text, const QString &tip)
{
    m_state->setText(text);
    m_state->setToolTip(tip);
    m_state->setVisible(!text.isEmpty());
}

void AndroidBar::refresh()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_moduleBtn->setVisible(m_modules.size() > 1);
    m_moduleBtn->setText(m_module);
    m_moduleBtn->setToolTip(tr("Application module that Run and Debug install: %1").arg(m_module));
    m_variantBtn->setText(m_variant);

    // Run and Debug green, Stop red, live reload yellow when on; Stop / Restart only when there is something to stop.
    const QColor off = t.textMuted;
    m_run->setIcon(Icons::tinted(QStringLiteral(":/new-icons/play.svg"), t.success, off));
    m_debug->setIcon(Icons::tinted(QStringLiteral(":/new-icons/bug.svg"), t.success, off));
    m_stop->setIcon(Icons::tinted(QStringLiteral(":/new-icons/square.svg"), t.danger, off));
    m_restart->setIcon(Icons::tinted(QStringLiteral(":/new-icons/rotate-ccw.svg"), t.success, off));
    m_live->setIcon(Icons::tinted(QStringLiteral(":/new-icons/zap.svg"), m_live->isChecked() ? t.warning : off, off));
    m_run->setToolTip(m_live->isChecked() ? tr("Run with live reload: build, install and start the app, then do it again whenever you save a "
                                               "change (F5)")
                                          : tr("Run: build the app, install it on the device and start it (F5)"));
    m_live->setToolTip(m_live->isChecked() ? tr("Live reload is on: after Run, every saved change rebuilds, reinstalls and restarts the app. "
                                                "Click to turn it off.")
                                           : tr("Live reload is off: Run builds and starts the app once. Click to turn it on."));
    m_stop->setVisible(m_appRunning || m_runActive);
    m_stop->setToolTip(m_runActive && !m_appRunning ? tr("Stop the build / live reload")
                       : m_runActive              ? tr("Stop the app and live reload")
                                                  : tr("Stop the app on the device"));
    m_restart->setVisible(m_appRunning);
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
    m_variantBtn->setToolTip(tr("Build variant: %1").arg(m_variant));

    // The chosen device, else the only one online.
    const QString current = currentSerial();
    const AndroidDevices::Device *d = current.isEmpty() ? nullptr : m_devices->find(current);
    const QList<AndroidDevices::Device> online = m_devices->online();
    QString text, tip;
    bool warn = false;
    if (d) {
        text = d->label();
        if (!d->online()) {
            text += QStringLiteral(" (%1)").arg(d->state);
            warn = true;
        } else if (d->booting) {
            text += tr(" (starting)");
        }
        tip = tr("%1\nSerial: %2\nState: %3").arg(d->label(), d->serial, d->booting ? tr("starting Android") : d->detail);
    } else if (!m_sdkFound) {
        text = tr("No SDK");
        tip = tr("No Android SDK found: building, devices and emulators need one. Click to set it up (Project > Android SDK…).");
        warn = true;
    } else if (!m_serial.isEmpty()) {
        text = tr("%1 (not connected)").arg(m_serial);
        tip = tr("The chosen device %1 is not connected.").arg(m_serial);
        warn = true;
    } else if (!m_devices->listed() && m_devices->error().isEmpty()) {
        text = tr("Device");
        tip = tr("Asking adb for the connected devices…");
    } else if (!m_devices->error().isEmpty()) {
        text = tr("No adb");
        tip = m_devices->error();
        warn = true;
    } else {
        text = online.isEmpty() ? tr("No device") : tr("Choose a device");
        tip = online.isEmpty() ? tr("No device or emulator connected: plug in a phone with USB debugging on, or start an emulator")
                               : tr("%n devices connected: choose the one Run and Debug use", nullptr, int(online.size()));
        if (online.isEmpty() && !Platform::androidNoDeviceHint().isEmpty())
            tip += QLatin1Char('\n') + Platform::androidNoDeviceHint();
        warn = online.isEmpty();
    }
    m_deviceBtn->setText(text);
    m_deviceBtn->setToolTip(tip);
    m_deviceBtn->setStyleSheet(warn ? QStringLiteral("QToolButton { color: %1; }").arg(t.warning.name()) : QString());
}

QString AndroidBar::currentSerial() const
{
    if (!m_serial.isEmpty())
        return m_devices->find(m_serial) ? m_serial : QString();
    const QList<AndroidDevices::Device> online = m_devices->online();
    return online.size() == 1 ? online.first().serial : QString();
}

void AndroidBar::fillDeviceMenu()
{
    m_deviceMenu->clear();
    auto *group = new QActionGroup(m_deviceMenu);
    for (const AndroidDevices::Device &d : m_devices->devices()) {
        QString text = d.label();
        if (d.label() != d.serial)
            text += QStringLiteral("  ·  ") + d.serial;
        if (!d.online())
            text += QStringLiteral("  (%1)").arg(d.state);
        QAction *a = m_deviceMenu->addAction(text);
        a->setCheckable(true);
        a->setChecked(d.serial == m_serial);
        group->addAction(a);
        if (d.booting)
            a->setText(text + tr("  (starting)"));
        if (d.state == QLatin1String("unauthorized"))
            a->setToolTip(tr("Allow USB debugging on the device: unlock it and accept the prompt"));
        else if (d.state == QLatin1String("no permissions"))
            a->setToolTip(tr("This user may not open the device: %1").arg(d.detail)
                          + (Platform::androidNoPermissionsHint().isEmpty() ? QString() : QLatin1Char('\n') + Platform::androidNoPermissionsHint()));
        else if (!d.online())
            a->setToolTip(tr("Not ready: %1").arg(d.detail));
        else
            a->setToolTip(d.emulator ? tr("Emulator") : tr("Connected device"));
        const QString serial = d.serial;
        connect(a, &QAction::triggered, this, [this, serial] { emit deviceChosen(serial); });
    }
    if (!m_sdkFound) {
        m_deviceMenu->addAction(tr("No Android SDK found"))->setEnabled(false);
        QAction *setUp = m_deviceMenu->addAction(tr("Set Up the Android SDK…"));
        setUp->setToolTip(tr("Download Google's Command-line Tools and install adb, a platform and the build tools, or choose an SDK "
                             "that is already on this computer"));
        connect(setUp, &QAction::triggered, this, &AndroidBar::sdkRequested);
        return;
    }
    if (m_devices->devices().isEmpty()) {
        QAction *none = m_deviceMenu->addAction(!m_devices->error().isEmpty() ? m_devices->error()
                                                : m_devices->listed()       ? tr("No device or emulator connected")
                                                                            : tr("Asking adb…"));
        none->setEnabled(false);
    }
    m_deviceMenu->addSeparator();
    const QString current = currentSerial();
    if (const AndroidDevices::Device *d = current.isEmpty() ? nullptr : m_devices->find(current); d && d->online()) {
        fillDeviceActions(current);
        m_deviceMenu->addSeparator();
    }
    if (!m_devices->adb().isEmpty()) {
        m_deviceMenu->addMenu(m_emulatorMenu);
        m_emulators->refresh(); // listed by the time the submenu opens
        QAction *wifi = m_deviceMenu->addAction(tr("Pair Devices Using Wi-Fi…"));
        Icons::bind(wifi, QStringLiteral(":/new-icons/wifi.svg"));
        wifi->setToolTip(tr("Wireless debugging (Android 11 and newer): pair a phone with a QR code or a pairing code, or connect to one"));
        connect(wifi, &QAction::triggered, this, &AndroidBar::wirelessRequested);
    }
    if (!m_serial.isEmpty() && !m_devices->find(m_serial)) {
        QAction *forget = m_deviceMenu->addAction(tr("Forget %1").arg(m_serial));
        connect(forget, &QAction::triggered, this, [this] { emit deviceChosen(QString()); });
    }
    if (m_devices->adb().isEmpty()) {
        connect(m_deviceMenu->addAction(tr("Android SDK…")), &QAction::triggered, this, &AndroidBar::sdkRequested);
    } else {
        QAction *hint = m_deviceMenu->addAction(tr("Phone: turn on Developer options > USB debugging, then plug it in or pair it over Wi-Fi"));
        hint->setEnabled(false);
    }
}

void AndroidBar::fillDeviceActions(const QString &serial)
{
    const AndroidDevices::Device *d = m_devices->find(serial);
    const QString name = d->label();
    auto add = [this, serial](const QString &icon, const QString &text, const QString &tip, DeviceAction action) {
        QAction *a = m_deviceMenu->addAction(text);
        Icons::bind(a, icon);
        a->setToolTip(tip);
        connect(a, &QAction::triggered, this, [this, serial, action] { emit deviceActionRequested(action, serial); });
        return a;
    };
    add(QStringLiteral(":/new-icons/external-link.svg"), tr("Launch Activity or Deep Link…"),
        tr("Start one of the app's activities or open a deep link in it on %1, with extras").arg(name), DeviceAction::Launch);
    add(QStringLiteral(":/new-icons/package.svg"), tr("Install APK…"), tr("Install an APK file on %1").arg(name), DeviceAction::InstallApk);
    add(QStringLiteral(":/new-icons/trash-2.svg"), tr("Uninstall the App"), tr("Remove the app and its data from %1").arg(name), DeviceAction::Uninstall);
    add(QStringLiteral(":/new-icons/circle-x.svg"), tr("Clear App Data"), tr("Delete the app's data and cache on %1, as a fresh install").arg(name),
        DeviceAction::ClearData);
    add(QStringLiteral(":/new-icons/table.svg"), tr("App Data…"),
        tr("Browse and edit the app's SharedPreferences, DataStore files and databases on %1 (debug builds)").arg(name), DeviceAction::AppData);
    add(QStringLiteral(":/new-icons/image.svg"), tr("Take Screenshot"), tr("A picture of %1's screen, opened in the media panel").arg(name),
        DeviceAction::Screenshot);
    add(QStringLiteral(":/new-icons/terminal.svg"), tr("Open Shell in Terminal"), tr("adb shell on %1 in a new terminal tab").arg(name),
        DeviceAction::Shell);
    add(QStringLiteral(":/new-icons/refresh-cw.svg"), tr("Reboot"), tr("Restart %1").arg(name), DeviceAction::Reboot);
    if (m_recordingSerial == serial) {
        QAction *stop = m_deviceMenu->addAction(tr("Stop Recording"));
        Icons::bind(stop, QStringLiteral(":/new-icons/square.svg"));
        stop->setToolTip(tr("Finish the recording and open it in the media panel"));
        connect(stop, &QAction::triggered, this, &AndroidBar::recordStopRequested);
    } else {
        QAction *rec = add(QStringLiteral(":/new-icons/video.svg"), tr("Record Screen"),
                           tr("Record %1's screen (up to three minutes) and open the video in the media panel").arg(name), DeviceAction::RecordScreen);
        rec->setEnabled(m_recordingSerial.isEmpty());
    }
    if (d->emulator)
        add(QStringLiteral(":/new-icons/square.svg"), tr("Stop Emulator"), tr("Close the %1 emulator").arg(name), DeviceAction::StopEmulator);
    // Connected over Wi-Fi: "192.168.1.20:5555" (adb connect) or "adb-…._adb-tls-connect._tcp" (paired, found by mDNS).
    if (!d->emulator && (serial.contains(QLatin1Char(':')) || serial.contains(QLatin1String("._adb-tls-connect."))))
        add(QStringLiteral(":/new-icons/unplug.svg"), tr("Disconnect"), tr("End the Wi-Fi connection to %1 (it stays paired)").arg(name),
            DeviceAction::Disconnect);
}

void AndroidBar::setRecording(const QString &serial, const QString &elapsed, bool saving)
{
    m_recordingSerial = serial;
    m_record->setVisible(!serial.isEmpty());
    if (serial.isEmpty())
        return;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_record->setIcon(Icons::tinted(QStringLiteral(":/new-icons/square.svg"), t.danger, t.textMuted));
    m_record->setText(saving ? tr("Saving…") : elapsed);
    m_record->setEnabled(!saving);
    const AndroidDevices::Device *d = m_devices->find(serial);
    m_record->setToolTip(saving ? tr("Copying the recording from the device")
                                : tr("Recording the screen of %1: click to stop and open the video").arg(d ? d->label() : serial));
}

void AndroidBar::fillEmulatorMenu()
{
    QMenu *menu = m_emulatorMenu;
    menu->clear();
    if (m_emulators->emulator().isEmpty()) {
        menu->addAction(m_emulators->error())->setEnabled(false);
        connect(menu->addAction(tr("Android SDK…")), &QAction::triggered, this, &AndroidBar::sdkRequested);
        return;
    }
    if (!m_emulators->listed()) {
        menu->addAction(tr("Looking for virtual devices…"))->setEnabled(false);
        return;
    }
    if (!m_emulators->error().isEmpty()) {
        menu->addAction(m_emulators->error())->setEnabled(false);
        return;
    }
    auto addManage = [this, menu] {
        menu->addSeparator();
        QAction *add = menu->addAction(tr("New Emulator…"));
        Icons::bind(add, QStringLiteral(":/new-icons/plus.svg"));
        add->setToolTip(tr("Create an Android Virtual Device from an installed system image"));
        connect(add, &QAction::triggered, this, [this] { emit emulatorsRequested(true); });
        QAction *manage = menu->addAction(tr("Manage Emulators…"));
        manage->setToolTip(tr("Start, wipe or delete the virtual devices"));
        connect(manage, &QAction::triggered, this, [this] { emit emulatorsRequested(false); });
    };
    if (m_emulators->avds().isEmpty()) {
        menu->addAction(tr("No virtual devices yet"))->setEnabled(false);
        addManage();
        return;
    }
    QStringList running;
    for (const AndroidDevices::Device &d : m_devices->devices())
        if (d.emulator && !d.avd.isEmpty())
            running << d.avd;
    for (const QString &avd : m_emulators->avds()) {
        QString text = avd;
        text.replace(QLatin1Char('_'), QLatin1Char(' '));
        QAction *a = menu->addAction(text);
        if (running.contains(avd)) {
            a->setText(tr("%1  (running)").arg(text));
            a->setEnabled(false);
        } else if (m_emulators->isStarting(avd)) {
            a->setText(tr("%1  (starting…)").arg(text));
            a->setEnabled(false);
        } else {
            a->setToolTip(tr("Start the %1 emulator; it becomes the device Run uses").arg(text));
            connect(a, &QAction::triggered, this, [this, avd] { emit emulatorRequested(avd); });
        }
    }
    addManage();
}

void AndroidBar::fillOutputsMenu()
{
    m_outputsMenu->clear();
    const QStringList files = m_outputs ? m_outputs() : QStringList();
    if (files.isEmpty()) {
        m_outputsMenu->addAction(tr("Nothing built for %1 yet (Run > Run Configuration…: Assemble / Bundle)").arg(m_variant))->setEnabled(false);
        return;
    }
    const QLocale locale;
    for (const QString &f : files) {
        const QFileInfo fi(f);
        QMenu *sub = m_outputsMenu->addMenu(QStringLiteral("%1  ·  %2  ·  %3")
                                                .arg(fi.fileName(), locale.formattedDataSize(fi.size()),
                                                     locale.toString(fi.lastModified(), QLocale::ShortFormat)));
        sub->setToolTipsVisible(true);
        sub->menuAction()->setToolTip(QDir::toNativeSeparators(f));
        QAction *size = sub->addAction(tr("Size Report"));
        size->setToolTip(tr("What the file is made of (code by library, resources, native libraries) and what changed since the previous build"));
        connect(size, &QAction::triggered, this, [this, f] { emit sizeReportRequested(f); });
        connect(sub->addAction(tr("Show in File Manager")), &QAction::triggered, this, [this, f] { emit revealRequested(f); });
        connect(sub->addAction(tr("Copy Path")), &QAction::triggered, this, [f] { QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(f)); });
    }
}
