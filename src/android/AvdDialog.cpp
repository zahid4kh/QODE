#include "android/AvdDialog.h"

#include "android/AndroidEmulators.h"
#include "android/AndroidSdk.h"
#include "android/ResourceDialogStyle.h"
#include "jvm/JvmTools.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QStringList avdNames()
{
    QStringList names;
    for (const QFileInfo &fi : QDir(AndroidEmulators::avdHome()).entryInfoList({QStringLiteral("*.ini")}, QDir::Files, QDir::Name))
        names << fi.completeBaseName();
    return names;
}

QString lastLines(const QString &out)
{
    QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    // avdmanager's progress lines ("[====   ] 30% Loading local repository...") say nothing about a failure.
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const QString &l) { return l.trimmed().startsWith(QLatin1Char('[')); }), lines.end());
    return lines.mid(qMax(0, int(lines.size()) - 3)).join(QLatin1Char('\n')).trimmed();
}

void setStatus(QLabel *label, const QString &text, bool error)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    label->setStyleSheet(error ? QStringLiteral("color: %1;").arg(t.danger.name()) : QString());
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

QString missingTools()
{
    return QCoreApplication::translate("AvdDialog", "avdmanager is missing: Project > Android SDK… downloads Google's Command-line Tools, which have it.");
}

} // namespace

// --- AvdDialog -------------------------------------------------------------------------------------------------------

AvdDialog::AvdDialog(const AvdTools &tools, QWidget *parent)
    : QDialog(parent), m_tools(tools), m_list(new QTreeWidget(this)), m_status(new QLabel(this))
{
    setWindowTitle(tr("Emulators"));
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(ResourceDialogStyle::spaced(tr("The Android Virtual Devices in %1. Run uses the one you start.")
                                                             .arg(QDir::toNativeSeparators(AndroidEmulators::avdHome()))),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({tr("Name"), tr("Device"), tr("Android"), tr("Memory / Storage")});
    m_list->header()->setStretchLastSection(true);
    m_list->setMinimumSize(560, 200);
    layout->addWidget(m_list, 1);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->hide();
    layout->addWidget(m_status);

    auto *row = new QHBoxLayout;
    m_new = new QPushButton(tr("New Emulator…"), this);
    m_start = new QPushButton(tr("Start"), this);
    m_wipe = new QPushButton(tr("Wipe Data and Start"), this);
    m_wipe->setToolTip(tr("Reset the emulator to a fresh device (apps, accounts and settings removed), then start it"));
    m_delete = new QPushButton(tr("Delete…"), this);
    auto *close = new QPushButton(tr("Close"), this);
    for (QPushButton *b : {m_new, m_start, m_wipe, m_delete, close}) {
        b->setAutoDefault(false);
        row->addWidget(b);
        if (b == m_delete)
            row->addStretch(1);
    }
    layout->addLayout(row);

    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_new, &QPushButton::clicked, this, &AvdDialog::showNew);
    connect(m_start, &QPushButton::clicked, this, [this] {
        if (!selected().isEmpty())
            emit startRequested(selected(), false);
        updateButtons();
    });
    connect(m_wipe, &QPushButton::clicked, this, [this] {
        const QString avd = selected();
        if (avd.isEmpty()
            || QMessageBox::question(this, tr("Wipe Data"),
                                     tr("Erase everything on the %1 emulator (installed apps, accounts, settings) and start it as a new device?").arg(avd),
                                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                   != QMessageBox::Yes)
            return;
        emit startRequested(avd, true);
        updateButtons();
    });
    connect(m_delete, &QPushButton::clicked, this, &AvdDialog::deleteSelected);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &AvdDialog::updateButtons);
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this] {
        if (m_start->isEnabled())
            m_start->click();
    });
    refresh();
    if (m_tools.avdmanager.isEmpty())
        setStatus(m_status, missingTools(), true);
}

void AvdDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && isActiveWindow())
        refresh(); // an emulator started or ended meanwhile
}

QString AvdDialog::selected() const
{
    const QList<QTreeWidgetItem *> items = m_list->selectedItems();
    return items.isEmpty() ? QString() : items.first()->data(0, Qt::UserRole).toString();
}

