#include "window/MainWindow.h"

#include "android/AndroidProject.h"
#include "android/KeystoreDialog.h"
#include "android/ReleaseConfig.h"
#include "android/SignedBuild.h"
#include "android/SignedBuildDialog.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "gradle/GradleBuildView.h"
#include "gradle/GradlePanel.h"
#include "jvm/JvmTools.h"
#include "project/ProjectManager.h"
#include "tasks/TasksPanel.h"
#include "terminal/ProblemScanner.h"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>

// Release builds of Android apps: the signing key (KeystoreDialog), the signed build (SignedBuildDialog, SignedBuild),
// turning R8 on and adding rules to the module's rule file (ReleaseConfig).

namespace {
const AndroidProject::Module *moduleNamed(const AndroidProject &p, const QString &path)
{
    for (const AndroidProject::Module &m : p.modules())
        if (m.path == path)
            return &m;
    return nullptr;
}
} // namespace

void MainWindow::newAndroidKeystore()
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    auto *dlg = new KeystoreDialog(root, root.isEmpty() ? QString() : QFileInfo(root).fileName(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &KeystoreDialog::created, this, [this](const QString &path, const QString &alias) {
        statusBar()->showMessage(tr("Created %1 (key %2): back it up").arg(QDir::toNativeSeparators(path), alias), 10000);
    });
    dlg->open();
}

void MainWindow::generateSignedBuild()
{
    if (!m_projects->hasProject())
        return;
    if (m_signedBuildDialog) {
        m_signedBuildDialog->raise();
        m_signedBuildDialog->activateWindow();
        return;
    }
    if (!m_signedBuild) {
        m_signedBuild = new SignedBuild(this);
        m_signedProblems = new ProblemScanner;
        m_signedProblems->setFolders([this] { return m_projects->hasProject() ? QStringList{m_projects->root()} : QStringList(); });
        connect(this, &QObject::destroyed, this, [this] { delete m_signedProblems; });
        connect(m_signedBuild, &SignedBuild::line, this, [this](const QString &line) {
            const QList<BuildProblem> found = m_signedProblems->feed(line.toUtf8() + '\n');
            if (!found.isEmpty()) {
                m_tasks->addProblems(m_signedBuild, found);
                m_gradle->buildView()->addProblems(found);
            }
        });
        connect(m_signedBuild, &SignedBuild::started, this, [this] {
            m_signedProblems->reset();
            m_tasks->clearProblems(m_signedBuild);
        });
        connect(m_signedBuild, &SignedBuild::finished, this, [this](bool ok) {
            statusBar()->showMessage(ok ? tr("Signed build done") : tr("Signed build failed: Tasks > Problems and the dialog's output show why"), 8000);
            if (m_androidCheckDue && m_androidCheckTimer)
                m_androidCheckTimer->start(); // a save during the build
        });
    }
    const QString root = m_projects->root();
    auto *dlg = new SignedBuildDialog(root, m_signedBuild, [this](const QString &dir, const QString &variant) { return androidApkDir(dir, variant); }, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &SignedBuildDialog::enableShrinkingRequested, this, [this, dlg](const QString &module, const QString &buildType) {
        if (enableAndroidShrinking(module, buildType))
            QTimer::singleShot(0, dlg, [dlg] { dlg->refresh(); });
    });
    connect(dlg, &SignedBuildDialog::addRulesRequested, this,
            [this](const QString &module, const QStringList &rules, const QString &comment) { addAndroidKeepRules(module, rules, comment); });
    connect(dlg, &SignedBuildDialog::openFileRequested, this, [this](const QString &path) { m_editors->openFileAt(path, 1, 1); });
    connect(dlg, &SignedBuildDialog::showInFolderRequested, this, [](const QString &path) { FileManager::revealInFileManager(path); });
    m_signedBuildDialog = dlg;
    dlg->show();
}

