#include "android/AndroidSdkDialog.h"

#include "android/AndroidProject.h"
#include "android/AndroidSdk.h"
#include "dialogs/FileDialogs.h"
#include "filesystem/FileManager.h"
#include "jvm/JvmTools.h"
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
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>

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
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);
    m_hint->setOpenExternalLinks(true);
    m_hint->setTextFormat(Qt::RichText);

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
    QPushButton *other = buttons->addButton(tr("Use Another SDK…"), QDialogButtonBox::ActionRole);
    other->setToolTip(tr("Choose an SDK folder and write it to this project's local.properties (sdk.dir)"));
    other->setEnabled(!m_root.isEmpty());
    QPushButton *refresh = buttons->addButton(tr("Refresh"), QDialogButtonBox::ActionRole);
    connect(m_installMissing, &QPushButton::clicked, this, [this] { install(m_missing); });
    connect(m_licences, &QPushButton::clicked, this, [this] {
        emit runCommand(JvmTools::shellQuote(m_sdkmanager) + QStringLiteral(" --licenses"));
    });
    connect(other, &QPushButton::clicked, this, &AndroidSdkDialog::useAnotherSdk);
    connect(refresh, &QPushButton::clicked, this, &AndroidSdkDialog::populate);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_where);
    layout->addWidget(m_needs);
    layout->addWidget(m_list, 1);
    layout->addLayout(row);
    layout->addWidget(m_hint);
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
        m_where->setText(tr("No Android SDK found: QODE looked at local.properties (sdk.dir), ANDROID_HOME, ANDROID_SDK_ROOT, "
                            "Android Studio's settings and %1.")
                             .arg(QDir::toNativeSeparators(QDir::homePath() + QStringLiteral("/Android/Sdk"))));
    } else {
        m_where->setText(tr("Android SDK: %1 (from %2)").arg(QDir::toNativeSeparators(m_sdk), source));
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
        if (p.obsolete)
            it->setText(0, it->text(0) + tr(" (obsolete)"));
    }
    m_list->expandAll();

    // Hints and buttons.
    QStringList hints;
    const bool canInstall = !m_sdkmanager.isEmpty();
    if (!m_sdk.isEmpty() && !canInstall)
        hints << tr("sdkmanager is missing: install the Android SDK Command-line Tools (Android Studio: Settings > Languages & "
                    "Frameworks > Android SDK > SDK Tools), or unpack them from "
                    "<a href='https://developer.android.com/studio#command-line-tools-only'>developer.android.com</a> into "
                    "%1.")
                     .arg(html(QDir::toNativeSeparators(m_sdk + QStringLiteral("/cmdline-tools/latest"))));
    else if (m_sdk.isEmpty())
        hints << tr("Install Android Studio, or the <a href='https://developer.android.com/studio#command-line-tools-only'>"
                    "command-line tools</a> alone, then press Refresh.");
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
    const QString file = m_root + QStringLiteral("/local.properties");
    const QString line = QStringLiteral("sdk.dir=") + AndroidSdk::propertiesValue(dir);
    if (QMessageBox::question(this, tr("Android SDK"),
                              tr("Write this line to the project's local.properties?\n\n%1\n\nGradle and QODE then use this SDK for the "
                                 "project. The file is machine-specific and normally kept out of git.")
                                  .arg(line))
        != QMessageBox::Yes)
        return;
    QString text;
    if (QFileInfo::exists(file) && !FileManager::readText(file, &text)) {
        QMessageBox::warning(this, tr("Android SDK"), tr("Cannot read %1.").arg(QDir::toNativeSeparators(file)));
        return;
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
        return;
    }
    emit sdkChanged();
    populate();
}
