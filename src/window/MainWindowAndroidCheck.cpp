// Android code in the editor: the build check after a save (AndroidCheck), the Kotlin server's false errors in Android
// modules, and AGP's Compose Preview task that breaks the server's import. See dev-docs/android.md, "Diagnostics".
#include "MainWindow.h"
#include "android/AndroidCheck.h"
#include "android/SignedBuild.h"
#include "android/AndroidProject.h"
#include "android/AndroidRunner.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "gradle/GradleBuildView.h"
#include "gradle/GradleEvents.h"
#include "gradle/GradlePanel.h"
#include "jvm/JvmTools.h"
#include "lsp/LspManager.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"
#include "tasks/TasksPanel.h"
#include "terminal/Terminal.h"
#include "terminal/TerminalPanel.h"

#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTextBlock>
#include <QTimer>

namespace {

// Files whose save can change what the build check finds.
bool checkWorthy(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    const QString suffix = QFileInfo(path).suffix();
    if (suffix == QLatin1String("kt") || suffix == QLatin1String("java") || suffix == QLatin1String("kts") || suffix == QLatin1String("gradle"))
        return true;
    if (name == QLatin1String("gradle.properties") || name.endsWith(QLatin1String(".versions.toml")))
        return true;
    return suffix == QLatin1String("xml") && (name == QLatin1String("AndroidManifest.xml") || path.contains(QLatin1String("/res/")));
}

// The 0-based line `line` of `path`: the open document's text, else the file's.
QString lineOf(EditorManager *editors, const QString &path, int line)
{
    if (Document *d = editors->documentForPath(path))
        return d->textDocument()->findBlockByNumber(line).text();
    QString text;
    if (!FileManager::readText(path, &text))
        return {};
    return text.section(QLatin1Char('\n'), line, line);
}

QString strippedMessage(QString m)
{
    m = m.trimmed();
    if (m.endsWith(QLatin1Char('.')))
        m.chop(1);
    return m;
}

// The newest R.jar a module's build wrote (AGP keeps the compile-time R class there), as ms since the epoch; 0 when none.
qint64 newestRJar(const QString &moduleDir)
{
    qint64 newest = 0;
    const QString base = moduleDir + QStringLiteral("/build/intermediates/");
    for (const char *kind : {"compile_and_runtime_not_namespaced_r_class_jar", "compile_and_runtime_r_class_jar", "compile_r_class_jar"}) {
        const QDir variants(base + QLatin1String(kind));
        for (const QString &v : variants.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QDir tasks(variants.filePath(v));
            for (const QString &t : tasks.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                const QFileInfo jar(tasks.filePath(t) + QStringLiteral("/R.jar"));
                if (jar.isFile())
                    newest = qMax(newest, jar.lastModified().toMSecsSinceEpoch());
            }
        }
    }
    return newest;
}

const QString kPreviewProperty = QStringLiteral("android.onlyEnableUnitTestForTheTestedBuildType");

} // namespace

