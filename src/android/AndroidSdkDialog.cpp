#include "android/AndroidSdkDialog.h"

#include "android/AndroidProject.h"
#include "android/AndroidSdk.h"
#include "android/AndroidSdkInstaller.h"
#include "dialogs/FileDialogs.h"
#include "filesystem/FileManager.h"
#include "jvm/JvmTools.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QString category(const QString &path)
{
    const QString head = path.section(QLatin1Char(';'), 0, 0);
    static const QMap<QString, QString> names = {
        {QStringLiteral("platforms"), QStringLiteral("SDK Platforms")},
        {QStringLiteral("build-tools"), QStringLiteral("Build Tools")},
        {QStringLiteral("platform-tools"), QStringLiteral("Platform Tools (adb)")},
        {QStringLiteral("cmdline-tools"), QStringLiteral("Command-line Tools (sdkmanager)")},
        {QStringLiteral("emulator"), QStringLiteral("Emulator")},
        {QStringLiteral("system-images"), QStringLiteral("System Images")},
        {QStringLiteral("ndk"), QStringLiteral("NDK")},
        {QStringLiteral("cmake"), QStringLiteral("CMake")},
        {QStringLiteral("sources"), QStringLiteral("Sources")},
    };
    return names.value(head, QStringLiteral("Other"));
}

QString html(const QString &s)
{
    return s.toHtmlEscaped();
}

} // namespace

AndroidSdkDialog::AndroidSdkDialog(const QString &projectRoot, QWidget *parent)
    : QDialog(parent)
    , m_root(projectRoot)
{
    setWindowTitle(tr("Android SDK"));
    resize(760, 520);
    m_where = new QLabel(this);
    m_where->setWordWrap(true);
    m_where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_needs = new QLabel(this);
    m_needs->setWordWrap(true);
    m_needs->setTextFormat(Qt::RichText);
    m_list = new QTreeWidget(this);
    m_list->setHeaderLabels({tr("Package"), tr("Version"), tr("sdkmanager name")});
    m_list->setUniformRowHeights(true);
    // The package's name whole, the sdkmanager name takes the rest (elided, also in its tooltip); a scroll bar when narrow.
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setStretchLastSection(true);
    m_list->setMinimumHeight(160); // the list is the dialog: it never shrinks to a row when the dialog is made small
    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);
    m_hint->setOpenExternalLinks(true);
    m_hint->setTextFormat(Qt::RichText);
    m_stage = new QLabel(this);
    m_stage->hide();
    m_progress = new QProgressBar(this);
    m_progress->setTextVisible(false);
    m_progress->hide();

    m_package = new QLineEdit(this);
    m_package->setPlaceholderText(tr("Packages to install, e.g. platforms;android-36 build-tools;36.0.0 emulator"));
    m_package->setClearButtonEnabled(true);
    m_installPackage = new QPushButton(tr("Install"), this);
    m_installPackage->setToolTip(tr("Run sdkmanager with these packages in the terminal (separate them with spaces)"));
    connect(m_installPackage, &QPushButton::clicked, this, [this] {
        const QStringList pkgs = m_package->text().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (!pkgs.isEmpty())
            install(pkgs);
    });
    connect(m_package, &QLineEdit::returnPressed, m_installPackage, &QPushButton::click);
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        if (!it->text(2).isEmpty())
            m_package->setText(it->text(2));
    });
    auto *row = new QHBoxLayout;
    row->addWidget(m_package, 1);
    row->addWidget(m_installPackage);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_installMissing = buttons->addButton(tr("Install Missing"), QDialogButtonBox::ActionRole);
    m_installMissing->setToolTip(tr("Run sdkmanager in the terminal for the packages this project needs"));
    m_licences = buttons->addButton(tr("Accept Licences…"), QDialogButtonBox::ActionRole);
    m_licences->setToolTip(tr("Run sdkmanager --licenses in the terminal, where you read and answer each licence"));
    m_setUp = buttons->addButton(tr("Download Command-line Tools…"), QDialogButtonBox::ActionRole);
    m_setUp->setToolTip(tr("Download Google's Android SDK Command-line Tools (sdkmanager), then install the rest with it"));
    m_other = buttons->addButton(tr("Use Another SDK…"), QDialogButtonBox::ActionRole);
    m_other->setToolTip(tr("Choose an SDK folder for this project or all projects (QODE's settings), or write it to local.properties"));
    m_forget = buttons->addButton(tr("Forget Choice"), QDialogButtonBox::ActionRole);
    m_forget->setToolTip(tr("Stop using the SDK chosen in QODE and look for one as usual"));
    QPushButton *refresh = buttons->addButton(tr("Refresh"), QDialogButtonBox::ActionRole);
    connect(m_installMissing, &QPushButton::clicked, this, [this] { install(m_missing); });
    connect(m_licences, &QPushButton::clicked, this, [this] {
        emit runCommand(JvmTools::shellQuote(m_sdkmanager) + QStringLiteral(" --licenses"));
    });
    connect(m_setUp, &QPushButton::clicked, this, &AndroidSdkDialog::setUpSdk);
    connect(m_other, &QPushButton::clicked, this, &AndroidSdkDialog::useAnotherSdk);
    connect(m_forget, &QPushButton::clicked, this, &AndroidSdkDialog::forgetChoice);
    connect(refresh, &QPushButton::clicked, this, &AndroidSdkDialog::populate);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_where);
    layout->addWidget(m_needs);
    layout->addWidget(m_list, 1);
    layout->addLayout(row);
    layout->addWidget(m_hint);
    layout->addWidget(m_stage);
    layout->addWidget(m_progress);
    layout->addWidget(buttons);
    populate();
}

void AndroidSdkDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && isActiveWindow())
        populate(); // back from the terminal where sdkmanager ran
}

void AndroidSdkDialog::populate()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QString source;
    m_sdk = AndroidSdk::root(m_root, &source);
    m_sdkmanager = AndroidSdk::tool(m_sdk, QStringLiteral("sdkmanager"));
    const QList<AndroidSdk::Package> installed = AndroidSdk::packages(m_sdk);

    if (m_sdk.isEmpty()) {
        m_where->setText(tr("No Android SDK found: QODE looked at local.properties (sdk.dir), its own setting, ANDROID_HOME, "
                            "ANDROID_SDK_ROOT, Android Studio's settings and %1.")
                             .arg(QDir::toNativeSeparators(AndroidSdkInstaller::defaultRoot())));
    } else {
        QString where = tr("Android SDK: %1 (from %2)").arg(QDir::toNativeSeparators(m_sdk), source);
        if (!AndroidSdk::gradleSeesSource(source))
            where += QLatin1Char('\n')
                     + tr("Gradle does not look there by itself: QODE sets ANDROID_HOME to it for new terminals, Gradle tasks and "
                          "language servers.");
        m_where->setText(where);
    }

    // What the build needs.
    m_missing.clear();
    const AndroidProject project = AndroidProject::detect(m_root);
    if (project.isValid()) {
        QStringList rows;
        auto mark = [&t](bool ok) {
            return ok ? QStringLiteral("<span style='color:%1'>✓</span>").arg(t.success.name())
                      : QStringLiteral("<span style='color:%1'>✗</span>").arg(t.danger.name());
        };
        for (const QString &pkg : project.sdkPackages()) {
            const bool ok = AndroidSdk::hasPackage(installed, pkg);
            if (!ok)
                m_missing << pkg;
            QStringList users;
            for (const AndroidProject::Module &m : project.modules()) {
                const bool usesIt = AndroidProject::platformPackage(m.compileSdk.value, m.compileSdkExtension) == pkg
                                    || QStringLiteral("build-tools;") + m.buildTools.value == pkg || QStringLiteral("ndk;") + m.ndk.value == pkg;
                if (usesIt)
                    users << m.path;
            }
            rows << QStringLiteral("%1 <code>%2</code> <span style='color:%3'>(%4)</span>")
                        .arg(mark(ok), html(pkg), t.textMuted.name(), html(users.join(QStringLiteral(", "))));
        }
        const bool adb = AndroidSdk::hasPackage(installed, QStringLiteral("platform-tools"));
        rows << QStringLiteral("%1 <code>platform-tools</code> <span style='color:%2'>(%3)</span>")
                    .arg(mark(adb), t.textMuted.name(), html(tr("adb: run and debug on a device")));
        if (!adb)
            m_missing << QStringLiteral("platform-tools");
        m_needs->setText(tr("This project needs:") + QStringLiteral("<br>") + rows.join(QStringLiteral("<br>")));
        m_needs->show();
    } else {
        m_needs->hide();
    }

    // Installed packages, grouped.
    m_list->clear();
    QMap<QString, QTreeWidgetItem *> groups;
    for (const AndroidSdk::Package &p : installed) {
        const QString cat = category(p.path);
        QTreeWidgetItem *&g = groups[cat];
        if (!g) {
            g = new QTreeWidgetItem(m_list, {cat});
            QFont f = g->font(0);
            f.setBold(true);
            g->setFont(0, f);
        }
        auto *it = new QTreeWidgetItem(g, {p.name.isEmpty() ? p.path : p.name, p.version, p.path});
        it->setToolTip(0, QDir::toNativeSeparators(p.folder));
        it->setToolTip(2, p.path);
        if (p.obsolete)
            it->setText(0, it->text(0) + tr(" (obsolete)"));
    }
    m_list->expandAll();

    // Hints and buttons.
    QStringList hints;
    const bool canInstall = !m_sdkmanager.isEmpty();
    if (!m_sdk.isEmpty() && !canInstall)
        hints << tr("sdkmanager is missing. Download Command-line Tools… puts Google's Command-line Tools into %1 (Android "
                    "Studio: Settings > Languages & Frameworks > Android SDK > SDK Tools does the same).")
                     .arg(html(QDir::toNativeSeparators(m_sdk + QStringLiteral("/cmdline-tools/latest"))));
    else if (m_sdk.isEmpty())
        hints << tr("Download Command-line Tools… sets up an SDK in %1 without Android Studio (about 180 MB from dl.google.com), "
                    "then sdkmanager installs platform-tools, a platform and the build tools. Installing Android Studio works too.")
                     .arg(html(QDir::toNativeSeparators(AndroidSdkInstaller::defaultRoot())));
    if (!m_sdk.isEmpty() && !AndroidSdk::licencesAccepted(m_sdk))
        hints << QStringLiteral("<span style='color:%1'>%2</span>")
                     .arg(t.warning.name(), tr("The SDK licence has not been accepted yet: sdkmanager and Gradle install nothing until it is "
                                               "(Accept Licences…)."));
    if (canInstall)
        hints << QStringLiteral("<span style='color:%1'>%2</span>")
                     .arg(t.textMuted.name(), tr("Once the licences are accepted, Gradle also downloads a missing platform or build "
                                                 "tools by itself during a build. sdkmanager runs on the project's JDK (17 or newer)."));
    m_hint->setText(hints.join(QStringLiteral("<br>")));
    m_installMissing->setEnabled(canInstall && !m_missing.isEmpty());
    m_installMissing->setText(m_missing.isEmpty() ? tr("Install Missing") : tr("Install Missing (%1)").arg(m_missing.size()));
    m_installPackage->setEnabled(canInstall);
    m_package->setEnabled(canInstall);
    m_licences->setEnabled(canInstall);
    const bool busy = m_installer && m_installer->isRunning();
    m_setUp->setVisible(!canInstall);
    m_setUp->setEnabled(!busy);
    m_other->setEnabled(!busy);
    m_forget->setVisible(!SettingsManager::instance().androidSdk().isEmpty());
    m_forget->setEnabled(!busy);
}