bool MainWindow::enableAndroidShrinking(const QString &module, const QString &buildType)
{
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = moduleNamed(p, module);
    if (!m)
        return false;
    const QString rel = QDir(m_projects->root()).relativeFilePath(m->buildFile);
    if (Document *doc = m_editors->documentForPath(m->buildFile); doc && doc->isModified()) {
        QMessageBox::warning(this, tr("Turn On R8"), tr("%1 has unsaved changes. Save it first.").arg(rel));
        return false;
    }
    const AndroidProject::BuildType *bt = nullptr;
    for (const AndroidProject::BuildType &b : m->buildTypes)
        if (b.name == buildType)
            bt = &b;
    const bool kotlinDsl = m->buildFile.endsWith(QLatin1String(".kts"));
    const QString agp = p.agp().value;
    const bool newDsl = (bt && bt->optimizationBlock) || (!agp.isEmpty() && JvmTools::compareVersions(agp, QStringLiteral("9.3")) >= 0);
    const QString text = resourceText(m->buildFile);
    QString error;
    const QList<ResourceXml::Edit> edits = ReleaseConfig::enableShrinking(text, kotlinDsl, bt, buildType, newDsl, &error);
    if (edits.isEmpty()) {
        QMessageBox::warning(this, tr("Turn On R8"), error.isEmpty() ? tr("R8 already seems to be on in %1.").arg(rel) : tr("Could not change %1: %2").arg(rel, error));
        return false;
    }
    const QString what = newDsl ? QStringLiteral("optimization { enable = true }")
                         : kotlinDsl ? QStringLiteral("isMinifyEnabled = true, isShrinkResources = true")
                                     : QStringLiteral("minifyEnabled true, shrinkResources true");
    QMessageBox box(QMessageBox::Question, tr("Turn On R8"),
                    tr("Add %1 to the %2 build type in %3?").arg(what, buildType, rel), QMessageBox::NoButton, this);
    box.setInformativeText(tr("R8 then removes unused code and resources and renames classes in %1 builds. Code that finds "
                              "classes by name (Gson, reflection) needs keep rules.")
                               .arg(buildType));
    box.addButton(tr("Turn On"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    if (box.exec() == QMessageBox::Cancel)
        return false;
    if (!applyResourceEdits(m->buildFile, edits, &error)) {
        QMessageBox::warning(this, tr("Turn On R8"), tr("Could not change %1: %2").arg(rel, error));
        return false;
    }
    // The legacy lines name proguard-rules.pro: give it a file to read.
    const QString pro = m->dir + QStringLiteral("/proguard-rules.pro");
    if (!newDsl && !QFileInfo::exists(pro)) {
        QString ignored;
        applyResourceEdits(pro, {ResourceXml::Edit{0, 0, QStringLiteral("# Keep rules for R8 (release builds): classes found only by reflection.\n")}},
                           &ignored);
    }
    statusBar()->showMessage(tr("R8 is on for %1 builds of %2").arg(buildType, module), 8000);
    reapplyAndroidDiagnostics(); // the keep rule hints follow the build type's R8 setting
    return true;
}

void MainWindow::reapplyAndroidDiagnostics()
{
    for (Document *d : m_editors->documents())
        if (d->filePath().endsWith(QLatin1String(".kt")) || d->filePath().endsWith(QLatin1String(".java")))
            applyDiagnostics(d->filePath());
}

bool MainWindow::addAndroidKeepRules(const QString &module, const QStringList &rules, const QString &comment)
{
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = moduleNamed(p, module);
    if (!m || rules.isEmpty())
        return false;
    const QString file = m->keepRulesFile();
    const QString rel = QDir(m_projects->root()).relativeFilePath(file);
    const QString existing = QFileInfo::exists(file) ? resourceText(file) : QString();
    const QString add = ReleaseConfig::rulesToAppend(existing, rules, comment);
    if (add.isEmpty()) {
        statusBar()->showMessage(tr("%1 already has these rules").arg(rel), 6000);
        return true;
    }
    QString error;
    if (!applyResourceEdits(file, {ResourceXml::Edit{int(existing.size()), 0, add}}, &error)) {
        QMessageBox::warning(this, tr("Keep Rules"), tr("Could not change %1: %2").arg(rel, error));
        return false;
    }
    statusBar()->showMessage(tr("Added %n rule(s) to %1", nullptr, int(rules.size())).arg(rel), 8000);
    reapplyAndroidDiagnostics();
    return true;
}
