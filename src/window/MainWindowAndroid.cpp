#include "MainWindow.h"

#include "android/AndroidAppDebug.h"
#include "android/AndroidBar.h"
#include "android/AndroidDevices.h"
#include "android/AndroidEmulators.h"
#include "android/AndroidProject.h"
#include "android/AndroidRunner.h"
#include "android/LogCalls.h"
#include "android/Logcat.h"
#include "android/LogcatPanel.h"
#include "android/AndroidSdk.h"
#include "android/AndroidSdkDialog.h"
#include "debug/DebugPanel.h"
#include "debug/DebugSession.h"
#include "dialogs/RunConfigDialog.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "explorer/FileIcons.h"
#include "explorer/ProjectExplorer.h"
#include "filesystem/FileManager.h"
#include "gradle/GradleBuildView.h"
#include "gradle/GradleEvents.h"
#include "gradle/GradlePanel.h"
#include "jvm/JvmTools.h"
#include "platform/Platform.h"
#include "project/JvmProject.h"
#include "project/ProjectFiles.h"
#include "spring/SpringLogView.h"
#include "tasks/TasksPanel.h"
#include "terminal/ProblemScanner.h"
#include "project/ProjectManager.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDateTime>
#include <QDirIterator>
#include <QLocale>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTime>
#include <QTimer>
#include <QToolBar>

#include <utility>
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QStatusBar>
#include <QToolButton>

// --- Project > Android SDK… --------------------------------------------------------------------------------------------

void MainWindow::createAndroidActions()
{
    m_androidSdkAct = new QAction(tr("Android SDK…"), this);
    m_androidSdkAct->setToolTip(tr("The Android SDK this project uses, its installed packages and the ones the build needs"));
    connect(m_androidSdkAct, &QAction::triggered, this, &MainWindow::showAndroidSdk);
    m_logcatAct = new QAction(tr("Logcat"), this);
    m_logcatAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_L));
    m_logcatAct->setToolTip(tr("The Android app's log on the device, and what Run printed (Ctrl+Alt+L)"));
    m_logcatAct->setEnabled(false);
    Icons::bind(m_logcatAct, QStringLiteral(":/new-icons/scroll-text.svg"));
    connect(m_logcatAct, &QAction::triggered, this, &MainWindow::toggleLogcat);
    m_composePreviewAct = new QAction(tr("Compose Preview"), this);
    m_composePreviewAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_V));
    m_composePreviewAct->setToolTip(tr("The @Preview functions of the Kotlin file in the editor, drawn after each build (Ctrl+Alt+V)"));
    m_composePreviewAct->setEnabled(false);
    Icons::bind(m_composePreviewAct, QStringLiteral(":/new-icons/image.svg"));
    connect(m_composePreviewAct, &QAction::triggered, this, &MainWindow::toggleComposePreview);
    m_androidCheckAct = new QAction(tr("Check Android Build on Save"), this);
    m_androidCheckAct->setCheckable(true);
    m_androidCheckAct->setEnabled(false);
    m_androidCheckAct->setToolTip(tr("After a save in an Android project, compile the app in the background and show its errors in the editor "
                                     "and Tasks > Problems (Kotlin, Java, resources, the manifest)"));
    m_androidCheckAct->setChecked(SettingsManager::instance().androidBuildCheck());
    m_androidLintAct = new QAction(tr("Run Android Lint"), this);
    m_androidLintAct->setEnabled(false);
    m_androidLintAct->setToolTip(tr("Run Android lint on the app's variant in the terminal; its findings show in Tasks > Problems and the editor"));
    Icons::bind(m_androidLintAct, QStringLiteral(":/new-icons/list-checks.svg"));
    m_androidLintBaselineAct = new QAction(tr("Create Android Lint Baseline…"), this);
    m_androidLintBaselineAct->setEnabled(false);
    m_androidLintBaselineAct->setToolTip(tr("Record today's lint findings in lint-baseline.xml so lint reports only new ones"));
    m_androidSignedAct = new QAction(tr("Generate Signed Bundle / APK…"), this);
    m_androidSignedAct->setEnabled(false);
    m_androidSignedAct->setToolTip(tr("Build the app's release bundle (AAB) or APK signed with your key, without writing the key into the build"));
    connect(m_androidSignedAct, &QAction::triggered, this, &MainWindow::generateSignedBuild);
    m_androidSizeAct = new QAction(tr("Analyze APK / Bundle Size…"), this);
    m_androidSizeAct->setEnabled(false);
    m_androidSizeAct->setToolTip(tr("What the app's newest release build is made of (code by library, resources, native libraries) and what "
                                    "changed since the build before it"));
    connect(m_androidSizeAct, &QAction::triggered, this, [this] { showAndroidBuildSize(); });
    m_androidAppDataAct = new QAction(tr("Inspect App Data…"), this);
    m_androidAppDataAct->setEnabled(false);
    m_androidAppDataAct->setToolTip(tr("Browse and edit the app's SharedPreferences, DataStore files and databases on the device (debug builds)"));
    Icons::bind(m_androidAppDataAct, QStringLiteral(":/new-icons/table.svg"));
    connect(m_androidAppDataAct, &QAction::triggered, this, [this] { showAndroidAppData(); });
    m_androidKeystoreAct = new QAction(tr("New Keystore…"), this);
    m_androidKeystoreAct->setToolTip(tr("Create the key that signs the app's release builds"));
    connect(m_androidKeystoreAct, &QAction::triggered, this, &MainWindow::newAndroidKeystore);
}