void AndroidSdkDialog::install(const QStringList &packages)
{
    if (m_sdkmanager.isEmpty() || packages.isEmpty())
        return;
    QStringList words{JvmTools::shellQuote(m_sdkmanager)};
    for (const QString &p : packages)
        words << JvmTools::shellQuote(p); // "platforms;android-37.0": the ';' must not reach the shell
    emit runCommand(words.join(QLatin1Char(' ')));
}

void AndroidSdkDialog::useAnotherSdk()
{
    const QString dir = FileDialogs::getExistingDirectory(this, tr("Android SDK Folder"), m_sdk.isEmpty() ? QDir::homePath() : m_sdk);
    if (dir.isEmpty())
        return;
    bool looksLikeSdk = false;
    for (const char *d : {"platforms", "platform-tools", "cmdline-tools", "build-tools"})
        looksLikeSdk = looksLikeSdk || QFileInfo(dir + QLatin1Char('/') + QLatin1String(d)).isDir();
    if (!looksLikeSdk) {
        QMessageBox::warning(this, tr("Android SDK"), tr("%1 does not look like an Android SDK: it has none of platforms/, platform-tools/, "
                                                         "cmdline-tools/ or build-tools/.")
                                                          .arg(QDir::toNativeSeparators(dir)));
        return;
    }
    // QODE's setting reaches Gradle as ANDROID_HOME, which Gradle reads only when local.properties names no SDK.
    const QString pinned = AndroidSdk::localPropertiesSdk(m_root);
    // Paths in these questions go on a line of their own: inside a sentence, Qt's line breaking split a Windows path
    // after "C:".
    QMessageBox box(QMessageBox::Question, tr("Android SDK"), tr("%1\n\nUse this SDK for…").arg(QDir::toNativeSeparators(dir)), QMessageBox::Cancel, this);
    QString info = tr("This project / All projects: kept in QODE's settings, nothing is written into the project. QODE hands the "
                      "SDK to Gradle as ANDROID_HOME (new terminals, Gradle tasks, language servers).");
    if (!m_root.isEmpty())
        info += QStringLiteral("\n\n") + tr("local.properties: sdk.dir in the project's local.properties, as Android Studio does. The file "
                                            "is machine-specific and normally kept out of git.");
    if (!pinned.isEmpty())
        info += QStringLiteral("\n\n") + tr("This project's local.properties names %1, which Gradle reads first: a choice in QODE's "
                                            "settings does not change this project's builds.")
                                             .arg(QDir::toNativeSeparators(pinned));
    box.setInformativeText(info);
    QPushButton *project = m_root.isEmpty() || !pinned.isEmpty() ? nullptr : box.addButton(tr("This Project"), QMessageBox::AcceptRole);
    QPushButton *all = box.addButton(tr("All Projects"), QMessageBox::AcceptRole);
    QPushButton *file = m_root.isEmpty() ? nullptr : box.addButton(tr("local.properties"), QMessageBox::AcceptRole);
    box.setDefaultButton(project ? project : (file && !pinned.isEmpty() ? file : all));
    box.exec();
    QAbstractButton *clicked = box.clickedButton();
    if (project && clicked == project) {
        SettingsManager::instance().setAndroidSdk(dir, true);
    } else if (clicked == all) {
        SettingsManager::instance().setAndroidSdk(dir, false);
    } else if (file && clicked == file) {
        if (!writeLocalProperties(dir))
            return;
    } else {
        return;
    }
    emit sdkChanged();
    populate();
}

