// Compose helpers: ▶ Run Preview / Debug on a @Preview function (ui-tooling's PreviewActivity on the device, after the
// same build and install as Run), and the manifest entry of an activity made with New Kotlin Class/File.
#include "MainWindow.h"

#include "android/AndroidBar.h"
#include "android/AndroidProject.h"
#include "android/ComposePreview.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "project/VersionCatalog.h"
#include "settings/SettingsManager.h"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStatusBar>

void MainWindow::runComposePreview(Document *doc, const QString &cls, const QString &function, const QString &provider, bool debug)
{
    if (!m_projects->hasProject())
        return;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *own = p.moduleOf(doc->filePath());
    // The preview runs inside an app: the file's own module when it is one, else the app chosen in the bar (which
    // depends on the library the file is in).
    const AndroidProject::Module *app = own && own->isApp() ? own : p.appModule(SettingsManager::instance().androidModule());
    if (!app) {
        statusBar()->showMessage(tr("No Android application module to show the preview in"), 6000);
        return;
    }
    const QString variant = app->variantLike(p.pickVariant(SettingsManager::instance().androidVariant()));
    const AndroidProject::BuildType *bt = app->buildTypeOf(variant);
    const QString buildType = bt ? bt->name : variant;

    // PreviewActivity comes with ui-tooling (debugImplementation in Android Studio's and QODE's templates).
    if (!ensureComposeTooling(root, own ? own->buildFile : app->buildFile, app->buildFile, tr("Run Preview"),
                              tr("Showing a preview on a device needs Compose's ui-tooling library (its PreviewActivity) in debug builds.")))
        return;
    ComposePreview::Tooling tooling = ComposePreview::tooling(root, app->buildFile);
    if (!tooling.declared && own && own != app)
        tooling = ComposePreview::tooling(root, own->buildFile);
    if (!tooling.inBuildType(buildType)) {
        statusBar()->showMessage(tr("ui-tooling is only in builds its %1 names, not in %2: choose a debug variant to run previews")
                                     .arg(tooling.configuration, variant),
                                 10000);
        return;
    }
    if (debug && bt && !bt->debuggable) {
        statusBar()->showMessage(tr("The %1 variant is not debuggable: choose a debug variant to debug the preview").arg(variant), 8000);
        return;
    }
    const QString composable = cls + QLatin1Char('.') + function;
    withAndroidTarget(true, [this, composable, provider, debug](const AndroidTarget &found) {
        AndroidTarget t = found;
        t.activity = QLatin1String(ComposePreview::kActivity);
        if (debug)
            beginAndroidDebug(t, composable, provider);
        else
            startAndroidRunner(t, m_androidBar->isLive(), false, composable, provider);
    }, app->path);
}

bool MainWindow::ensureComposeTooling(const QString &root, const QString &ownBuildFile, const QString &appBuildFile, const QString &title,
                                      const QString &why)
{
    ComposePreview::Tooling tooling = ComposePreview::tooling(root, appBuildFile);
    if (!tooling.declared && !Platform::samePath(ownBuildFile, appBuildFile))
        tooling = ComposePreview::tooling(root, ownBuildFile);
    if (tooling.declared)
        return true;
    const ComposePreview::Addition add = ComposePreview::addTooling(root, appBuildFile);
    const QString file = QDir(root).relativeFilePath(appBuildFile);
    if (!add.error.isEmpty()) {
        QMessageBox::information(this, title,
                                 tr("%1 %2 does not declare it, and QODE cannot add it by itself (%3): add "
                                    "debugImplementation(\"androidx.compose.ui:ui-tooling\") with your Compose version.")
                                     .arg(why, file, add.error));
        return false;
    }
    QString text = tr("%1\n\nAdd this line to %2?\n\n    %3").arg(why, file, add.line);
    if (!add.catalogText.isEmpty())
        text += tr("\n\nand its entry to %1").arg(QDir(root).relativeFilePath(VersionCatalog::fileFor(root)));
    if (QMessageBox::question(this, title, text) != QMessageBox::Yes)
        return false;
    if (!m_editors->saveAll()) // the build file may be open with changes
        return false;
    QString error;
    if (!add.catalogText.isEmpty() && !FileManager::writeText(VersionCatalog::fileFor(root), add.catalogText, &error)) {
        QMessageBox::warning(this, title, tr("Could not write the version catalog: %1").arg(error));
        return false;
    }
    if (!FileManager::writeText(appBuildFile, add.buildText, &error)) {
        QMessageBox::warning(this, title, tr("Could not write %1: %2").arg(file, error));
        return false;
    }
    m_editors->reloadIfChangedOnDisk(appBuildFile);
    if (!add.catalogText.isEmpty())
        m_editors->reloadIfChangedOnDisk(VersionCatalog::fileFor(root));
    return true;
}

void MainWindow::offerManifestActivity(const QString &activityClass, const QString &dir)
{
    if (!m_projects->hasProject())
        return;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.moduleOf(dir);
    if (!m)
        return;
    const QString manifest = m->manifest.file;
    if (Document *open = manifest.isEmpty() ? nullptr : m_editors->documentForPath(manifest); open && open->isModified() && !m_editors->saveAll())
        return;
    QString text;
    if (manifest.isEmpty() || !FileManager::readText(manifest, &text)) {
        statusBar()->showMessage(tr("No AndroidManifest.xml found for %1: declare the activity there").arg(m->path), 8000);
        return;
    }
    const QString ns = m->effectiveNamespace();
    const QString name = !ns.isEmpty() && activityClass.startsWith(ns + QLatin1Char('.')) ? activityClass.mid(ns.size()) : activityClass;
    if (text.contains(QStringLiteral("\"%1\"").arg(name)) || text.contains(QStringLiteral("\"%1\"").arg(activityClass)))
        return; // declared already
    const int close = int(text.lastIndexOf(QLatin1String("</application>")));
    if (close < 0) {
        statusBar()->showMessage(tr("%1 has no <application> element: declare the activity there").arg(QFileInfo(manifest).fileName()), 8000);
        return;
    }
    // Indented like the manifest's other activities (or the application's children).
    static const QRegularExpression childIndent(QStringLiteral(R"(\n([ \t]+)<activity\b)"));
    const QRegularExpressionMatch im = childIndent.match(text);
    const int lineStart = int(text.lastIndexOf(QLatin1Char('\n'), close)) + 1;
    const QString appIndent = text.mid(lineStart, close - lineStart);
    const QString indent = im.hasMatch() ? im.captured(1) : appIndent + QStringLiteral("    ");
    const QString entry = QStringLiteral("%1<activity\n%1    android:name=\"%2\"\n%1    android:exported=\"false\" />\n").arg(indent, name);
    const QString rel = QDir(m_projects->root()).relativeFilePath(manifest);
    if (QMessageBox::question(this, tr("New Activity"),
                              tr("An activity must be declared in the manifest to start. Add it to %1?\n\n%2").arg(rel, entry.trimmed()))
        != QMessageBox::Yes)
        return;
    const bool ownLine = text.mid(lineStart, close - lineStart).trimmed().isEmpty();
    const QString updated = ownLine ? text.left(lineStart) + entry + text.mid(lineStart)
                                    : text.left(close) + QLatin1Char('\n') + entry + text.mid(close);
    QString error;
    if (!FileManager::writeText(manifest, updated, &error)) {
        QMessageBox::warning(this, tr("New Activity"), tr("Could not write %1: %2").arg(rel, error));
        return;
    }
    m_editors->reloadIfChangedOnDisk(manifest);
    statusBar()->showMessage(tr("Declared %1 in %2").arg(name, rel), 5000);
}