void MainWindow::showAndroidSdk()
{
    if (m_androidSdkDialog) {
        m_androidSdkDialog->raise();
        m_androidSdkDialog->activateWindow();
        return;
    }
    auto *dlg = new AndroidSdkDialog(m_projects->hasProject() ? m_projects->root() : QString(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &AndroidSdkDialog::runCommand, this, [this](const QString &line) { runInTerminal(line); });
    connect(dlg, &AndroidSdkDialog::sdkChanged, this, [this] {
        updateJvmStatus(); // also exports ANDROID_HOME for the new SDK
        restartJvmServers(); // the Kotlin server's Gradle import reads sdk.dir / ANDROID_HOME
        statusBar()->showMessage(tr("Android SDK changed: new terminals use it; running ones keep the old ANDROID_HOME."), 8000);
    });
    connect(dlg, &QObject::destroyed, this, [this] {
        if (!m_dying)
            updateJvmStatus(); // packages installed meanwhile
    });
    m_androidSdkDialog = dlg;
    dlg->show();
}

void MainWindow::applyAndroidEnvironment(const QString &root)
{
    // Any open project (Android, React Native, Flutter all build through Gradle's SDK lookup); none: as QODE started.
    QString source;
    const QString sdk = root.isEmpty() ? QString() : AndroidSdk::root(root, &source);
    AndroidSdk::exportRoot(sdk.isEmpty() || AndroidSdk::gradleSeesSource(source) ? QString() : sdk);
}

// --- status bar: AGP and API ---------------------------------------------------------------------------------------------

namespace {

// Problems between the AGP and the rest of the build, for the AGP button's tooltip.
QStringList agpProblems(const AndroidProject &p, const QString &wrapperGradle, QString *neededGradle, const QString &kotlin = QString())
{
    QStringList out;
    const QString agp = p.agp().value;
    if (agp.isEmpty())
        return out;
    const QString minGradle = Agp::minGradle(agp);
    if (!minGradle.isEmpty() && !wrapperGradle.isEmpty() && JvmTools::compareVersions(wrapperGradle, minGradle) < 0) {
        *neededGradle = minGradle;
        out << QObject::tr("AGP %1 needs Gradle %2 or newer; the wrapper has Gradle %3: builds fail.").arg(agp, minGradle, wrapperGradle);
    }
    QSet<QString> told;
    for (const AndroidProject::Module &m : p.modules())
        for (const auto &[what, level] : {std::pair<QString, JvmTools::Found>{QStringLiteral("compileSdk"), m.compileSdk},
                                          std::pair<QString, JvmTools::Found>{QStringLiteral("targetSdk"), m.targetSdk}}) {
            const QString need = Agp::minForApi(level.value);
            const QString key = what + level.value;
            if (need.isEmpty() || told.contains(key) || JvmTools::compareVersions(agp, need) >= 0)
                continue;
            told.insert(key);
            out << QObject::tr("%1 %2 (%3) needs AGP %4 or newer.").arg(what, level.value, m.path, need);
        }
    out << p.composeProblems(kotlin);
    return out;
}

} // namespace

void MainWindow::updateAndroidStatus(const QString &root, const QString &wrapperGradle, int jdkMajor, const QString &kotlin)
{
    if (!m_agpBtn)
        return;
    const AndroidProject p = AndroidProject::detect(root);
    m_agpBtn->setVisible(p.isValid() && !p.agp().isEmpty());
    m_androidApiBtn->setVisible(p.isValid());
    m_androidVariantBtn->setVisible(p.isValid());
    if (!p.isValid())
        return;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    const QIcon robot = Icons::tinted(QStringLiteral(":/new-icons/android.svg"), t.brandAndroid);
    const QString plain = QStringLiteral("QToolButton { padding: 1px 5px; }");
    const QString warned = QStringLiteral("QToolButton { padding: 1px 5px; color: %1; }").arg(t.warning.name());
    auto where = [&root](const JvmTools::Found &f) { return QStringLiteral("%1:%2").arg(QDir(root).relativeFilePath(f.file)).arg(f.line); };
    const QString trademark = QStringLiteral("\n\nAndroid is a trademark of Google LLC.");

    // AGP: its version, checked against the wrapper's Gradle, the JDK and the API levels the modules use.
    if (!p.agp().isEmpty()) {
        QString neededGradle;
        QStringList problems = agpProblems(p, wrapperGradle, &neededGradle, kotlin);
        if (!composePreviewGaps(root).isEmpty())
            problems << (m_composePreviewFailed.isEmpty()
                             ? tr("AGP's Compose Preview task will fail: the Kotlin server's import and the Gradle task list fail with it.")
                             : tr("The Kotlin server's import failed on AGP's Compose Preview task in %1.").arg(m_composePreviewFailed));
        const int java = Agp::minJava(p.agp().value);
        if (jdkMajor > 0 && java > jdkMajor)
            problems << tr("AGP %1 runs on Java %2 or newer; the project JDK is %3.").arg(p.agp().value).arg(java).arg(jdkMajor);
        QStringList tip{tr("Android Gradle plugin %1, declared in %2").arg(p.agp().value, where(p.agp()))};
        const QString minGradle = Agp::minGradle(p.agp().value);
        if (!minGradle.isEmpty())
            tip << tr("Needs Gradle %1+ and Java %2+.").arg(minGradle).arg(java);
        tip << problems;
        tip << (!composePreviewGaps(root).isEmpty() ? tr("Click to fix the Compose Preview task.")
                : neededGradle.isEmpty()            ? tr("Click to open the declaration.")
                                                    : tr("Click to update the Gradle wrapper or open the declaration."));
        m_agpBtn->setText((problems.isEmpty() ? QString() : QStringLiteral("⚠ ")) + QStringLiteral("AGP ") + p.agp().value);
        m_agpBtn->setIcon(robot);
        m_agpBtn->setToolTip(tip.join(QLatin1Char('\n')) + trademark);
        m_agpBtn->setStyleSheet(problems.isEmpty() ? plain : warned);
    }

    // API: the main module's compileSdk; the tooltip lists every module and what the SDK lacks.
    const AndroidProject::Module *main = p.mainModule();
    QString source;
    const QString sdk = AndroidSdk::root(root, &source);
    const QList<AndroidSdk::Package> installed = AndroidSdk::packages(sdk);
    QStringList missing;
    for (const QString &pkg : p.sdkPackages())
        if (!AndroidSdk::hasPackage(installed, pkg))
            missing << pkg;
    QStringList tip;
    for (const AndroidProject::Module &m : p.modules()) {
        QStringList parts;
        if (!m.compileSdk.isEmpty())
            parts << tr("compileSdk %1 (%2)").arg(m.compileSdk.value, where(m.compileSdk));
        if (!m.minSdk.isEmpty())
            parts << tr("minSdk %1").arg(m.minSdk.value);
        if (!m.targetSdk.isEmpty())
            parts << tr("targetSdk %1").arg(m.targetSdk.value);
        tip << QStringLiteral("%1 (%2): %3").arg(m.path, m.kindName(), parts.isEmpty() ? tr("no SDK levels found in the build files") : parts.join(QStringLiteral(", ")));
    }
    const bool warn = sdk.isEmpty() || !missing.isEmpty();
    if (sdk.isEmpty())
        tip << tr("No Android SDK found: builds fail.");
    else
        tip << tr("SDK: %1 (from %2)").arg(QDir::toNativeSeparators(sdk), source);
    if (!sdk.isEmpty() && !missing.isEmpty())
        tip << tr("Not installed: %1").arg(missing.join(QStringLiteral(", ")));
    tip << tr("Click for the Android SDK.");
    const QString level = main && !main->compileSdk.isEmpty() ? main->compileSdk.value : QStringLiteral("?");
    m_androidApiBtn->setText((warn ? QStringLiteral("⚠ ") : QString()) + QStringLiteral("API ") + level);
    m_androidApiBtn->setIcon(p.agp().isEmpty() ? robot : QIcon());
    m_androidApiBtn->setToolTip(tip.join(QLatin1Char('\n')) + trademark);
    m_androidApiBtn->setStyleSheet(warn ? warned : plain);

    // Build variant: what Run / Build commands build and install.
    const QString variant = p.pickVariant(SettingsManager::instance().androidVariant());
    QStringList vtip{tr("Build variant: %1").arg(variant)};
    if (main && main->isApp()) {
        const QString appId = main->applicationIdOf(variant);
        if (!appId.isEmpty())
            vtip << tr("Application id: %1").arg(appId);
        const AndroidProject::Activity *launcher = main->manifest.launcher();
        vtip << (launcher ? tr("Launcher activity: %1").arg(launcher->name)
                          : tr("No launcher activity in %1: the app installs but does not start by itself.")
                                .arg(QDir(root).relativeFilePath(main->manifest.file)));
    }
    vtip << tr("Click to choose the variant QODE's Run and Build commands use.");
    m_androidVariantBtn->setText(variant);
    m_androidVariantBtn->setIcon(QIcon());
    m_androidVariantBtn->setToolTip(vtip.join(QLatin1Char('\n')));
    m_androidVariantBtn->setStyleSheet(plain);
}

void MainWindow::refreshAndroidIfChanged()
{
    if (m_androidVariantBtn && m_androidVariantBtn->isVisible() && m_projects->hasProject() && !AndroidProject::isFresh(m_projects->root()))
        updateJvmStatus();
}

bool MainWindow::inAndroidModule(const QString &path) const
{
    if (path.isEmpty() || !m_projects->hasProject())
        return false;
    const QString root = m_projects->root();
    if (!Platform::isUnder(path, root))
        return false;
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *best = p.moduleOf(path); // the deepest module holding the file (the root project holds all)
    if (!best)
        return false;
    // A non-Android module below the root project (a :server next to an Android root) is not one.
    if (best->path == QLatin1String(":") && path.mid(root.size() + 1).contains(QLatin1Char('/'))) {
        const QString first = root + QLatin1Char('/') + path.mid(root.size() + 1).section(QLatin1Char('/'), 0, 0);
        if (QFileInfo::exists(first + QStringLiteral("/build.gradle.kts")) || QFileInfo::exists(first + QStringLiteral("/build.gradle")))
            return false;
    }
    return true;
}

void MainWindow::chooseAndroidVariant()
{
    if (!m_projects->hasProject())
        return;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    if (!p.isValid())
        return;
    const QString current = p.pickVariant(SettingsManager::instance().androidVariant());
    QMenu menu(this);
    menu.setToolTipsVisible(true);
    auto *group = new QActionGroup(&menu);
    const AndroidProject::Module *main = p.mainModule();
    for (const QString &v : p.variants()) {
        QAction *a = menu.addAction(v);
        a->setCheckable(true);
        a->setChecked(v == current);
        group->addAction(a);
        if (main) {
            const AndroidProject::BuildType *bt = main->buildTypeOf(v);
            const QString appId = main->applicationIdOf(v);
            QStringList tip;
            if (!appId.isEmpty())
                tip << appId;
            if (bt)
                tip << (bt->debuggable ? tr("debuggable") : tr("not debuggable"));
            a->setToolTip(tip.join(QStringLiteral(" · ")));
        }
        connect(a, &QAction::triggered, this, [this, v] { setAndroidVariant(v); });
    }
    menu.exec(m_androidVariantBtn && m_androidVariantBtn->isVisible() ? m_androidVariantBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height()))
                                                                     : QCursor::pos());
}

void MainWindow::setAndroidVariant(const QString &variant)
{
    if (!m_projects->hasProject())
        return;
    const QString root = m_projects->root();
    SettingsManager &s = SettingsManager::instance();
    const QString before = s.androidVariant();
    if (variant == AndroidProject::detect(root).pickVariant(before))
        return;
    // A project run command picked from the detected ones follows the variant (one the user wrote stays as it is).
    const QString projectKey = QStringLiteral("@project");
    const QString stored = s.runCommand(projectKey);
    const JvmProject old = JvmProject::detect(root, before);
    s.setAndroidVariant(variant);
    if (!stored.isEmpty()) {
        const JvmProject now = JvmProject::detect(root, variant);
        for (int i = 0; i < old.configs().size() && i < now.configs().size(); ++i)
            if (old.configs().at(i).command == stored) {
                s.setRunCommand(projectKey, now.configs().at(i).command);
                break;
            }
    }
    updateJvmStatus();
    statusBar()->showMessage(tr("Build variant: %1").arg(variant), 4000);
}

