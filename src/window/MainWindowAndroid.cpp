#include "MainWindow.h"
#include "android/AndroidProject.h"
#include "android/AndroidSdk.h"
#include "android/AndroidSdkDialog.h"
#include "editor/EditorManager.h"
#include "jvm/JvmTools.h"
#include "platform/Platform.h"
#include "project/JvmProject.h"
#include "project/ProjectManager.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QAction>
#include <QActionGroup>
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
        const int java = Agp::minJava(p.agp().value);
        if (jdkMajor > 0 && java > jdkMajor)
            problems << tr("AGP %1 runs on Java %2 or newer; the project JDK is %3.").arg(p.agp().value).arg(java).arg(jdkMajor);
        QStringList tip{tr("Android Gradle plugin %1, declared in %2").arg(p.agp().value, where(p.agp()))};
        const QString minGradle = Agp::minGradle(p.agp().value);
        if (!minGradle.isEmpty())
            tip << tr("Needs Gradle %1+ and Java %2+.").arg(minGradle).arg(java);
        tip << problems;
        tip << (neededGradle.isEmpty() ? tr("Click to open the declaration.") : tr("Click to update the Gradle wrapper or open the declaration."));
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
    const AndroidProject::Module *best = nullptr; // the deepest module holding the file (the root project holds all)
    for (const AndroidProject::Module &m : p.modules())
        if (Platform::isUnder(path, m.dir) && (!best || m.dir.size() > best->dir.size()))
            best = &m;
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