void AvdDialog::refresh()
{
    const QString keep = selected();
    m_list->clear();
    for (const QString &name : avdNames()) {
        const AndroidEmulators::Avd a = AndroidEmulators::details(name);
        QStringList memory;
        if (a.ramMb > 0)
            memory << tr("%1 GB RAM").arg(QString::number(a.ramMb / 1024.0, 'g', 2));
        if (!a.storage.isEmpty())
            memory << tr("%1 storage").arg(a.storage);
        QString text = name;
        text.replace(QLatin1Char('_'), QLatin1Char(' '));
        if (m_tools.running && m_tools.running(name))
            text = tr("%1  (running)").arg(text);
        auto *item = new QTreeWidgetItem(m_list, {text, a.device, a.api > 0 ? tr("API %1").arg(a.api) : QString(), memory.join(QStringLiteral(" · "))});
        item->setData(0, Qt::UserRole, name);
        item->setToolTip(0, a.folder.isEmpty() ? tr("The AVD's folder is missing") : QDir::toNativeSeparators(a.folder));
        item->setToolTip(2, a.image);
        if (name == keep || (keep.isEmpty() && m_list->topLevelItemCount() == 1))
            item->setSelected(true);
    }
    for (int c = 0; c < 3; ++c)
        m_list->resizeColumnToContents(c);
    if (m_list->topLevelItemCount() == 0)
        setStatus(m_status, m_tools.avdmanager.isEmpty() ? missingTools() : tr("No virtual devices yet: New Emulator… creates one."),
                  m_tools.avdmanager.isEmpty());
    updateButtons();
}

void AvdDialog::updateButtons()
{
    const QString avd = selected();
    const bool running = !avd.isEmpty() && m_tools.running && m_tools.running(avd);
    m_start->setEnabled(!avd.isEmpty() && !running && !m_tools.emulator.isEmpty());
    m_wipe->setEnabled(m_start->isEnabled());
    m_delete->setEnabled(!avd.isEmpty() && !running && !m_tools.avdmanager.isEmpty());
    m_delete->setToolTip(running ? tr("Stop the emulator first") : QString());
    m_new->setEnabled(!m_tools.avdmanager.isEmpty());
    m_start->setToolTip(m_tools.emulator.isEmpty() ? AndroidEmulators::notInstalled() : running ? tr("It is running") : QString());
}