void MainWindow::agpClicked()
{
    if (!m_projects->hasProject())
        return;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    if (p.agp().isEmpty())
        return;
    auto open = [this, &p] {
        m_editorHiddenByUser = false;
        if (m_editors->openFileAt(p.agp().file, p.agp().line, 1))
            setEditorColumnVisible(true);
    };
    if (!composePreviewGaps(root).isEmpty()) {
        fixComposePreviewTask();
        return;
    }
    const JvmTools::Found wrapper = JvmTools::wrapperVersion(root);
    QString neededGradle;
    agpProblems(p, wrapper.value, &neededGradle);
    if (neededGradle.isEmpty()) {
        open();
        return;
    }
    QMessageBox box(QMessageBox::Warning, tr("Android Gradle plugin"),
                    tr("AGP %1 needs Gradle %2 or newer, but the wrapper uses Gradle %3.\n\nUpdate the wrapper to Gradle %2? QODE changes "
                       "distributionUrl in gradle/wrapper/gradle-wrapper.properties; the next build downloads it.")
                        .arg(p.agp().value, neededGradle, wrapper.value),
                    QMessageBox::Cancel, this);
    QPushButton *update = box.addButton(tr("Update Wrapper"), QMessageBox::AcceptRole);
    QPushButton *declaration = box.addButton(tr("Open Declaration"), QMessageBox::ActionRole);
    box.setDefaultButton(update);
    box.exec();
    if (box.clickedButton() == declaration) {
        open();
    } else if (box.clickedButton() == update) {
        QString error;
        if (!JvmTools::setWrapperVersion(root, neededGradle, &error)) {
            QMessageBox::warning(this, tr("Android Gradle plugin"), error);
            return;
        }
        updateJvmStatus();
        restartJvmServers();
    }
}

// --- the Android bar: run, debug, stop and restart on a device ------------------------------------------------------------

namespace {

// The variant `wanted` if the module has it, else the module's own first debug variant (a module without the flavors
// of the main one), else its first.
QString variantOf(const AndroidProject::Module &m, const QString &wanted)
{
    return m.variantLike(wanted);
}

// The application module Run / Debug use: the chosen one (SettingsManager::androidModule), else the main module if it is an
// application, else the first application module.
const AndroidProject::Module *chosenAppModule(const AndroidProject &p)
{
    return p.appModule(SettingsManager::instance().androidModule());
}

const AndroidProject::Module *moduleOfFile(const AndroidProject &p, const QString &file)
{
    const AndroidProject::Module *best = nullptr;
    for (const AndroidProject::Module &m : p.modules())
        if (Platform::isUnder(file, m.dir) && (!best || m.dir.size() > best->dir.size()))
            best = &m;
    return best;
}

QString gradleOf(const QString &root)
{
    const QString w = Platform::wrapperCommand(root, QStringLiteral("gradlew"));
    return w.isEmpty() ? QStringLiteral("gradle") : w;
}

QString taskPrefix(const QString &modulePath)
{
    return modulePath == QLatin1String(":") ? QStringLiteral(":") : modulePath + QLatin1Char(':');
}

// The variant instrumented tests run on: AGP makes connected…AndroidTest only for the test build type (debug unless the
// build sets testBuildType, which QODE does not read), so a release variant's flavors with Debug.
QString testVariantOf(const AndroidProject::Module &m, const QString &variant)
{
    const AndroidProject::BuildType *bt = m.buildTypeOf(variant);
    if (!bt || bt->name == QLatin1String("debug"))
        return variant;
    const QString flavors = variant.left(variant.size() - bt->name.size());
    return flavors.isEmpty() ? QStringLiteral("debug") : flavors + QStringLiteral("Debug");
}

} // namespace

void MainWindow::setupAndroidBar(QToolBar *tb)
{
    m_androidDevices = new AndroidDevices(this);
    m_androidEmulators = new AndroidEmulators(this);
    m_androidDebug = new AndroidAppDebug(this);
    m_androidBar = new AndroidBar(m_androidDevices, m_androidEmulators, this);
    m_androidBarAct = tb->addWidget(m_androidBar);
    m_androidBarAct->setVisible(false);
    connect(m_androidBar, &AndroidBar::runRequested, this, [this] {
        if (m_editors->saveAll())
            runAndroid();
    });
    connect(m_androidBar, &AndroidBar::debugRequested, this, [this] {
        if (m_debug->isActive() && m_androidSession)
            m_debug->stop(true); // the checked Debug button ends the session
        else
            debugAndroid();
    });
    connect(m_androidBar, &AndroidBar::stopRequested, this, &MainWindow::stopAndroid);
    connect(m_androidBar, &AndroidBar::restartRequested, this, &MainWindow::restartAndroid);
    connect(m_androidBar, &AndroidBar::variantChosen, this, &MainWindow::setAndroidVariant);
    connect(m_androidBar, &AndroidBar::moduleChosen, this, [this](const QString &path) {
        SettingsManager::instance().setAndroidModule(path);
        updateJvmStatus();
    });
    connect(m_androidBar, &AndroidBar::deviceChosen, this, [this](const QString &serial) {
        SettingsManager::instance().setAndroidDevice(serial);
        m_androidBar->setDevice(serial);
    });
    connect(m_androidBar, &AndroidBar::revealRequested, this, [](const QString &path) { FileManager::revealInFileManager(path); });
    connect(m_androidBar, &AndroidBar::sizeReportRequested, this, [this](const QString &path) { showAndroidBuildSize(path); });
    connect(m_androidBar, &AndroidBar::sdkRequested, this, &MainWindow::showAndroidSdk);
    connect(m_androidBar, &AndroidBar::deviceActionRequested, this,
            [this](AndroidBar::DeviceAction action, const QString &serial) { androidDeviceAction(int(action), serial); });
    connect(m_androidBar, &AndroidBar::emulatorRequested, this, [this](const QString &avd) { startAndroidEmulator(avd); });
    connect(m_androidBar, &AndroidBar::emulatorsRequested, this, &MainWindow::showAndroidEmulators);
    connect(m_androidBar, &AndroidBar::wirelessRequested, this, &MainWindow::pairAndroidWireless);
    connect(m_androidEmulators, &AndroidEmulators::failed, this, [this](const QString &avd, const QString &message) {
        if (m_androidPendingAvd == avd)
            m_androidPendingAvd.clear();
        m_androidAgent.emulatorFailed = avd + QLatin1Char('\n') + message;
        statusBar()->showMessage(tr("The %1 emulator did not start: %2 (its output: %3)")
                                     .arg(QString(avd).replace(QLatin1Char('_'), QLatin1Char(' ')), message,
                                          QDir::toNativeSeparators(AndroidEmulators::logFile(avd))),
                                 20000);
    });
    // An emulator that adb lists has started; the one started from the menu becomes the device in use.
    connect(m_androidDevices, &AndroidDevices::changed, this, [this] {
        for (const AndroidDevices::Device &d : m_androidDevices->devices()) {
            if (!d.emulator || d.avd.isEmpty())
                continue;
            m_androidEmulators->appeared(d.avd);
            if (d.avd == m_androidPendingAvd) {
                m_androidPendingAvd.clear();
                SettingsManager::instance().setAndroidDevice(d.serial);
                m_androidBar->setDevice(d.serial);
                updateAndroidLogcat();
            }
        }
    });
    m_androidBar->setOutputs([this] { return androidOutputs(); });
    connect(m_androidBar, &AndroidBar::logcatRequested, this, &MainWindow::toggleLogcat);
    connect(m_androidBar, &AndroidBar::liveToggled, this, [this](bool on) {
        SettingsManager::instance().setAndroidLive(on);
        if (!on && m_androidRunner->isLive()) {
            m_androidRunner->stop(); // the app keeps running; the next Run builds once
            statusBar()->showMessage(tr("Live reload off: saving no longer rebuilds the app"), 5000);
        } else if (on && !m_androidRunner->isRunning()) {
            statusBar()->showMessage(tr("Live reload on: after Run, every saved change rebuilds, reinstalls and restarts the app"), 6000);
        }
    });
    connect(m_androidDevices, &AndroidDevices::changed, this, &MainWindow::updateAndroidLogcat);
    connect(m_androidBar, &AndroidBar::deviceChosen, this, &MainWindow::updateAndroidLogcat);
    setupAndroidRunner();
    setupAndroidCheck();
    setupAndroidLint();
    setupAndroidPermissions();
    setupAndroidKeepRules();
    // The project's own choices load after the bar first shows (the device, live reload).
    connect(&SettingsManager::instance(), &SettingsManager::projectSettingsChanged, this, [this] {
        m_androidBar->setDevice(SettingsManager::instance().androidDevice());
        m_androidBar->setLive(SettingsManager::instance().androidLive());
        updateAndroidLogcat();
    });

    // Whether the app runs on the device: every 2 s while the bar shows and QODE is in front.
    m_androidAppPoll = new QTimer(this);
    m_androidAppPoll->setInterval(2000);
    connect(m_androidAppPoll, &QTimer::timeout, this, &MainWindow::pollAndroidApp);
    // An SDK or Platform-Tools installed while the project is open (sdkmanager in the terminal, Android Studio) is found
    // without a restart: looked for again every few seconds while there is no adb, and when QODE comes to the front.
    m_androidSdkPoll = new QTimer(this);
    m_androidSdkPoll->setInterval(5000);
    connect(m_androidSdkPoll, &QTimer::timeout, this, &MainWindow::recheckAndroidSdk);
    m_logcat = new Logcat(this);
    connect(m_logcat, &Logcat::entries, this, [this](const QList<Logcat::Entry> &batch) { logcatPanel()->logcat()->append(batch); });
    connect(m_logcat, &Logcat::processesListed, this, [this](const QHash<int, QString> &processes) { logcatPanel()->logcat()->addProcesses(processes); });
    connect(m_logcat, &Logcat::stateChanged, this, &MainWindow::updateAndroidLogcat);

    // Devices are listed while the bar shows and QODE is in front.
    auto activity = [this] {
        const bool on = m_androidBarAct->isVisible() && QGuiApplication::applicationState() == Qt::ApplicationActive;
        if (on)
            recheckAndroidSdk();
        m_androidDevices->setActive(on);
        if (on && !m_androidAppPoll->isActive()) {
            m_androidAppPoll->start();
            pollAndroidApp();
        } else if (!on) {
            m_androidAppPoll->stop();
        }
    };
    connect(qApp, &QGuiApplication::applicationStateChanged, this, activity);
    connect(m_androidBarAct, &QAction::changed, this, activity);

    // Debugging an app: the session follows the forward, the forward goes with the session.
    connect(m_androidDebug, &AndroidAppDebug::forwarded, this, [this](int pid) {
        statusBar()->showMessage(tr("Attaching to %1 (process %2)…").arg(m_androidDebug->appId()).arg(pid), 6000);
    });
    connect(m_androidDebug, &AndroidAppDebug::failed, this, [this](const QString &reason) {
        if (m_debug->isActive())
            m_debug->stop(true, reason);
        else
            statusBar()->showMessage(reason, 8000);
    });
    // Only the session started for the app: a previous one's late "finished" must not cancel a launch under way.
    connect(m_debug, &DebugSession::finished, this, [this] {
        if (std::exchange(m_androidSession, false))
            m_androidDebug->cancel();
        m_androidBar->setDebugging(false);
    });
    connect(m_debug, &DebugSession::stateChanged, this, [this] { m_androidBar->setDebugging(m_debug->isActive() && m_androidSession); });

    // A finished assemble / bundle names what it built.
    connect(m_gradle->buildView(), &GradleBuildView::buildFinished, this, [this](bool failed) {
        const qint64 since = std::exchange(m_androidBuildSince, 0);
        if (failed || since == 0)
            return;
        const QStringList files = androidOutputs();
        if (files.isEmpty())
            return;
        const QFileInfo newest(files.first());
        if (newest.lastModified().toMSecsSinceEpoch() < since - 2000)
            return;
        statusBar()->showMessage(tr("Built %1 (%2): the package button in the Android bar shows it in the file manager")
                                     .arg(QDir::toNativeSeparators(QDir(m_projects->root()).relativeFilePath(newest.filePath())),
                                          QLocale().formattedDataSize(newest.size())),
                                 12000);
    });
}