void MainWindow::setupAndroidCheck()
{
    m_androidCheck = new AndroidCheck(this);
    m_androidCheck->setResourceResolver([this](const QString &id, const QString &file, int line, QString *path, int *outLine) {
        return m_projects->hasProject() && AndroidProject::detect(m_projects->root()).resourceSource(id, file, line, path, outLine);
    });
    m_androidCheckTimer = new QTimer(this);
    m_androidCheckTimer->setSingleShot(true);
    m_androidCheckTimer->setInterval(700); // Save All writes several files: one check
    connect(m_androidCheckTimer, &QTimer::timeout, this, &MainWindow::runAndroidCheck);
    connect(m_androidCheck, &AndroidCheck::finished, this, &MainWindow::androidCheckFinished);

    connect(m_androidCheckAct, &QAction::toggled, this, [this](bool on) {
        SettingsManager::instance().setAndroidBuildCheck(on);
        if (!on) {
            m_androidCheck->cancel();
            m_androidCheckTimer->stop();
            m_androidCheckDue = false;
            m_tasks->clearProblems(m_androidCheck);
            for (const BuildProblem &b : m_androidCheck->problems())
                applyDiagnostics(b.path);
        }
    });
    connect(&SettingsManager::instance(), &SettingsManager::projectSettingsChanged, this, [this] {
        const QSignalBlocker block(m_androidCheckAct);
        m_androidCheckAct->setChecked(SettingsManager::instance().androidBuildCheck());
    });

    connect(m_editors, &EditorManager::documentSaved, this, [this](Document *doc) { scheduleAndroidCheck(doc->filePath()); });
    // A file edited after the check: its squiggles from the check no longer sit on the right text.
    connect(m_editors, &EditorManager::documentStateChanged, this, [this] {
        Document *d = m_editors->currentDocument();
        if (!d || !d->isModified())
            return;
        for (const BuildProblem &b : m_androidCheck->problems())
            if (Platform::samePath(b.path, d->filePath())) {
                applyDiagnostics(d->filePath());
                return;
            }
    });
    // A file opened after the check: its errors show at once (files no language server checks, XML, get nothing else).
    connect(m_editors, &EditorManager::documentAdded, this, [this](Document *doc) {
        for (const BuildProblem &b : m_androidCheck->problems())
            if (Platform::samePath(b.path, doc->filePath())) {
                QTimer::singleShot(0, this, [this, path = doc->filePath()] { applyDiagnostics(path); });
                return;
            }
    });
    // A build of the user's ended: a save that came meanwhile is checked now.
    auto buildEnded = [this] {
        if (m_androidCheckDue)
            m_androidCheckTimer->start();
    };
    connect(m_androidRunner, &AndroidRunner::finished, this, buildEnded);
    connect(m_gradle->buildView(), &GradleBuildView::buildFinished, this, buildEnded);
    // The project changed: start over.
    auto reset = [this] {
        m_androidCheck->cancel();
        m_androidCheckTimer->stop();
        m_androidCheckDue = false;
        m_androidCheckErrors = -1;
        m_tasks->clearProblems(m_androidCheck);
        m_androidHiddenR.clear();
        m_androidPathCache.clear();
        m_composePreviewFailed.clear();
        m_androidRStamp = 0;
        if (m_projects->hasProject()) {
            const AndroidProject p = AndroidProject::detect(m_projects->root());
            if (const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule()))
                m_androidRStamp = newestRJar(m->dir); // what the Kotlin server will read when it starts
        }
    };
    connect(m_projects, &ProjectManager::projectOpened, this, reset);
    connect(m_projects, &ProjectManager::projectClosed, this, reset);

    m_lsp->setDiagnosticFilter([this](const QString &path, const LspDiagnostic &d) { return hideAndroidDiagnostic(path, d); });
    connect(m_lsp, &LspManager::buildImportFailed, this, &MainWindow::androidImportFailed);
}

bool MainWindow::androidBuildBusy() const
{
    if (m_androidRunner && m_androidRunner->isRunning())
        return true; // live reload compiles on every save anyway
    if (m_signedBuild && m_signedBuild->isRunning())
        return true;
    if (!m_projects->hasProject())
        return false;
    // A Gradle build QODE started in the terminal (the events file of the init script) that has not ended.
    bool commandRunning = false;
    for (const TerminalPanel::Pane &p : m_terminal->panes())
        commandRunning = commandRunning || p.terminal->commandRunning();
    if (!commandRunning)
        return false;
    QFile f(GradleEvents::eventsFile(m_projects->root()));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const GradleEvents::Build b = GradleEvents::parseLast(QString::fromUtf8(f.readAll()));
    return b.start > 0 && b.end == 0 && QDateTime::currentMSecsSinceEpoch() - b.start < 30 * 60 * 1000;
}

void MainWindow::scheduleAndroidCheck(const QString &savedFile)
{
    if ((!m_androidCheckAct->isChecked() && !composePreviewShown()) || !m_projects->hasProject() || !checkWorthy(savedFile))
        return;
    const QString root = m_projects->root();
    if (!Platform::isUnder(savedFile, root) || !androidAvailable())
        return;
    // A build file anywhere in the build, else a file of an Android module.
    const bool build = savedFile.endsWith(QLatin1String(".gradle.kts")) || savedFile.endsWith(QLatin1String(".gradle"))
                       || savedFile.endsWith(QLatin1String(".versions.toml")) || savedFile.endsWith(QLatin1String("gradle.properties"));
    if (!build && !inAndroidModule(savedFile))
        return;
    if (build)
        m_androidPathCache.clear();
    m_androidCheckTimer->start();
}

void MainWindow::runAndroidCheck()
{
    // The Compose Preview panel builds with the check even when the check is off (its errors then stay hidden).
    if (!m_projects->hasProject() || (!m_androidCheckAct->isChecked() && !composePreviewShown()))
        return;
    if (androidBuildBusy()) {
        m_androidCheckDue = true;
        return;
    }
    m_androidCheckDue = false;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    // The application module compiles the libraries it uses too, so their errors come with it.
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m && !p.modules().isEmpty())
        m = &p.modules().first();
    if (!m)
        return;
    const QString variant = m->variantLike(p.pickVariant(SettingsManager::instance().androidVariant()));
    if (variant.isEmpty())
        return;
    applyAndroidEnvironment(root);
    m_androidCheck->check(root, m->path, variant, m->isApp(), composePreviewCheckArgs(root));
}