void AvdDialog::deleteSelected()
{
    const QString avd = selected();
    if (avd.isEmpty()
        || QMessageBox::question(this, tr("Delete Emulator"), tr("Delete the %1 emulator and everything on it? This cannot be undone.").arg(avd),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
               != QMessageBox::Yes)
        return;
    m_delete->setEnabled(false);
    setStatus(m_status, tr("Deleting %1…").arg(avd), false);
    AndroidEmulators::runAvdManager(this, m_tools.avdmanager, m_tools.javaHome, {QStringLiteral("delete"), QStringLiteral("avd"), QStringLiteral("-n"), avd},
                                    [this, avd](int code, const QString &out) {
                                        if (code == 0)
                                            setStatus(m_status, tr("Deleted %1.").arg(avd), false);
                                        else
                                            setStatus(m_status, tr("Could not delete %1: %2").arg(avd, lastLines(out)), true);
                                        refresh();
                                        emit changed();
                                    });
}

void AvdDialog::showNew()
{
    if (m_tools.avdmanager.isEmpty())
        return;
    auto *dlg = new NewAvdDialog(m_tools, avdNames(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &NewAvdDialog::runCommand, this, &AvdDialog::runCommand);
    connect(dlg, &NewAvdDialog::sdkRequested, this, &AvdDialog::sdkRequested);
    connect(dlg, &NewAvdDialog::created, this, [this](const QString &avd, bool start) {
        refresh();
        for (int i = 0; i < m_list->topLevelItemCount(); ++i)
            m_list->topLevelItem(i)->setSelected(m_list->topLevelItem(i)->data(0, Qt::UserRole).toString() == avd);
        setStatus(m_status, start ? tr("Created %1: starting it.").arg(avd) : tr("Created %1.").arg(avd), false);
        emit changed();
        if (start)
            emit startRequested(avd, false);
        updateButtons();
    });
    dlg->open();
}

// --- NewAvdDialog ----------------------------------------------------------------------------------------------------

NewAvdDialog::NewAvdDialog(const AvdTools &tools, const QStringList &taken, QWidget *parent)
    : QDialog(parent), m_tools(tools), m_taken(taken), m_device(new QComboBox(this)), m_image(new QComboBox(this)), m_name(new QLineEdit(this)),
      m_ram(new QSpinBox(this)), m_storage(new QSpinBox(this)), m_startAfter(new QCheckBox(tr("Start it when it is created"), this)),
      m_status(new QLabel(this)), m_create(nullptr), m_install(new QPushButton(this))
{
    setWindowTitle(tr("New Emulator"));
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    m_device->addItem(tr("Loading the device profiles…"));
    m_device->setEnabled(false);
    m_device->setMinimumContentsLength(28);
    form->addRow(tr("Device:"), m_device);
    auto *imageRow = new QHBoxLayout;
    imageRow->addWidget(m_image, 1);
    imageRow->addWidget(m_install);
    m_install->setAutoDefault(false);
    m_install->hide();
    form->addRow(tr("System image:"), imageRow);
    m_name->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[A-Za-z0-9._-]{1,64}")), m_name));
    form->addRow(tr("Name:"), m_name);
    m_ram->setRange(0, 16384);
    m_ram->setSingleStep(512);
    m_ram->setSuffix(tr(" MB"));
    m_ram->setSpecialValueText(tr("Device default"));
    form->addRow(tr("RAM:"), m_ram);
    m_storage->setRange(0, 256);
    m_storage->setSuffix(tr(" GB"));
    m_storage->setSpecialValueText(tr("Device default"));
    form->addRow(tr("Internal storage:"), m_storage);
    layout->addLayout(form);
    m_startAfter->setChecked(true);
    layout->addWidget(m_startAfter);
    m_status->setWordWrap(true);
    m_status->hide();
    layout->addWidget(m_status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    m_create->setEnabled(false);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_create, &QPushButton::clicked, this, &NewAvdDialog::create);
    connect(m_install, &QPushButton::clicked, this, &NewAvdDialog::installImage);
    connect(m_name, &QLineEdit::textEdited, this, [this] {
        m_nameEdited = true;
        validate();
    });
    connect(m_device, &QComboBox::currentIndexChanged, this, &NewAvdDialog::suggestName);
    connect(m_image, &QComboBox::currentIndexChanged, this, &NewAvdDialog::suggestName);

    fillImages();
    AndroidEmulators::runAvdManager(this, m_tools.avdmanager, m_tools.javaHome, {QStringLiteral("list"), QStringLiteral("device")},
                                    [this](int code, const QString &out) {
                                        const QList<QPair<QString, QString>> devices = code == 0 ? AndroidEmulators::parseDevices(out) : QList<QPair<QString, QString>>();
                                        m_device->clear();
                                        if (devices.isEmpty()) {
                                            m_device->addItem(tr("No device profiles"));
                                            setStatus(m_status, tr("avdmanager did not list the device profiles: %1").arg(lastLines(out)), true);
                                            return;
                                        }
                                        // The newest Pixel ("pixel_9", not "pixel_9_pro") first; else a medium phone.
                                        static const QRegularExpression pixel(QStringLiteral("^pixel_(\\d+)$"));
                                        int best = -1, bestN = -1;
                                        for (int i = 0; i < devices.size(); ++i) {
                                            m_device->addItem(devices.at(i).second, devices.at(i).first);
                                            const QRegularExpressionMatch m = pixel.match(devices.at(i).first);
                                            if (m.hasMatch() && m.captured(1).toInt() > bestN) {
                                                bestN = m.captured(1).toInt();
                                                best = i;
                                            } else if (best < 0 && devices.at(i).first == QLatin1String("medium_phone")) {
                                                best = i;
                                            }
                                        }
                                        m_devicesListed = true;
                                        m_device->setEnabled(true);
                                        m_device->setCurrentIndex(qMax(0, best));
                                        suggestName();
                                    });
}

void NewAvdDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && !m_imageToInstall.isEmpty())
        fillImages(); // back from the terminal where sdkmanager installed the image
}

void NewAvdDialog::fillImages()
{
    const QString keep = m_image->currentData().toString();
    m_image->clear();
    struct Image {
        int api;
        QString path, label;
    };
    QList<Image> images;
    int newestPlatform = 0;
    static const QRegularExpression api(QStringLiteral("android-(\\d+)"));
    for (const AndroidSdk::Package &p : AndroidSdk::packages(m_tools.sdk)) {
        const QRegularExpressionMatch m = api.match(p.path);
        if (p.path.startsWith(QLatin1String("platforms;")) && m.hasMatch())
            newestPlatform = qMax(newestPlatform, m.captured(1).toInt());
        if (!p.path.startsWith(QLatin1String("system-images;")) || !m.hasMatch())
            continue;
        images.append({m.captured(1).toInt(), p.path, tr("Android API %1 · %2").arg(m.captured(1), p.name.isEmpty() ? p.path.section(QLatin1Char(';'), 2) : p.name)});
    }
    std::sort(images.begin(), images.end(), [](const Image &a, const Image &b) { return a.api != b.api ? a.api > b.api : a.path < b.path; });
    for (const Image &i : std::as_const(images)) {
        m_image->addItem(i.label, i.path);
        m_image->setItemData(m_image->count() - 1, i.path, Qt::ToolTipRole);
    }
    if (const int at = m_image->findData(keep); at >= 0)
        m_image->setCurrentIndex(at);
    m_image->setEnabled(!images.isEmpty());

    // No image yet (or no emulator to run one): sdkmanager installs both in the terminal.
    const QList<AndroidSdk::Package> installed = AndroidSdk::packages(m_tools.sdk);
    QStringList missing;
    if (images.isEmpty())
        missing << AndroidEmulators::imageFor(newestPlatform > 0 ? newestPlatform : 36);
    if (!AndroidSdk::hasPackage(installed, QStringLiteral("emulator")))
        missing << QStringLiteral("emulator");
    m_imageToInstall = missing.join(QLatin1Char(' '));
    if (images.isEmpty())
        m_image->addItem(tr("No system image installed"));
    m_install->setVisible(!missing.isEmpty());
    m_install->setText(images.isEmpty() ? tr("Install Android %1…").arg(newestPlatform > 0 ? newestPlatform : 36) : tr("Install the Emulator…"));
    m_install->setToolTip(tr("Install %1 with sdkmanager in the terminal (about 1–2 GB for a system image)").arg(missing.join(QStringLiteral(", "))));
    suggestName();
}