bool MainWindow::androidAvailable() const
{
    return m_androidBarAct && m_androidBarAct->isVisible();
}

void MainWindow::updateAndroidBar(const QString &root)
{
    // AndroidManifest.xml and the res/ folders carry the Android robot in an Android project.
    if (FileIcons::setAndroid(!root.isEmpty() && AndroidProject::detect(root).isValid())) {
        for (QAbstractItemView *view : m_explorer->findChildren<QAbstractItemView *>())
            view->viewport()->update();
        m_editors->refreshTabIcons();
    }
    updateResourceBrowser(root);
    m_explorer->setAndroidProject(root.isEmpty() ? AndroidProject() : AndroidProject::detect(root));
    if (!m_androidBar)
        return;
    const AndroidProject p = root.isEmpty() ? AndroidProject() : AndroidProject::detect(root);
    QStringList modules;
    for (const AndroidProject::Module &m : p.modules())
        if (m.isApp())
            modules << m.path;
    const bool show = !modules.isEmpty();
    const bool changed = show != m_androidBarAct->isVisible();
    if (show) {
        const AndroidProject::Module *m = chosenAppModule(p);
        const QString variant = variantOf(*m, p.pickVariant(SettingsManager::instance().androidVariant()));
        m_androidBar->setTargets(modules, m->path, p.variants(), variant);
        m_androidBar->setDevice(SettingsManager::instance().androidDevice());
        m_androidBar->setLive(SettingsManager::instance().androidLive());
        updateAndroidSdkTools(root);
        m_androidAppId = m->applicationIdOf(variant);
        if (m_logcatPanel)
            m_logcatPanel->logcat()->setApp(m_androidAppId);
    } else {
        m_androidSdkPoll->stop();
        m_androidDevices->setAdb(QString());
        m_androidEmulators->setEmulator(QString());
        m_androidAppId.clear();
        if (m_androidRunner->isRunning())
            m_androidRunner->stop(); // another project: its live reload ends
        m_androidBar->setAppRunning(false);
    }
    if (m_logcatAct)
        m_logcatAct->setEnabled(show);
    if (m_composePreviewAct)
        m_composePreviewAct->setEnabled(show);
    if (!show && composePreviewShown())
        hideMedia();
    if (m_androidCheckAct)
        m_androidCheckAct->setEnabled(show);
    if (m_androidLintAct) {
        m_androidLintAct->setEnabled(show);
        m_androidLintBaselineAct->setEnabled(show);
        m_androidSignedAct->setEnabled(show);
        m_androidSizeAct->setEnabled(show);
        m_androidAppDataAct->setEnabled(show);
    }
    if (!show && m_logcatPanel && rightPanelShows(m_logcatPanel))
        hideMedia();
    m_androidBarAct->setVisible(show);
    updateAndroidLogcat();
    if (changed) {
        updateRunToolbar();
        updateActions();
    }
}

bool MainWindow::androidOwns(const QString &file) const
{
    if (!androidAvailable())
        return false;
    SettingsManager &s = SettingsManager::instance();
    if (!file.isEmpty() && !s.runCommand(RunConfigDialog::keyFor(file)).isEmpty() && !inAndroidModule(file))
        return false; // this kind of file has a command of its own (a script next to the app)
    // A project command the user chose that does not start the app (assemble, tests) runs as it is.
    const QString cmd = s.runCommand(QStringLiteral("@project"));
    return cmd.isEmpty() || cmd.contains(QLatin1String("am start")) || cmd.contains(QLatin1String("qodeDeploy"));
}

QString MainWindow::androidDeviceSerial() const
{
    if (!m_androidDevices)
        return {};
    const QString chosen = SettingsManager::instance().androidDevice();
    if (const AndroidDevices::Device *d = chosen.isEmpty() ? nullptr : m_androidDevices->find(chosen); d && d->online())
        return chosen;
    const QList<AndroidDevices::Device> online = m_androidDevices->online();
    return chosen.isEmpty() && online.size() == 1 ? online.first().serial : QString();
}

QString MainWindow::withAndroidDevice(const QString &command) const
{
    if (!androidAvailable())
        return command;
    const QString serial = androidDeviceSerial();
    if (serial.isEmpty())
        return command;
    QString out = command;
    if (GradleEvents::runsGradle(out) && !out.contains(QLatin1String("ANDROID_SERIAL="))) {
        static const QRegularExpression gradle(QStringLiteral(R"((?:^|(?<=[;&|(]))\s*(?=(?:sh\s+)?(?:\./gradlew|\.\\gradlew|gradlew|gradle)\b))"));
        const QRegularExpressionMatch m = gradle.match(out);
        if (m.hasMatch())
            out.insert(m.capturedEnd(), QStringLiteral("ANDROID_SERIAL=%1 ").arg(JvmTools::shellQuote(serial)));
    }
    static const QRegularExpression adb(QStringLiteral(R"((\badb(?:\.exe)?'?)\s+(?=shell\b|install\b|uninstall\b|logcat\b|reverse\b|forward\b))"));
    if (!out.contains(QLatin1String(" -s ")))
        out.replace(adb, QStringLiteral("\\1 -s %1 ").arg(JvmTools::shellQuote(serial)));
    return out;
}