void MainWindow::androidCheckFinished(bool compiled, bool failedToRun, const QString &reason)
{
    composePreviewBuilt(compiled, failedToRun, reason);
    if (!m_androidCheckAct->isChecked())
        return; // ran for the previews only
    m_androidAgent.checkReason = failedToRun ? (reason.isEmpty() ? tr("Gradle failed before compiling") : reason) : QString();
    if (failedToRun) {
        if (!reason.isEmpty())
            statusBar()->showMessage(tr("Android build check could not compile: %1").arg(reason), 10000);
        return; // what is listed stays: nothing new is known
    }
    QSet<QString> touched;
    for (const BuildProblem &b : m_tasks->problems())
        touched.insert(b.path);
    m_tasks->clearProblems(m_androidCheck);
    // Run's own build reported the same compile errors earlier; this check is newer.
    if (m_androidRunner && !m_androidRunner->isRunning())
        m_tasks->clearProblems(m_androidRunner);
    const QList<BuildProblem> &found = m_androidCheck->problems();
    if (!found.isEmpty())
        m_tasks->addProblems(m_androidCheck, found);
    for (const BuildProblem &b : found)
        touched.insert(b.path);
    for (const QString &path : std::as_const(touched))
        applyDiagnostics(path);
    const int errors = int(found.size());
    if (errors > 0)
        statusBar()->showMessage(tr("Android build check: %n error(s); Tasks > Problems lists them", nullptr, errors), 6000);
    else if (m_androidCheckErrors > 0 && compiled)
        statusBar()->showMessage(tr("✓ Android build check: it compiles again"), 4000);
    m_androidCheckErrors = errors;
    restartKotlinForResources();
}

// --- the Kotlin server's view of Android code -----------------------------------------------------------------------

bool MainWindow::hideAndroidDiagnostic(const QString &path, const LspDiagnostic &d)
{
    if (d.server != QLatin1String("kotlin") || !path.endsWith(QLatin1String(".kt")) || !m_projects->hasProject())
        return false;
    auto cached = m_androidPathCache.find(path);
    if (cached == m_androidPathCache.end())
        cached = m_androidPathCache.insert(path, inAndroidModule(path));
    if (!cached.value())
        return false;

    // R: the server reads the generated R class only when it imports the build (and not at all before the first build),
    // so it calls R and every resource added since unresolved. The build check reports the real ones.
    static const QRegularExpression unresolved(QStringLiteral(R"(^Unresolved reference '(\w+)'\.?$)"));
    if (const QRegularExpressionMatch m = unresolved.match(d.message); m.hasMatch()) {
        const QString before = lineOf(m_editors, path, d.startLine).left(d.startColumn);
        static const QRegularExpression rType(QStringLiteral(R"((?:^|[^\w.])R\.(?:\w+\.)?$)")); // R.string.| R.
        const bool r = m.captured(1) == QLatin1String("R") ? !before.endsWith(QLatin1Char('.')) : rType.match(before).hasMatch();
        if (r) {
            m_androidHiddenR.insert(path);
            return true;
        }
        return false;
    }
    // Composable functions start with a capital letter (Compose's naming rule); the server's generic Kotlin naming check
    // does not know that. @Composable may sit on the function's line or above it, among other annotations, comments
    // and annotation arguments spread over several lines; the previous declaration (a line ending a block or
    // statement, or another fun) ends the search.
    if (d.message.startsWith(QLatin1String("Function name '")) && d.message.contains(QLatin1String("should start with a lowercase letter"))) {
        for (int line = d.startLine, seen = 0; line >= 0 && seen < 20; --line, ++seen) {
            const QString text = lineOf(m_editors, path, line).trimmed();
            if (text.contains(QLatin1String("@Composable")))
                return true;
            if (line < d.startLine
                && (text.endsWith(QLatin1Char('}')) || text.endsWith(QLatin1Char(';')) || text.contains(QLatin1String("fun "))))
                break;
        }
    }
    return false;
}