bool AndroidSdkDialog::writeLocalProperties(const QString &dir)
{
    const QString file = m_root + QStringLiteral("/local.properties");
    const QString line = QStringLiteral("sdk.dir=") + AndroidSdk::propertiesValue(dir);
    QString text;
    if (QFileInfo::exists(file) && !FileManager::readText(file, &text)) {
        QMessageBox::warning(this, tr("Android SDK"), tr("Cannot read %1.").arg(QDir::toNativeSeparators(file)));
        return false;
    }
    static const QRegularExpression existing(QStringLiteral(R"(^[ \t]*sdk\.dir[ \t]*[=:].*$)"), QRegularExpression::MultilineOption);
    const auto m = existing.match(text);
    if (m.hasMatch()) {
        text.replace(m.capturedStart(), m.capturedLength(), line); // not replace(regex, …): a Windows path's '\\' is no back-reference
    } else {
        if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
            text += QLatin1Char('\n');
        text += line + QLatin1Char('\n');
    }
    QString error;
    if (!FileManager::writeText(file, text, &error)) {
        QMessageBox::warning(this, tr("Android SDK"), error);
        return false;
    }
    return true;
}

void AndroidSdkDialog::forgetChoice()
{
    SettingsManager &settings = SettingsManager::instance();
    const QString chosen = settings.androidSdk();
    if (chosen.isEmpty())
        return;
    const bool forProject = settings.androidSdkIsProjects();
    if (QMessageBox::question(this, tr("Android SDK"),
                              (forProject ? tr("Stop using this SDK for this project?\n\n%1") : tr("Stop using this SDK for all projects?\n\n%1"))
                                      .arg(QDir::toNativeSeparators(chosen))
                                  + QStringLiteral("\n\n")
                                  + tr("QODE then looks for an SDK as usual (local.properties, ANDROID_HOME, Android Studio's settings, "
                                       "the default folder). The SDK folder itself stays."))
        != QMessageBox::Yes)
        return;
    settings.setAndroidSdk(QString(), forProject);
    emit sdkChanged();
    populate();
}