void MainWindow::withAndroidTarget(bool needDevice, const std::function<void(const AndroidTarget &)> &then, const QString &module,
                                   const std::function<void(const QString &)> &failed)
{
    // Why nothing runs: the status bar says it, and a caller that asks (the chat's tools) gets it too.
    auto fail = [this, failed](const QString &why, int ms) {
        statusBar()->showMessage(why, ms);
        if (failed)
            failed(why);
    };
    if (!m_projects->hasProject())
        return;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *m = module.isEmpty() ? chosenAppModule(p) : p.appModule(module);
    if (!m) {
        fail(tr("No Android application module in this project"), 6000);
        return;
    }
    AndroidTarget t;
    t.root = root;
    t.module = m->path;
    t.moduleDir = m->dir;
    t.variant = variantOf(*m, p.pickVariant(SettingsManager::instance().androidVariant()));
    t.appId = m->applicationIdOf(t.variant);
    if (const AndroidProject::Activity *launcher = m->manifest.launcher())
        t.activity = launcher->name;
    if (const AndroidProject::BuildType *bt = m->buildTypeOf(t.variant))
        t.debuggable = bt->debuggable;
    t.gradle = gradleOf(root);
    t.adb = AndroidSdk::tool(AndroidSdk::root(root), QStringLiteral("adb"));
    if (t.appId.isEmpty()) {
        fail(tr("No application id found for %1 (%2): set applicationId or namespace in its build file").arg(t.module, t.variant), 8000);
        return;
    }
    if (!needDevice) {
        then(t);
        return;
    }
    if (t.adb.isEmpty()) {
        fail(AndroidSdk::root(root).isEmpty() ? tr("No Android SDK found: Project > Android SDK… sets one up")
                                              : tr("adb not found in the Android SDK: install Platform-Tools (Project > Android SDK…)"),
             8000);
        return;
    }
    m_androidDevices->setAdb(t.adb);
    m_androidDevices->whenListed([this, t, then, module, failed, fail]() mutable {
        const QString chosen = SettingsManager::instance().androidDevice();
        const QList<AndroidDevices::Device> online = m_androidDevices->online();
        const AndroidDevices::Device *d = chosen.isEmpty() ? nullptr : m_androidDevices->find(chosen);
        if (!m_androidDevices->error().isEmpty()) {
            fail(m_androidDevices->error(), 8000);
            return;
        }
        if (d && (d->booting || (d->emulator && d->state == QLatin1String("offline")))) {
            // An emulator that just came up (or a phone after a reboot): installing fails until Android has started.
            statusBar()->showMessage(tr("Waiting for %1 to finish starting…").arg(d->label()), 180000);
            m_androidDevices->whenBooted(d->serial, [this, then, module, failed] {
                statusBar()->clearMessage();
                withAndroidTarget(true, then, module, failed);
            });
            return;
        }
        if (d && !d->online()) {
            QString why = d->state == QLatin1String("unauthorized") ? tr("%1: allow USB debugging on the device (unlock it and accept the prompt)").arg(d->label())
                                                                    : tr("%1 is not ready (%2)").arg(d->label(), d->detail);
            if (d->state == QLatin1String("no permissions") && !Platform::androidNoPermissionsHint().isEmpty())
                why += QLatin1Char(' ') + Platform::androidNoPermissionsHint();
            fail(why, d->state == QLatin1String("no permissions") ? 15000 : 8000);
            return;
        }
        if (!d && !chosen.isEmpty()) {
            fail(tr("%1 is not connected: connect it or choose another device").arg(chosen), 8000);
            if (!failed)
                m_androidBar->showDeviceMenu();
            return;
        }
        if (!d) {
            if (online.size() > 1) {
                fail(tr("Several devices are connected: choose the one to use"), 6000);
                if (!failed)
                    m_androidBar->showDeviceMenu();
                return;
            }
            if (online.isEmpty()) {
                QString why = tr("No device or emulator connected: plug in a phone with USB debugging on, or start an emulator");
                // No AVD either: creating one is the user's choice (it downloads a system image when none is installed).
                if (m_androidEmulators->listed() && m_androidEmulators->avds().isEmpty() && m_androidEmulators->error().isEmpty())
                    why = tr("No device connected and no emulator exists: plug in a phone with USB debugging on, or create an emulator "
                             "(the Android bar's device menu > Emulators > New Emulator…)");
                QString hint = Platform::androidNoDeviceHint();
                for (const AndroidDevices::Device &x : m_androidDevices->devices())
                    if (x.state == QLatin1String("unauthorized")) {
                        why = tr("%1: allow USB debugging on the device (unlock it and accept the prompt)").arg(x.label());
                        hint.clear();
                    } else if (x.state == QLatin1String("no permissions")) {
                        why = tr("%1: this user may not open the device (%2)").arg(x.label(), x.detail);
                        hint = Platform::androidNoPermissionsHint();
                    }
                if (!hint.isEmpty())
                    why += QLatin1Char(' ') + hint;
                fail(why, hint.isEmpty() ? 10000 : 15000);
                return;
            }
            d = m_androidDevices->find(online.first().serial);
        }
        if (d->booting) {
            statusBar()->showMessage(tr("Waiting for %1 to finish starting…").arg(d->label()), 180000);
            m_androidDevices->whenBooted(d->serial, [this, then, module, failed] {
                statusBar()->clearMessage();
                withAndroidTarget(true, then, module, failed);
            });
            return;
        }
        t.serial = d->serial;
        t.deviceLabel = d->label();
        then(t);
    });
}

void MainWindow::runAndroid()
{
    withAndroidTarget(true, [this](const AndroidTarget &t) {
        if (t.activity.isEmpty())
            statusBar()->showMessage(tr("No launcher activity in the manifest: QODE installs the app but cannot start it"), 8000);
        startAndroidRunner(t, m_androidBar->isLive(), false);
    });
}

void MainWindow::debugAndroid()
{
    withAndroidTarget(true, [this](const AndroidTarget &t) {
        if (!t.debuggable) {
            statusBar()->showMessage(tr("The %1 variant is not debuggable: choose a debug variant to debug the app").arg(t.variant), 8000);
            return;
        }
        if (t.activity.isEmpty()) {
            statusBar()->showMessage(tr("No launcher activity in the manifest: nothing to start for the debugger"), 8000);
            return;
        }
        beginAndroidDebug(t);
    });
}

void MainWindow::beginAndroidDebug(const AndroidTarget &t, const QString &composable, const QString &provider)
{
    if (m_debug->isActive()) {
        if (QMessageBox::question(this, tr("Debug"), tr("A debug session is running. Stop it and start a new one?")) != QMessageBox::Yes)
            return;
        m_debug->stop(true);
    }
    if (!m_editors->saveAll())
        return;
    m_debugFile.clear();
    const int port = DebugSession::freePort();
    m_androidDebug->begin(t.adb, t.serial, t.appId, port, [this, t, port, composable, provider] {
        debugPanel()->setTarget(composable.isEmpty() ? t.appId : composable.section(QLatin1Char('.'), -1));
        breakpointsEdited(nullptr, nullptr);
        m_debugLanguage = QStringLiteral("jvm");
        m_debugPanel->setExceptionOptionVisible(true);
        m_debug->start(port, breakpointSpecs(), m_debugPanel->breakOnUncaught());
        m_androidSession = true;
        m_androidBar->setDebugging(true);
        showDebugPanel();
        // Built once (no live reload: every rebuild would end the session), started waiting for the debugger.
        startAndroidRunner(t, false, true, composable, provider);
    });
}

QString MainWindow::androidApkDir(const QString &moduleDir, const QString &variant) const
{
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    for (const AndroidProject::Module &m : p.modules())
        if (m.dir == moduleDir)
            if (const AndroidProject::BuildType *bt = m.buildTypeOf(variant)) {
                const QString flavors = variant.left(variant.size() - bt->name.size());
                return moduleDir + QStringLiteral("/build/outputs/apk/") + (flavors.isEmpty() ? QString() : flavors + QLatin1Char('/')) + bt->name;
            }
    return moduleDir + QStringLiteral("/build/outputs/apk/") + variant;
}

void MainWindow::startAndroidRunner(const AndroidTarget &t, bool live, bool waitForDebugger, const QString &composable, const QString &provider)
{
    AndroidRunner::Options o;
    o.root = t.root;
    o.module = t.module;
    o.variant = t.variant;
    o.serial = t.serial;
    o.adb = t.adb;
    o.apkDir = androidApkDir(t.moduleDir, t.variant);
    o.component = t.activity.isEmpty() ? QString() : t.appId + QLatin1Char('/') + t.activity;
    o.initScripts = {GradleEvents::initScript(t.root)}; // task timings and the Gradle panel's Build tab
    o.live = live;
    o.waitForDebugger = waitForDebugger;
    o.composable = composable;
    o.provider = provider;
    LogcatPanel *panel = logcatPanel();
    const QString what = composable.isEmpty() ? t.appId : tr("preview %1 of %2").arg(composable.section(QLatin1Char('.'), -1), t.appId);
    panel->runLog()->addMarker(tr("%1 %2 (%3) on %4 · %5")
                                   .arg(waitForDebugger ? tr("Debug") : live ? tr("Run with live reload") : tr("Run"), what, t.variant,
                                        t.deviceLabel, QTime::currentTime().toString(QStringLiteral("HH:mm:ss"))));
    panel->logcat()->setApp(t.appId);
    // Show what happens, without replacing another open panel.
    if (!m_rightStack->parentWidget()->isVisible() && !waitForDebugger) {
        panel->showRun();
        showInRightPanel(panel);
    }
    statusBar()->showMessage(live ? tr("Building %1 for %2; live reload: saving a change rebuilds and restarts it").arg(t.appId, t.deviceLabel)
                                  : tr("Building %1 for %2…").arg(t.appId, t.deviceLabel),
                             6000);
    m_androidRunner->start(o);
}