void NewAvdDialog::installImage()
{
    const QString sdkmanager = AndroidSdk::tool(m_tools.sdk, QStringLiteral("sdkmanager"));
    if (sdkmanager.isEmpty()) {
        emit sdkRequested();
        return;
    }
    QStringList words{JvmTools::shellQuote(sdkmanager)};
    for (const QString &p : m_imageToInstall.split(QLatin1Char(' '), Qt::SkipEmptyParts))
        words << JvmTools::shellQuote(p); // the ';' must not reach the shell
    emit runCommand(words.join(QLatin1Char(' ')));
    setStatus(m_status, tr("sdkmanager runs in the terminal (accept its licence there if it asks). This list updates when you come back."), false);
}

void NewAvdDialog::suggestName()
{
    if (!m_nameEdited) {
        const QString device = m_device->currentData().toString();
        static const QRegularExpression api(QStringLiteral("android-(\\d+)"));
        const QRegularExpressionMatch m = api.match(m_image->currentData().toString());
        QString base = device.isEmpty() ? QStringLiteral("Emulator") : m_device->currentText().section(QStringLiteral(" ("), 0, 0);
        if (m.hasMatch())
            base += QStringLiteral(" API ") + m.captured(1);
        base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("_"));
        QString name = base;
        for (int n = 2; m_taken.contains(name, Qt::CaseInsensitive); ++n)
            name = base + QLatin1Char('_') + QString::number(n);
        m_name->setText(name);
    }
    validate();
}

void NewAvdDialog::validate()
{
    const QString name = m_name->text();
    QString problem;
    if (m_taken.contains(name, Qt::CaseInsensitive))
        problem = tr("An emulator named %1 exists already").arg(name);
    if (!problem.isEmpty())
        setStatus(m_status, problem, true);
    else if (m_status->text().startsWith(tr("An emulator named %1 exists already").section(QLatin1Char('%'), 0, 0)))
        setStatus(m_status, QString(), false);
    m_create->setEnabled(!m_busy && m_devicesListed && m_image->isEnabled() && !name.isEmpty() && problem.isEmpty());
}

void NewAvdDialog::create()
{
    const QString name = m_name->text();
    const QString image = m_image->currentData().toString();
    m_busy = true;
    validate();
    setStatus(m_status, tr("Creating %1…").arg(name), false);
    const QStringList args{QStringLiteral("create"), QStringLiteral("avd"), QStringLiteral("-n"), name, QStringLiteral("-k"), image,
                           QStringLiteral("-d"), m_device->currentData().toString()};
    AndroidEmulators::runAvdManager(this, m_tools.avdmanager, m_tools.javaHome, args, [this, name](int code, const QString &out) {
        m_busy = false;
        const AndroidEmulators::Avd a = AndroidEmulators::details(name);
        if (code != 0 || a.folder.isEmpty()) {
            setStatus(m_status, tr("avdmanager could not create it: %1").arg(lastLines(out)), true);
            validate();
            return;
        }
        // What Android Studio's Device Manager sets and avdmanager does not: the computer's keyboard types into the
        // emulator, the GPU draws it.
        QList<QPair<QString, QString>> config{{QStringLiteral("hw.keyboard"), QStringLiteral("yes")},
                                              {QStringLiteral("hw.gpu.enabled"), QStringLiteral("yes")},
                                              {QStringLiteral("hw.gpu.mode"), QStringLiteral("auto")}};
        if (m_ram->value() > 0)
            config.append({QStringLiteral("hw.ramSize"), QStringLiteral("%1M").arg(m_ram->value())});
        if (m_storage->value() > 0)
            config.append({QStringLiteral("disk.dataPartition.size"), QStringLiteral("%1G").arg(m_storage->value())});
        AndroidEmulators::setConfig(a.folder, config);
        emit created(name, m_startAfter->isChecked());
        accept();
    });
}