void MainWindow::restartKotlinForResources()
{
    if (m_androidHiddenR.isEmpty() || !m_projects->hasProject())
        return;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m)
        return;
    // Only when the R class first appears: the server imports it as a new library. A changed R.jar it never reads again,
    // restarted or not: its index (QodeFiles::kotlinIndexHome()/JetBrains/IntelliJServer/workspaces/<hash>) keeps the jar's old contents, so resources added
    // later stay unknown to it (the filter hides those errors; the build check reports the real ones).
    if (m_androidRStamp > 0)
        return;
    const qint64 stamp = newestRJar(m->dir);
    if (stamp <= 0)
        return;
    m_androidRStamp = stamp;
    m_androidHiddenR.clear();
    statusBar()->showMessage(tr("Restarting the Kotlin language server so it knows the app's resources (R)"), 5000);
    m_lsp->restart(QStringLiteral("kotlin"));
}

QVector<LspDiagnostic> MainWindow::androidCheckDiagnostics(const QString &path, const QVector<LspDiagnostic> &shown) const
{
    QVector<LspDiagnostic> out;
    if (!m_androidCheck || !m_androidCheckAct || !m_androidCheckAct->isChecked())
        return out;
    Document *doc = m_editors->documentForPath(path);
    if (!doc || doc->isModified())
        return out; // edited since: the lines may have moved
    for (const BuildProblem &b : m_androidCheck->problems()) {
        if (!Platform::samePath(b.path, path))
            continue;
        LspDiagnostic d;
        d.startLine = d.endLine = qMax(0, b.line - 1);
        d.startColumn = qMax(0, b.column - 1);
        // Underline the word at the column (the compiler gives only its start).
        const QString text = doc->textDocument()->findBlockByNumber(d.startLine).text();
        int end = d.startColumn;
        while (end < text.size() && (text.at(end).isLetterOrNumber() || text.at(end) == QLatin1Char('_')))
            ++end;
        d.endColumn = qMax(end, d.startColumn + 1);
        d.severity = LspDiagnostic::Error;
        d.message = b.message;
        d.source = QStringLiteral("Android build");
        d.server = QStringLiteral("android-build");
        bool duplicate = false;
        for (const LspDiagnostic &s : shown)
            duplicate = duplicate || (s.startLine == d.startLine && strippedMessage(s.message) == strippedMessage(d.message));
        if (!duplicate)
            out << d;
    }
    return out;
}

// --- AGP's Compose Preview task ---------------------------------------------------------------------------------------

void MainWindow::androidImportFailed(const QString &serverId, const QString &logFile)
{
    if (serverId != QLatin1String("kotlin") || !m_projects->hasProject())
        return;
    // Any other reason: the LSP button keeps it (LspManager's importError); a line in the status bar says it happened.
    auto otherReason = [this] {
        QString reason;
        for (const LspManager::ServerState &st : m_lsp->servers(false))
            if (st.id == QLatin1String("kotlin"))
                reason = st.importError.section(QLatin1Char('\n'), 0, 0);
        if (reason.size() > 140)
            reason = reason.left(139) + QStringLiteral("…");
        statusBar()->showMessage(tr("The Kotlin language server could not import the Gradle build, so it knows no libraries: %1 "
                                    "(details on the LSP button)").arg(reason),
                                 20000);
    };
    QFile f(logFile);
    if (logFile.isEmpty() || !f.open(QIODevice::ReadOnly)) {
        otherReason();
        return;
    }
    if (f.size() > 1024 * 1024)
        f.seek(f.size() - 1024 * 1024);
    const QString tail = QString::fromUtf8(f.readAll());
    static const QRegularExpression failed(QStringLiteral(R"(Compose Preview failed for '([^']+)')"));
    QRegularExpressionMatchIterator it = failed.globalMatch(tail);
    QString module;
    while (it.hasNext())
        module = it.next().captured(1);
    const int lastImport = int(tail.lastIndexOf(QLatin1String("Unable to import a Gradle project")));
    if (module.isEmpty() || tail.lastIndexOf(QLatin1String("Compose Preview failed for")) > lastImport + 200000) {
        otherReason();
        return;
    }
    m_composePreviewFailed = module;
    updateJvmStatus();
    statusBar()->showMessage(tr("The Kotlin language server could not import the project: AGP's Compose Preview task fails in %1. "
                                "Click the ⚠ AGP button in the status bar to fix it").arg(module),
                             20000);
}