void MainWindow::setupAndroidRunner()
{
    m_androidRunner = new AndroidRunner(this);
    m_androidProblems = new ProblemScanner;
    m_androidProblems->setFolders([this] { return m_projects->hasProject() ? QStringList{m_projects->root()} : QStringList(); });
    connect(this, &QObject::destroyed, this, [this] { delete m_androidProblems; });
    connect(m_androidRunner, &AndroidRunner::output, this, [this](const QString &text) { logcatPanel()->runLog()->feed(text); });
    connect(m_androidRunner, &AndroidRunner::line, this, [this](const QString &line) {
        if (line.startsWith(QLatin1String("Exiting continuous build")))
            statusBar()->showMessage(tr("Live reload ended: Gradle cannot watch this project's files (the Logcat panel's Run page says why)"), 12000);
        // adb install's refusal (printed by the deploy task): the build itself went through, so say what adb said.
        static const QRegularExpression failure(QStringLiteral("Failure \\[([^\\]]+)\\]"));
        if (const QRegularExpressionMatch fm = failure.match(line); fm.hasMatch())
            m_androidInstallFailure = fm.captured(1).trimmed();
        const QList<BuildProblem> found = m_androidProblems->feed(line.toUtf8() + '\n');
        if (!found.isEmpty()) {
            m_tasks->addProblems(m_androidRunner, found);
            m_gradle->buildView()->addProblems(found);
        }
    });
    connect(m_androidRunner, &AndroidRunner::buildStarted, this, [this](bool afterChange) {
        if (afterChange) // a divider per rebuild; it also makes the log read the next lines as build output again
            logcatPanel()->runLog()->addMarker(tr("Change saved: rebuilding · %1").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss"))));
        m_androidProblems->reset();
        m_tasks->clearProblems(m_androidRunner);
        m_gradle->buildView()->follow();
        m_androidInstallFailure.clear();
        if (!afterChange)
            m_androidInstallFailureShown = false;
        androidSnapshotBuild(); // what this build runs, for a later crash's "Show changes"
        // The code about to run: read the Log calls again, so ones changed outside QODE (another editor, git) link too.
        if (m_logCalls && androidAvailable())
            m_logCalls->rebuild(m_projectFiles->files());
    });
    connect(m_androidRunner, &AndroidRunner::buildFinished, this, [this](bool failed) {
        if (!failed)
            return;
        if (!showAndroidInstallFailure())
            statusBar()->showMessage(m_androidRunner->isLive() ? tr("Build failed: fix it and save, live reload builds again (Logcat panel > Run shows why)")
                                                           : tr("Build failed: the Logcat panel's Run page and Tasks > Problems show why"),
                                 10000);
        if (m_logcatPanel && rightPanelShows(m_logcatPanel))
            m_logcatPanel->showRun();
    });
    connect(m_androidRunner, &AndroidRunner::appStarted, this, [this] {
        const AndroidRunner::Options &o = m_androidRunner->options();
        statusBar()->showMessage(o.waitForDebugger ? tr("Started %1, waiting for the debugger…").arg(o.component.section(QLatin1Char('/'), 0, 0))
                                 : o.live          ? tr("Started %1: live reload watches for changes").arg(o.component.section(QLatin1Char('/'), 0, 0))
                                                   : tr("Started %1").arg(o.component.section(QLatin1Char('/'), 0, 0)),
                                 6000);
        if (m_logcatPanel && m_logcatPanel->showsRun())
            m_logcatPanel->showLogcat(); // built and started: now the app's log matters
        pollAndroidApp();
        androidRunDeployed();
    });
    auto state = [this] {
        const AndroidRunner::State st = m_androidRunner->state();
        const bool live = m_androidRunner->isLive();
        m_androidBar->setRunActive(m_androidRunner->isRunning());
        switch (st) {
        case AndroidRunner::State::Building:
            m_androidBar->setRunState(tr("Building…"), tr("Gradle builds the app (the Logcat panel's Run page shows the output)"));
            break;
        case AndroidRunner::State::Installing:
            m_androidBar->setRunState(tr("Installing…"), tr("adb installs the app for the current user and starts it"));
            break;
        case AndroidRunner::State::Watching:
            m_androidBar->setRunState(tr("Live"), tr("Live reload: saving a change rebuilds, reinstalls and restarts the app. Stop ends it."));
            break;
        case AndroidRunner::State::Idle:
            m_androidBar->setRunState(QString());
            break;
        }
        Q_UNUSED(live)
    };
    connect(m_androidRunner, &AndroidRunner::stateChanged, this, state);
    connect(m_androidRunner, &AndroidRunner::finished, this, state);

    // The chat's android_run follows the run it started, and each later one (ideAndroidRunState).
    connect(m_androidRunner, &AndroidRunner::line, this, [this](const QString &line) {
        m_androidAgent.tail << line;
        if (m_androidAgent.tail.size() > 40)
            m_androidAgent.tail.removeFirst();
    });
    connect(m_androidRunner, &AndroidRunner::buildStarted, this, [this] {
        m_androidAgent.tail.clear();
        m_androidAgent.buildStarted = QDateTime::currentMSecsSinceEpoch();
        if (!m_androidAgent.run.isEmpty())
            m_androidAgent.run = QStringLiteral("building");
    });
    connect(m_androidRunner, &AndroidRunner::buildFinished, this, [this](bool failed) {
        if (failed && !m_androidAgent.run.isEmpty())
            m_androidAgent.run = QStringLiteral("failed");
    });
    connect(m_androidRunner, &AndroidRunner::appStarted, this, [this] {
        if (m_androidAgent.run.isEmpty())
            return;
        m_androidAgent.run = QStringLiteral("started");
        m_androidAgent.logSeq = logcatPanel()->logcat()->lastSeq();
    });
    auto installedOnly = [this] {
        // Without a launcher activity the run ends (or live reload waits) after the install.
        if (m_androidAgent.run == QLatin1String("building") && m_androidRunner->options().component.isEmpty()
            && (!m_androidRunner->isRunning() || m_androidRunner->state() == AndroidRunner::State::Watching))
            m_androidAgent.run = QStringLiteral("installed");
    };
    connect(m_androidRunner, &AndroidRunner::stateChanged, this, installedOnly);
    connect(m_androidRunner, &AndroidRunner::finished, this, [this, installedOnly] {
        installedOnly();
        if (m_androidAgent.run == QLatin1String("building"))
            m_androidAgent.run = QStringLiteral("failed"); // ended before the app started (stopped)
    });
}

QString MainWindow::androidInstallFailureText() const
{
    if (m_androidInstallFailure.isEmpty())
        return {};
    // The common one: a release build (or one from another computer) is on the device, so the debug key does not match.
    if (m_androidInstallFailure.startsWith(QLatin1String("INSTALL_FAILED_UPDATE_INCOMPATIBLE")))
        return tr("The app could not be installed: the one on the device is signed with another key (a release build or "
                  "another computer's). Uninstall it from the device menu, then run again.");
    return tr("adb could not install the app: %1").arg(m_androidInstallFailure);
}

bool MainWindow::showAndroidInstallFailure()
{
    const QString text = androidInstallFailureText();
    if (text.isEmpty())
        return false;
    // A dialog: the build itself went through, so Problems and the Build tab are empty, and a status bar message was cut
    // short by the status bar's other items and gone after a few seconds. Both the runner and the Gradle build view
    // report the failed build: one dialog per Run / Debug; a live rebuild that fails the same way gets the status bar.
    if (m_androidInstallFailureShown) {
        statusBar()->showMessage(text, 15000);
        return true;
    }
    m_androidInstallFailureShown = true;
    auto *box = new QMessageBox(QMessageBox::Warning, tr("App Not Installed"), text, QMessageBox::Ok, this);
    if (!text.contains(m_androidInstallFailure))
        box->setInformativeText(tr("adb said: %1").arg(m_androidInstallFailure));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open(); // not exec(): this runs in the build's finished signal
    return true;
}

void MainWindow::pollAndroidApp()
{
    if (m_androidPolling || m_androidAppId.isEmpty() || !m_androidDevices)
        return;
    const QString serial = androidDeviceSerial();
    if (serial.isEmpty()) {
        m_androidBar->setAppRunning(false);
        return;
    }
    m_androidPolling = true;
    const QString appId = m_androidAppId;
    const bool ps = m_androidPsSerials.contains(serial);
    const QStringList args = ps ? QStringList{QStringLiteral("-s"), serial, QStringLiteral("shell"), QStringLiteral("ps")}
                                : QStringList{QStringLiteral("-s"), serial, QStringLiteral("shell"), QStringLiteral("pidof"), appId};
    AndroidDevices::run(this, m_androidDevices->adb(), args, [this, appId, serial, ps](int, const QString &out) {
        m_androidPolling = false;
        if (appId != m_androidAppId)
            return;
        if (!ps && out.contains(QLatin1String("not found")) && !out.contains(QLatin1String("device"))) {
            m_androidPsSerials.insert(serial); // Android 6 and older have no pidof
            QTimer::singleShot(0, this, &MainWindow::pollAndroidApp);
            return;
        }
        const int pid = ps ? AndroidAppDebug::pidFromPs(out, appId) : AndroidAppDebug::pidFromPidof(out);
        m_androidBar->setAppRunning(pid > 0);
        if (pid > 0 && m_logcatPanel) {
            m_logcatPanel->logcat()->addAppPid(pid);
            refreshAndroidAppUid(pid);
        }
    });
}

void MainWindow::refreshAndroidAppUid(int pid)
{
    const QString serial = androidAvailable() ? androidDeviceSerial() : QString();
    const QString appId = m_androidAppId;
    const QString key = QStringLiteral("%1|%2|%3").arg(serial, appId).arg(pid);
    if (key == m_androidUidFor || !m_logcatPanel)
        return;
    m_androidUidFor = key;
    if (serial.isEmpty() || appId.isEmpty()) {
        m_logcatPanel->logcat()->setAppUid(-1);
        return;
    }
    // A reinstall may give the app another uid: asked again for each new process of it. Android 7 and older have no
    // -U (the log has no uid column there either): -1, the pids alone decide.
    AndroidDevices::run(this, m_androidDevices->adb(),
                        {QStringLiteral("-s"), serial, QStringLiteral("shell"), QStringLiteral("pm"), QStringLiteral("list"), QStringLiteral("packages"),
                         QStringLiteral("-U"), QStringLiteral("--user"), QStringLiteral("current"), appId},
                        [this, key, appId](int code, const QString &out) {
                            if (key != m_androidUidFor || !m_logcatPanel)
                                return;
                            m_logcatPanel->logcat()->setAppUid(code == 0 ? Logcat::uidFromPackageList(out, appId) : -1);
                        });
}

void MainWindow::updateAndroidSdkTools(const QString &root)
{
    const QString sdk = AndroidSdk::root(root);
    const QString adb = AndroidSdk::tool(sdk, QStringLiteral("adb"));
    const bool changed = adb != m_androidDevices->adb();
    m_androidSdkTools = sdk + QLatin1Char('|') + adb;
    m_androidBar->setSdkFound(!sdk.isEmpty());
    m_androidDevices->setAdb(adb);
    m_androidEmulators->setEmulator(AndroidSdk::tool(sdk, QStringLiteral("emulator")));
    if (adb.isEmpty())
        m_androidSdkPoll->start();
    else
        m_androidSdkPoll->stop();
    if (changed)
        updateAndroidLogcat();
}

void MainWindow::recheckAndroidSdk()
{
    if (!androidAvailable() || !m_projects->hasProject())
        return;
    const QString sdk = AndroidSdk::root(m_projects->root());
    if (sdk + QLatin1Char('|') + AndroidSdk::tool(sdk, QStringLiteral("adb")) != m_androidSdkTools)
        updateJvmStatus();
}

void MainWindow::updateAndroidLogcat()
{
    if (!m_logcat)
        return;
    const QString serial = androidAvailable() ? androidDeviceSerial() : QString();
    m_logcat->setDevice(serial.isEmpty() ? QString() : m_androidDevices->adb(), serial);
    if (!m_logcatPanel)
        return;
    if (!m_androidUidFor.startsWith(QStringLiteral("%1|%2|").arg(serial, m_androidAppId)))
        refreshAndroidAppUid(0); // another device or app
    const AndroidDevices::Device *d = serial.isEmpty() ? nullptr : m_androidDevices->find(serial);
    if (m_androidDevices->adb().isEmpty() && androidAvailable()) {
        const bool noSdk = AndroidSdk::root(m_projects->project().root).isEmpty();
        m_logcatPanel->setStatus(noSdk ? tr("No Android SDK") : tr("adb not found"),
                                 noSdk ? tr("No Android SDK found: Project > Android SDK… sets one up") : AndroidDevices::notFound());
        m_logcatPanel->setNotice(noSdk ? tr("No Android SDK found.<br>The log is read from a device with adb, which comes with the "
                                            "SDK.<br><br><a href=\"sdk\">Set Up the Android SDK…</a>")
                                       : tr("adb was not found in the Android SDK.<br><br><a href=\"sdk\">Install Platform-Tools…</a>"));
    } else if (!d) {
        m_logcatPanel->setStatus(tr("No device"), tr("Connect a device or start an emulator; the log follows the device the Android bar uses"));
        m_logcatPanel->setNotice(tr("No device or emulator connected.<br>Plug in a phone with USB debugging on, or start an "
                                    "emulator.<br><br><a href=\"devices\">Choose a Device…</a>"));
    } else {
        m_logcatPanel->setNotice(QString());
        m_logcatPanel->setStatus(QStringLiteral("%1 · %2").arg(d->label(), m_androidAppId),
                                 m_logcat->isRunning() ? tr("Reading the log of %1 (%2)").arg(d->label(), d->serial) : tr("adb logcat is not running"));
    }
}

LogcatPanel *MainWindow::logcatPanel()
{
    if (m_logcatPanel)
        return m_logcatPanel;
    m_logcatPanel = new LogcatPanel(this);
    m_rightStack->addWidget(m_logcatPanel);
    auto resolver = [this](const QString &pkgPath, const QString &file) { return resolveSource(pkgPath, file); };
    m_logcatPanel->logcat()->setResolver(resolver);
    m_logcatPanel->runLog()->setResolver(resolver);
    m_logcatPanel->logcat()->setApp(m_androidAppId);
    // Lines of the app link to the Log call that printed them: the project's calls, read again when files change.
    m_logCalls = new LogCalls(this);
    m_logcatPanel->logcat()->setCallFinder([this](const QString &tag, const QString &message) {
        QString path;
        int line = 0;
        return m_logCalls->find(tag, message, &path, &line) ? path + QLatin1Char('\n') + QString::number(line) : QString();
    });
    connect(m_logCalls, &LogCalls::updated, m_logcatPanel->logcat(), &LogcatView::refreshLinks);
    auto readCalls = [this] {
        if (androidAvailable())
            m_logCalls->rebuild(m_projectFiles->files());
        else
            m_logCalls->clear();
    };
    connect(m_projectFiles, &ProjectFiles::updated, m_logCalls, readCalls);
    connect(m_editors, &EditorManager::documentSaved, m_logCalls, [this](Document *doc) {
        if (androidAvailable())
            m_logCalls->updateFile(doc->filePath(), doc->text());
    });
    readCalls();
    connect(m_logcatPanel, &LogcatPanel::closeRequested, this, &MainWindow::hideMedia);
    connect(m_logcatPanel, &LogcatPanel::clearDeviceRequested, m_logcat, &Logcat::clearOnDevice);
    connect(m_logcatPanel, &LogcatPanel::noticeLinkActivated, this, [this](const QString &target) {
        if (target == QLatin1String("sdk"))
            m_androidSdkAct->trigger();
        else if (m_androidBar && androidAvailable())
            m_androidBar->showDeviceMenu();
    });
    auto open = [this](const QString &path, int line, int column) {
        m_editorHiddenByUser = false;
        if (m_editors->openFileAt(path, line, column))
            setEditorColumnVisible(true);
    };
    connect(m_logcatPanel->logcat(), &LogcatView::locationRequested, this, [open](const QString &path, int line) { open(path, line, 1); });
    connect(m_logcatPanel->runLog(), &SpringLogView::locationRequested, this, open);
    auto reveal = [this] {
        if (!m_rightStack->parentWidget()->isVisible()) {
            m_logcatPanel->showLogcat();
            showInRightPanel(m_logcatPanel);
        }
    };
    connect(m_logcatPanel->logcat(), &LogcatView::crashed, this, [this, reveal](const QString &summary, qint64 seq) {
        captureAndroidCrashScreen(seq);
        androidCrashChanges(seq);
        statusBar()->showMessage(summary.isEmpty() ? tr("The app crashed: the Logcat panel shows the exception (Fix with QODE is next to it)")
                                                   : tr("The app crashed: %1 (the Logcat panel shows it; Fix with QODE is next to it)").arg(summary),
                                 15000);
        reveal();
    });
    connect(m_logcatPanel->logcat(), &LogcatView::anrNoticed, this, [this, reveal](const QString &reason) {
        statusBar()->showMessage(reason.isEmpty() ? tr("The app is not responding (ANR): its main thread is blocked")
                                                  : tr("The app is not responding (ANR): %1").arg(reason),
                                 15000);
        reveal();
    });
    connect(m_logcatPanel->logcat(), &LogcatView::fixRequested, this, &MainWindow::fixAndroidCrash);
    connect(m_logcatPanel->logcat(), &LogcatView::changesRequested, this, &MainWindow::showAndroidCrashChanges);
    m_logcatPanel->logcat()->setRetracer([this](const QString &message) { return androidRetrace(message); });
    connect(m_logcatPanel->logcat(), &LogcatView::keepRuleRequested, this, [this](const QString &rule, const QString &summary) {
        const AndroidProject p = AndroidProject::detect(m_projects->root());
        if (const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule()))
            addAndroidKeepRules(m->path, {rule},
                                tr("A release build crashed: %1").arg(summary.size() > 100 ? summary.left(99) + QChar(0x2026) : summary));
    });
    connect(m_logcatPanel->logcat(), &LogcatView::processesWanted, m_logcat, &Logcat::listProcesses);
    updateAndroidLogcat();
    return m_logcatPanel;
}

