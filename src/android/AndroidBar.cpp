#include "android/AndroidBar.h"

#include "android/AndroidDevices.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QActionGroup>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLocale>
#include <QMenu>
#include <QToolButton>

AndroidBar::AndroidBar(AndroidDevices *devices, QWidget *parent)
    : QWidget(parent), m_devices(devices), m_moduleMenu(new QMenu(this)), m_variantMenu(new QMenu(this)), m_deviceMenu(new QMenu(this)),
      m_outputsMenu(new QMenu(this))
{
    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(4, 0, 4, 0);
    l->setSpacing(2);
    auto icon = [this, l](const QString &resource, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setIconSize(QSize(16, 16));
        b->setToolTip(tip);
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
    m_run = icon(QStringLiteral(":/new-icons/play.svg"), tr("Run: install the app on the device and start it (F5)"));
    m_debug = icon(QStringLiteral(":/new-icons/bug.svg"), tr("Debug: install the app, start it waiting for the debugger and attach (Shift+F9)"));
    m_stop = icon(QStringLiteral(":/new-icons/square.svg"), tr("Stop the app on the device (force-stop)"));
    m_restart = icon(QStringLiteral(":/new-icons/rotate-ccw.svg"), tr("Restart the app on the device without building"));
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

void AndroidBar::showDeviceMenu()
{
    m_deviceBtn->showMenu();
}

void AndroidBar::setDebugging(bool on)
{
    m_debug->setChecked(on);
}

void AndroidBar::refresh()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_moduleBtn->setVisible(m_modules.size() > 1);
    m_moduleBtn->setText(m_module);
    m_moduleBtn->setToolTip(tr("Application module that Run and Debug install: %1").arg(m_module));
    m_variantBtn->setText(m_variant);
    m_variantBtn->setToolTip(tr("Build variant: %1").arg(m_variant));

    // The chosen device, else the only one online.
    const AndroidDevices::Device *d = m_serial.isEmpty() ? nullptr : m_devices->find(m_serial);
    const QList<AndroidDevices::Device> online = m_devices->online();
    if (!d && m_serial.isEmpty() && online.size() == 1)
        d = m_devices->find(online.first().serial);
    QString text, tip;
    bool warn = false;
    if (d) {
        text = d->label();
        if (!d->online()) {
            text += QStringLiteral(" (%1)").arg(d->state);
            warn = true;
        }
        tip = tr("%1\nSerial: %2\nState: %3").arg(d->label(), d->serial, d->detail);
    } else if (!m_serial.isEmpty()) {
        text = tr("%1 (not connected)").arg(m_serial);
        tip = tr("The chosen device %1 is not connected.").arg(m_serial);
        warn = true;
    } else if (!m_devices->error().isEmpty()) {
        text = tr("No adb");
        tip = m_devices->error();
        warn = true;
    } else {
        text = online.isEmpty() ? tr("No device") : tr("Choose a device");
        tip = online.isEmpty() ? tr("No device or emulator connected: plug in a phone with USB debugging on, or start an emulator")
                               : tr("%n devices connected: choose the one Run and Debug use", nullptr, int(online.size()));
        warn = online.isEmpty();
    }
    m_deviceBtn->setText(text);
    m_deviceBtn->setToolTip(tip);
    m_deviceBtn->setStyleSheet(warn ? QStringLiteral("QToolButton { color: %1; }").arg(t.warning.name()) : QString());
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
        if (d.state == QLatin1String("unauthorized"))
            a->setToolTip(tr("Allow USB debugging on the device: unlock it and accept the prompt"));
        else if (d.state == QLatin1String("no permissions"))
            a->setToolTip(tr("This user may not open the device: %1").arg(d.detail));
        else if (!d.online())
            a->setToolTip(tr("Not ready: %1").arg(d.detail));
        else
            a->setToolTip(d.emulator ? tr("Emulator") : tr("Connected device"));
        const QString serial = d.serial;
        connect(a, &QAction::triggered, this, [this, serial] { emit deviceChosen(serial); });
    }
    if (m_devices->devices().isEmpty()) {
        QAction *none = m_deviceMenu->addAction(!m_devices->error().isEmpty() ? m_devices->error()
                                                : m_devices->listed()       ? tr("No device or emulator connected")
                                                                            : tr("Asking adb…"));
        none->setEnabled(false);
    }
    m_deviceMenu->addSeparator();
    if (!m_serial.isEmpty() && !m_devices->find(m_serial)) {
        QAction *forget = m_deviceMenu->addAction(tr("Forget %1").arg(m_serial));
        connect(forget, &QAction::triggered, this, [this] { emit deviceChosen(QString()); });
    }
    if (m_devices->adb().isEmpty()) {
        connect(m_deviceMenu->addAction(tr("Android SDK…")), &QAction::triggered, this, &AndroidBar::sdkRequested);
    } else {
        QAction *hint = m_deviceMenu->addAction(tr("Phone: turn on Developer options > USB debugging, then plug it in"));
        hint->setEnabled(false);
    }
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
        connect(sub->addAction(tr("Show in File Manager")), &QAction::triggered, this, [this, f] { emit revealRequested(f); });
        connect(sub->addAction(tr("Copy Path")), &QAction::triggered, this, [f] { QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(f)); });
    }
}