QStringList MainWindow::composePreviewGaps(const QString &root) const
{
    const AndroidProject p = AndroidProject::detect(root);
    if (p.agp().isEmpty())
        return {};
    // The task came with AGP 9.5; a failed import names it on any version.
    if (JvmTools::compareVersions(p.agp().value, QStringLiteral("9.5")) < 0 && m_composePreviewFailed.isEmpty())
        return {};
    QStringList out;
    for (const AndroidProject::Module &m : p.modules()) {
        if (!m.compose || m.buildFile.isEmpty())
            continue;
        QString text;
        if (FileManager::readText(m.buildFile, &text) && !text.contains(QRegularExpression(QStringLiteral(R"((?:is)?[Ii]ncludeAndroidResources\s*=\s*true)"))))
            out << m.buildFile;
    }
    if (out.isEmpty() && m_composePreviewFailed.isEmpty())
        return {};
    QString props;
    FileManager::readText(root + QStringLiteral("/gradle.properties"), &props);
    if (!props.contains(QRegularExpression(QStringLiteral("(?m)^\\s*") + QRegularExpression::escape(kPreviewProperty) + QStringLiteral("\\s*=\\s*false"))))
        out << root + QStringLiteral("/gradle.properties");
    return out;
}

void MainWindow::fixComposePreviewTask()
{
    if (!m_projects->hasProject())
        return;
    const QString root = m_projects->root();
    const QStringList files = composePreviewGaps(root);
    if (files.isEmpty())
        return;
    QStringList edits;
    for (const QString &f : files)
        edits << (f.endsWith(QLatin1String("gradle.properties"))
                      ? tr("• %1: %2=false").arg(QDir(root).relativeFilePath(f), kPreviewProperty)
                      : tr("• %1: testOptions { unitTests.%2 = true } in android { }")
                            .arg(QDir(root).relativeFilePath(f),
                                 f.endsWith(QLatin1String(".kts")) ? QStringLiteral("isIncludeAndroidResources") : QStringLiteral("includeAndroidResources")));
    QMessageBox box(QMessageBox::Warning, tr("Compose Preview task"),
                    tr("AGP 9.5 creates a Compose Preview task for every Compose variant. Creating it fails unless that variant has "
                       "unit tests that see the Android resources, and then anything that loads every task fails too: the Kotlin "
                       "language server's import (no completion or navigation) and the Gradle panel's task list. Android Studio's "
                       "own Empty Activity project has this problem.\n\nQODE can add what the task needs (the release unit tests are "
                       "then enabled too):\n\n%1")
                        .arg(edits.join(QLatin1Char('\n'))),
                    QMessageBox::Cancel, this);
    QPushButton *apply = box.addButton(tr("Add It"), QMessageBox::AcceptRole);
    box.setDefaultButton(apply);
    box.exec();
    if (box.clickedButton() != apply)
        return;
    QStringList failed;
    for (const QString &f : files) {
        QString text, error;
        FileManager::readText(f, &text); // gradle.properties may not exist yet
        if (f.endsWith(QLatin1String("gradle.properties"))) {
            if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
                text += QLatin1Char('\n');
            text += QStringLiteral("# AGP 9.5's Compose Preview task needs unit tests for every build type, not only the tested one.\n") +
                    kPreviewProperty + QStringLiteral("=false\n");
        } else {
            const int end = AndroidProject::androidBlockEnd(text);
            if (end < 0) {
                failed << QDir(root).relativeFilePath(f);
                continue;
            }
            const QString prop = f.endsWith(QLatin1String(".kts")) ? QStringLiteral("isIncludeAndroidResources") : QStringLiteral("includeAndroidResources");
            static const QRegularExpression testOptions(QStringLiteral(R"(\btestOptions\s*\{)"));
            const QRegularExpressionMatch existing = testOptions.match(text.left(end));
            if (existing.hasMatch()) // add the line inside the block the build already has
                text.insert(int(existing.capturedEnd()), QStringLiteral("\n        unitTests.%1 = true").arg(prop));
            else
                text.insert(end, QStringLiteral("    testOptions {\n        unitTests.%1 = true\n    }\n").arg(prop));
        }
        if (!FileManager::writeText(f, text, &error))
            failed << QDir(root).relativeFilePath(f) + QStringLiteral(" (") + error + QLatin1Char(')');
    }
    if (!failed.isEmpty()) {
        QMessageBox::warning(this, tr("Compose Preview task"), tr("QODE could not change:\n%1").arg(failed.join(QLatin1Char('\n'))));
        return;
    }
    m_composePreviewFailed.clear();
    updateJvmStatus();
    restartJvmServers(); // they import the build again
    statusBar()->showMessage(tr("Compose Preview task fixed: the Kotlin language server imports the project again"), 8000);
}