void MainWindow::toggleLogcat()
{
    if (!androidAvailable())
        return;
    if (m_logcatPanel && rightPanelShows(m_logcatPanel)) {
        hideMedia();
        return;
    }
    showInRightPanel(logcatPanel());
    m_projectFiles->ensureFresh(); // stack frames are matched against the project's files
}

void MainWindow::stopAndroid()
{
    const bool wasLive = m_androidRunner->isRunning();
    if (wasLive)
        m_androidRunner->stop(); // the build / live reload ends with the app
    withAndroidTarget(true, [this](const AndroidTarget &t) {
        AndroidDevices::run(this, t.adb, {QStringLiteral("-s"), t.serial, QStringLiteral("shell"), QStringLiteral("am"), QStringLiteral("force-stop"), t.appId},
                            [this, t](int code, const QString &out) {
                                statusBar()->showMessage(code == 0 ? tr("Stopped %1 on %2").arg(t.appId, t.deviceLabel)
                                                                   : tr("Could not stop %1: %2").arg(t.appId, out),
                                                         6000);
                                pollAndroidApp();
                            });
    });
}

void MainWindow::restartAndroid()
{
    withAndroidTarget(true, [this](const AndroidTarget &t) {
        if (t.activity.isEmpty()) {
            statusBar()->showMessage(tr("No launcher activity in the manifest: nothing to start"), 6000);
            return;
        }
        // -S: force-stop first, so the app starts fresh (the installed build, not a new one).
        AndroidDevices::run(this, t.adb,
                            {QStringLiteral("-s"), t.serial, QStringLiteral("shell"), QStringLiteral("am"), QStringLiteral("start"), QStringLiteral("-S"),
                             QStringLiteral("-n"), t.appId + QLatin1Char('/') + t.activity},
                            [this, t](int code, const QString &out) {
                                // am prints "Error: Activity class … does not exist" with exit code 0 on older devices.
                                const bool failed = code != 0 || out.contains(QLatin1String("Error"));
                                statusBar()->showMessage(failed ? tr("Could not start %1: %2 (is it installed? Run installs it)")
                                                                      .arg(t.appId, out.section(QLatin1Char('\n'), -1).trimmed())
                                                                : tr("Restarted %1 on %2").arg(t.appId, t.deviceLabel),
                                                         failed ? 10000 : 5000);
                            });
    });
}