void AndroidSdkDialog::setUpSdk()
{
    // Into the SDK that lacks sdkmanager, else the default folder (or one the user picks).
    QString target = m_sdk.isEmpty() ? AndroidSdkInstaller::defaultRoot() : m_sdk;
    QMessageBox box(QMessageBox::Question, tr("Download Command-line Tools"),
                    tr("Download Google's Android SDK Command-line Tools into this folder?\n\n%1")
                        .arg(QDir::toNativeSeparators(target + QStringLiteral("/cmdline-tools/latest"))),
                    QMessageBox::Cancel, this);
    box.setInformativeText(tr("About 180 MB from dl.google.com, checked against the SHA-1 Google publishes. Afterwards QODE runs "
                              "sdkmanager in the terminal to install platform-tools (adb), a platform and the build tools; read and "
                              "accept the licences there. sdkmanager needs Java 17 or newer.\n\nThe Android SDK is subject to "
                              "Google's Android Software Development Kit License Agreement."));
    QPushButton *go = box.addButton(tr("Download"), QMessageBox::AcceptRole);
    QPushButton *elsewhere = m_sdk.isEmpty() ? box.addButton(tr("Other Folder…"), QMessageBox::ActionRole) : nullptr;
    box.setDefaultButton(go);
    box.exec();
    if (elsewhere && box.clickedButton() == elsewhere) {
        const QString dir = FileDialogs::getExistingDirectory(this, tr("Folder for the Android SDK"), QDir::homePath());
        if (dir.isEmpty())
            return;
        if (!QDir(dir).isEmpty() && !QFileInfo(dir + QStringLiteral("/platforms")).isDir()
            && QMessageBox::question(this, tr("Download Command-line Tools"),
                                     tr("%1 is not empty and holds no SDK. Put the SDK there anyway?").arg(QDir::toNativeSeparators(dir)))
                   != QMessageBox::Yes)
            return;
        target = dir;
    } else if (box.clickedButton() != go) {
        return;
    }
    if (!m_installer) {
        m_installer = new AndroidSdkInstaller(this);
        connect(m_installer, &AndroidSdkInstaller::stageChanged, m_stage, &QLabel::setText);
        connect(m_installer, &AndroidSdkInstaller::progress, this, [this](qint64 done, qint64 total) {
            if (total < 0) {
                m_progress->hide();
                return;
            }
            m_progress->show();
            if (total > 0) {
                m_progress->setRange(0, 1000);
                m_progress->setValue(int(done * 1000 / total));
            } else {
                m_progress->setRange(0, 0);
            }
        });
        connect(m_installer, &AndroidSdkInstaller::finished, this, &AndroidSdkDialog::setUpFinished);
        connect(m_installer, &AndroidSdkInstaller::failed, this, [this](const QString &error) {
            m_stage->hide();
            populate();
            if (error != AndroidSdkInstaller::tr("Cancelled"))
                QMessageBox::warning(this, tr("Download Command-line Tools"), error);
        });
    }
    m_stage->show();
    m_installer->start(target);
    populate();
}

void AndroidSdkDialog::setUpFinished(const QString &sdk)
{
    m_stage->hide();
    // An SDK in a folder QODE would not find by itself becomes QODE's choice for all projects.
    if (!Platform::samePath(AndroidSdk::root(m_root), sdk) && AndroidSdk::localPropertiesSdk(m_root).isEmpty())
        SettingsManager::instance().setAndroidSdk(sdk, false);
    emit sdkChanged();
    populate();
    const QString sdkmanager = AndroidSdk::tool(sdk, QStringLiteral("sdkmanager")); // the new SDK's, even when local.properties names another
    if (sdkmanager.isEmpty())
        return;
    // First sdkmanager run: adb, the platforms the project compiles against (else the newest), the newest build tools.
    QStringList packages{QStringLiteral("platform-tools")};
    const AndroidProject project = AndroidProject::detect(m_root);
    const QList<AndroidSdk::Package> installed = AndroidSdk::packages(sdk);
    for (const QString &pkg : project.sdkPackages())
        if (!AndroidSdk::hasPackage(installed, pkg))
            packages << pkg;
    if (!project.isValid() && !m_installer->latestPlatform().isEmpty())
        packages << m_installer->latestPlatform();
    const bool pinsBuildTools = std::any_of(packages.cbegin(), packages.cend(), [](const QString &p) { return p.startsWith(QLatin1String("build-tools;")); });
    if (!pinsBuildTools && !m_installer->latestBuildTools().isEmpty())
        packages << m_installer->latestBuildTools();
    packages.erase(std::remove_if(packages.begin(), packages.end(), [&installed](const QString &p) { return AndroidSdk::hasPackage(installed, p); }),
                   packages.end());
    if (packages.isEmpty())
        return;
    if (QMessageBox::question(this, tr("Android SDK"),
                              tr("The Command-line Tools are in place. Install these packages now with sdkmanager in the terminal?\n\n%1\n\n"
                                 "sdkmanager shows each licence there first: type y to accept.")
                                  .arg(packages.join(QLatin1Char('\n'))))
        != QMessageBox::Yes)
        return;
    QStringList words{JvmTools::shellQuote(sdkmanager)};
    for (const QString &p : std::as_const(packages))
        words << JvmTools::shellQuote(p);
    emit runCommand(words.join(QLatin1Char(' ')));
}

void AndroidSdkDialog::reject()
{
    if (m_installer && m_installer->isRunning()) {
        if (QMessageBox::question(this, tr("Android SDK"), tr("Cancel the download of the Command-line Tools?")) != QMessageBox::Yes)
            return;
        m_installer->cancel();
    }
    QDialog::reject();
}