bool MainWindow::runAndroidTest(Document *doc, const QString &testClass, const QString &method, bool debug)
{
    const QString file = doc->filePath();
    if (!inAndroidModule(file))
        return false;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *m = moduleOfFile(p, file);
    if (!m)
        return false;
    const QString variant = variantOf(*m, p.pickVariant(SettingsManager::instance().androidVariant()));
    const QString set = QDir(m->dir).relativeFilePath(file).section(QLatin1Char('/'), 1, 1); // src/<set>/…
    const QString pre = taskPrefix(m->path);
    const QString gradle = gradleOf(root);
    const QString filter = method.isEmpty() ? testClass : testClass + QLatin1Char('.') + method;

    if (!set.startsWith(QLatin1String("androidTest"))) {
        // A JVM unit test: test<Variant>UnitTest, cleaned first so an up-to-date task still runs.
        const QString task = AndroidProject::task(QStringLiteral("test"), variant, QStringLiteral("UnitTest"));
        const int port = debug ? DebugSession::freePort() : 0;
        QString cmd = gradle + QStringLiteral(" --console=plain");
        if (debug)
            cmd += QStringLiteral(" --init-script ") + JvmTools::shellQuote(debugInitScript(port, true));
        cmd += QStringLiteral(" %1clean%2 %1%3 --tests %4")
                   .arg(pre, task.left(1).toUpper() + task.mid(1), task, JvmTools::shellQuote(filter));
        const QString simple = testClass.section(QLatin1Char('.'), -1);
        if (debug) {
            m_debugFile.clear();
            launchDebug(cmd, method.isEmpty() ? simple : simple + QLatin1Char('.') + method, root, port);
        } else {
            m_lastTestClass = testClass;
            m_lastTestFile = file;
            runInTerminal(cmd, root);
        }
        return true;
    }

    // An instrumented test: on the device, through the test build type's variant.
    const QString testVariant = testVariantOf(*m, variant);
    const QString appId = m->isApp() ? m->applicationIdOf(testVariant) : m->effectiveNamespace() + QStringLiteral(".test");
    withAndroidTarget(true, [this, root, pre, gradle, testVariant, appId, testClass, method, debug, file](const AndroidTarget &t) {
        const QString klass = method.isEmpty() ? testClass : testClass + QLatin1Char('#') + method;
        QString cmd = QStringLiteral("ANDROID_SERIAL=%1 %2 --console=plain %3%4 -Pandroid.testInstrumentationRunnerArguments.class=%5")
                          .arg(JvmTools::shellQuote(t.serial), gradle, pre,
                               AndroidProject::task(QStringLiteral("connected"), testVariant, QStringLiteral("AndroidTest")),
                               JvmTools::shellQuote(klass));
        if (!debug) {
            m_lastTestClass = testClass;
            m_lastTestFile = file;
            runInTerminal(cmd, root);
            return;
        }
        if (m_debug->isActive()) {
            if (QMessageBox::question(this, tr("Debug"), tr("A debug session is running. Stop it and start a new one?")) != QMessageBox::Yes)
                return;
            m_debug->stop(true);
        }
        // The runner waits for the debugger in the app's process (debug=true).
        cmd += QStringLiteral(" -Pandroid.testInstrumentationRunnerArguments.debug=true");
        m_debugFile.clear();
        const int port = DebugSession::freePort();
        const QString simple = testClass.section(QLatin1Char('.'), -1);
        const QString target = method.isEmpty() ? simple : simple + QLatin1Char('.') + method;
        m_androidDebug->begin(t.adb, t.serial, appId, port, [this, cmd, port, root, target] {
            debugPanel()->setTarget(target);
            breakpointsEdited(nullptr, nullptr);
            m_debugLanguage = QStringLiteral("jvm");
            m_debugPanel->setExceptionOptionVisible(true);
            m_debug->start(port, breakpointSpecs(), m_debugPanel->breakOnUncaught());
            m_androidSession = true;
            m_androidBar->setDebugging(true);
            showDebugPanel();
            runInTerminal(cmd, root);
        });
    });
    return true;
}

QStringList MainWindow::androidOutputs() const
{
    if (!m_projects->hasProject())
        return {};
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = chosenAppModule(p);
    if (!m)
        return {};
    const QString variant = variantOf(*m, p.pickVariant(SettingsManager::instance().androidVariant()));
    const AndroidProject::BuildType *bt = m->buildTypeOf(variant);
    // AGP's folders: apk/<flavors>/<buildType>/*.apk (apk/<buildType>/ without flavors) and bundle/<variant>/*.aab.
    QString apkDir = QStringLiteral("apk/");
    if (bt) {
        const QString flavors = variant.left(variant.size() - bt->name.size());
        apkDir += (flavors.isEmpty() ? QString() : flavors + QLatin1Char('/')) + bt->name;
    } else {
        apkDir += variant;
    }
    QList<QFileInfo> found;
    const QString outputs = m->dir + QStringLiteral("/build/outputs/");
    for (const QString &dir : {apkDir, QStringLiteral("bundle/") + variant}) {
        QDirIterator it(outputs + dir, {QStringLiteral("*.apk"), QStringLiteral("*.aab")}, QDir::Files);
        while (it.hasNext())
            found << QFileInfo(it.next());
    }
    std::sort(found.begin(), found.end(), [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() > b.lastModified(); });
    QStringList out;
    for (const QFileInfo &f : std::as_const(found))
        out << f.absoluteFilePath();
    return out;
}
