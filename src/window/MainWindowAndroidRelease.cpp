#include "window/MainWindow.h"

#include "android/AndroidProject.h"
#include "android/BuildSize.h"
#include "android/BuildSizeDialog.h"
#include "android/KeepRuleCheck.h"
#include "android/KeystoreDialog.h"
#include "android/ReleaseConfig.h"
#include "android/Retrace.h"
#include "android/LogcatPanel.h"
#include "settings/SettingsManager.h"
#include "android/SignedBuild.h"
#include "android/SignedBuildDialog.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "dialogs/FileDialogs.h"
#include "filesystem/FileManager.h"
#include "gradle/GradleBuildView.h"
#include "gradle/GradlePanel.h"
#include "jvm/JvmTools.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "tasks/TasksPanel.h"
#include "terminal/ProblemScanner.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QDirIterator>
#include <QPointer>
#include <QTextCursor>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QSet>
#include <QThread>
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
bool isTestPath(const QString &path)
{
    return path.contains(QLatin1String("/src/test")) || path.contains(QLatin1String("/src/androidTest"));
}

// The text declaring `qualified` ("com.app.User", "com.app.Outer$Inner") in the build's sources: <set>/(java|kotlin)/
// com/app/User.kt or .java, else any file of that package folder declaring the class. "" when no module has it (a
// library's class).
QString declarationText(const AndroidProject &p, const QString &qualified, const std::function<QString(const QString &)> &read)
{
    const QString outer = qualified.section(QLatin1Char('$'), 0, 0);
    const QString pkgPath = outer.section(QLatin1Char('.'), 0, -2).replace(QLatin1Char('.'), QLatin1Char('/'));
    const QString simple = outer.section(QLatin1Char('.'), -1);
    const QRegularExpression decl(QStringLiteral(R"(\b(?:class|object|interface|record)\s+%1\b)").arg(QRegularExpression::escape(simple)));
    QStringList dirs;
    for (const AndroidProject::Module &m : p.modules()) {
        QDirIterator sets(m.dir + QStringLiteral("/src"), QDir::Dirs | QDir::NoDotAndDotDot);
        while (sets.hasNext()) {
            const QString set = sets.next();
            for (const char *lang : {"java", "kotlin"})
                dirs << set + QLatin1Char('/') + QLatin1String(lang) + QLatin1Char('/') + pkgPath;
        }
    }
    for (const QString &d : std::as_const(dirs))
        for (const char *ext : {".kt", ".java"}) {
            const QString f = d + QLatin1Char('/') + simple + QLatin1String(ext);
            if (QFileInfo(f).isFile())
                return read(f);
        }
    for (const QString &d : std::as_const(dirs)) {
        const QFileInfoList files = QDir(d).entryInfoList({QStringLiteral("*.kt"), QStringLiteral("*.java")}, QDir::Files);
        for (const QFileInfo &fi : files) {
            const QString t = read(fi.absoluteFilePath());
            if (decl.match(t).hasMatch())
                return t;
        }
    }
    return QString();
}

QString keepMessage(const KeepRuleCheck::Use &u, const QString &simple)
{
    if (u.library == QLatin1String("Firebase"))
        return QObject::tr("R8 renames %1's fields and getters in release builds, and Firebase maps them by name: the release app reads "
                           "empty objects (Alt+Enter adds a keep rule)")
            .arg(simple);
    return QObject::tr("R8 renames %1's fields in release builds, and %2 reads and writes them by name: the release app gets null values "
                       "(Alt+Enter adds a keep rule)")
        .arg(simple, u.library);
}

} // namespace

// The qualified names of the classes in a module's Kotlin / Java sources (main and the other non-test sets), top-level
// declarations only; listed again at most every 10 s.
QStringList appClasses(const AndroidProject::Module &m)
{
    struct Entry {
        QElapsedTimer listed;
        QStringList classes;
    };
    static QHash<QString, Entry> cache;
    Entry &e = cache[m.dir];
    if (e.listed.isValid() && e.listed.elapsed() < 10000)
        return e.classes;
    e.listed.start();
    e.classes.clear();
    static const QRegularExpression pkg(QStringLiteral(R"(^\s*package\s+([\w.]+))"), QRegularExpression::MultilineOption);
    static const QRegularExpression decl(QStringLiteral(
        R"(^(?:public |internal |private |protected |final |abstract |open |sealed |data |enum |annotation |value |inline |static )*(?:class|object|interface|record)\s+(\w+))"),
        QRegularExpression::MultilineOption);
    QDirIterator it(m.dir + QStringLiteral("/src"), {QStringLiteral("*.kt"), QStringLiteral("*.java")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        if (isTestPath(f))
            continue;
        QFile file(f);
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString t = QString::fromUtf8(file.readAll());
        const auto pm = pkg.match(t);
        const QString p = pm.hasMatch() ? pm.captured(1) + QLatin1Char('.') : QString();
        auto di = decl.globalMatch(t);
        while (di.hasNext())
            e.classes << p + di.next().captured(1);
    }
    return e.classes;
}

bool isRuleFile(const QString &path)
{
    return path.endsWith(QLatin1String(".keep")) || path.endsWith(QLatin1String(".pro"));
}

void MainWindow::setupAndroidKeepRules()
{
    // A rule file opened or saved: its over-broad rules.
    connect(m_editors, &EditorManager::documentAdded, this, [this](Document *doc) {
        if (isRuleFile(doc->filePath()))
            QTimer::singleShot(0, this, [this, path = doc->filePath()] { applyDiagnostics(path); });
    });
    // A rule file or a build file saved: what is kept or shrunk changed for every open source file.
    connect(m_editors, &EditorManager::documentSaved, this, [this](Document *doc) {
        const QString path = doc->filePath();
        if (isRuleFile(path) || path.endsWith(QLatin1String(".gradle.kts")) || path.endsWith(QLatin1String(".gradle")))
            reapplyAndroidDiagnostics();
        if (isRuleFile(path))
            applyDiagnostics(path);
    });
}

QList<MainWindow::KeepRuleFinding> MainWindow::androidKeepRuleFindings(const QString &path, const QString &text) const
{
    QList<KeepRuleFinding> out;
    const bool kotlin = path.endsWith(QLatin1String(".kt"));
    if ((!kotlin && !path.endsWith(QLatin1String(".java"))) || isTestPath(path) || !m_projects->hasProject() || !inAndroidModule(path))
        return out;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.moduleOf(path);
    if (!m)
        return out;
    // Rules of an application module apply to its libraries too: the module whose build shrinks is the app.
    QList<const AndroidProject::BuildType *> shrinking = m->shrinkingBuildTypes();
    const AndroidProject::Module *ruleModule = m;
    if (!m->isApp())
        if (const AndroidProject::Module *app = p.appModule(QString())) {
            shrinking = app->shrinkingBuildTypes();
            ruleModule = app;
        }
    if (shrinking.isEmpty())
        return out;
    const QList<KeepRuleCheck::Use> uses = KeepRuleCheck::find(text, kotlin);
    if (uses.isEmpty())
        return out;
    QString rules;
    for (const QString &f : ruleModule->ruleFiles())
        rules += resourceText(f) + QLatin1Char('\n');
    if (ruleModule != m)
        for (const QString &f : m->ruleFiles())
            rules += resourceText(f) + QLatin1Char('\n');
    auto read = [this](const QString &f) { return resourceText(f); };
    QHash<QString, QString> declarations;
    for (const KeepRuleCheck::Use &u : uses) {
        const QString q = KeepRuleCheck::qualify(text, u.className);
        if (!std::any_of(shrinking.cbegin(), shrinking.cend(), [&](const AndroidProject::BuildType *b) { return b->shrinks(q.section(QLatin1Char('$'), 0, 0)); }))
            continue;
        if (KeepRuleCheck::covered(rules, q))
            continue;
        if (!declarations.contains(q))
            declarations.insert(q, declarationText(p, q, read));
        const QString decl = declarations.value(q);
        if (decl.isEmpty())
            continue; // not the project's class
        const QString simple = q.section(QLatin1Char('.'), -1).section(QLatin1Char('$'), -1);
        if (KeepRuleCheck::keptByAnnotation(decl, simple, u.library))
            continue;
        KeepRuleFinding f;
        f.start = u.start;
        f.length = u.length;
        f.library = u.library;
        f.qualified = q;
        f.member = u.member;
        f.rule = KeepRuleCheck::rule(u, q);
        f.message = keepMessage(u, simple);
        f.module = ruleModule->path;
        out << f;
    }
    return out;
}

QVector<LspDiagnostic> MainWindow::androidRuleFileDiagnostics(const QString &path)
{
    QVector<LspDiagnostic> out;
    if (!isRuleFile(path) || !m_projects->hasProject() || !Platform::isUnder(path, m_projects->root()))
        return out;
    Document *doc = m_editors->documentForPath(path);
    if (!doc)
        return out;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.moduleOf(path);
    if (!m)
        return out;
    const QString text = doc->text();
    for (const KeepRuleCheck::BroadRule &b : KeepRuleCheck::broadRules(text, appClasses(*m))) {
        LspDiagnostic d;
        const int line = int(QStringView(text).left(b.start).count(QLatin1Char('\n')));
        const int column = b.start - (int(text.lastIndexOf(QLatin1Char('\n'), qMax(0, b.start - 1))) + 1);
        d.startLine = d.endLine = line;
        d.startColumn = column;
        d.endColumn = column + b.length;
        d.severity = LspDiagnostic::Warning;
        d.source = QStringLiteral("QODE");
        d.code = QStringLiteral("BroadKeepRule");
        d.message = b.message;
        out << d;
    }
    return out;
}

QVector<LspDiagnostic> MainWindow::androidKeepRuleDiagnostics(const QString &path)
{
    QVector<LspDiagnostic> out;
    Document *doc = m_editors->documentForPath(path);
    if (!doc)
        return out;
    const QString text = doc->text();
    for (const KeepRuleFinding &f : androidKeepRuleFindings(path, text)) {
        LspDiagnostic d;
        const int line = int(QStringView(text).left(f.start).count(QLatin1Char('\n')));
        const int column = f.start - (int(text.lastIndexOf(QLatin1Char('\n'), qMax(0, f.start - 1))) + 1);
        d.startLine = d.endLine = line;
        d.startColumn = column;
        d.endColumn = column + f.length;
        d.severity = LspDiagnostic::Warning;
        d.source = QStringLiteral("QODE");
        d.code = QStringLiteral("KeepRule");
        d.message = f.message;
        out << d;
    }
    return out;
}

QList<QPair<QString, std::function<void()>>> MainWindow::androidKeepRuleActions(Document *doc, CodeEditor *editor)
{
    QList<QPair<QString, std::function<void()>>> out;
    const QString path = doc->filePath();
    const QString text = doc->text();
    const QList<KeepRuleFinding> all = androidKeepRuleFindings(path, text);
    if (all.isEmpty())
        return out;
    const int line = editor->textCursor().blockNumber();
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *rm = moduleNamed(p, all.first().module);
    const QString file = rm ? QFileInfo(rm->keepRulesFile()).fileName() : QStringLiteral("the rule file");
    const QString source = QFileInfo(path).fileName();
    QStringList offered;
    for (const KeepRuleFinding &f : all) {
        if (int(QStringView(text).left(f.start).count(QLatin1Char('\n'))) != line || offered.contains(f.rule))
            continue;
        offered << f.rule;
        const QString simple = f.qualified.section(QLatin1Char('.'), -1).replace(QLatin1Char('$'), QLatin1Char('.'));
        const QString label = f.member.isEmpty() ? tr("Add a Keep Rule for %1 to %2").arg(simple, file)
                                                 : tr("Add a Keep Rule for %1.%2 to %3").arg(simple, f.member, file);
        out << qMakePair(label, std::function<void()>([this, f, source] {
                             addAndroidKeepRules(f.module, {f.rule}, tr("%1 finds %2 by name (%3)").arg(f.library, f.qualified, source));
                         }));
    }
    QStringList rules;
    for (const KeepRuleFinding &f : all)
        if (!rules.contains(f.rule))
            rules << f.rule;
    if (!offered.isEmpty() && rules.size() > 1) {
        const QString module = all.first().module;
        out << qMakePair(tr("Add All %1 Keep Rules for This File").arg(rules.size()),
                         std::function<void()>([this, module, rules, source] {
                             addAndroidKeepRules(module, rules, tr("Classes %1 finds by name").arg(source));
                         }));
    }
    return out;
}

QStringList MainWindow::androidRetrace(const QString &trace) const
{
    if (!m_projects->hasProject())
        return {};
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m)
        return {};
    // The newest mapping of any variant: the one of the release build installed last, most likely.
    QString newest;
    QDateTime newestTime;
    const QFileInfoList dirs = QDir(m->dir + QStringLiteral("/build/outputs/mapping")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &d : dirs) {
        const QFileInfo f(d.absoluteFilePath() + QStringLiteral("/mapping.txt"));
        if (f.isFile() && (newest.isEmpty() || f.lastModified() > newestTime)) {
            newest = f.absoluteFilePath();
            newestTime = f.lastModified();
        }
    }
    const auto r = newest.isEmpty() ? nullptr : Retrace::load(newest);
    if (!r)
        return {};
    bool changed = false;
    const QString decoded = r->decode(trace, &changed);
    if (!changed)
        return {};
    return {decoded, tr("Release build: names decoded with %1").arg(QDir(m_projects->root()).relativeFilePath(newest))};
}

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
            if (ok && m_logcatPanel) // a new mapping.txt: crashes are decoded with it
                m_logcatPanel->logcat()->setRetracer([this](const QString &message) { return androidRetrace(message); });
            if (ok)
                recordAndroidBuildSize();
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
    connect(dlg, &SignedBuildDialog::saveSigningRequested, this,
            [this](const QString &module, const QString &buildType, const QString &store, const QString &storePass, const QString &alias,
                   const QString &keyPass) { saveAndroidSigning(module, buildType, store, storePass, alias, keyPass); });
    connect(dlg, &SignedBuildDialog::openFileRequested, this, [this](const QString &path) { m_editors->openFileAt(path, 1, 1); });
    connect(dlg, &SignedBuildDialog::showInFolderRequested, this, [](const QString &path) { FileManager::revealInFileManager(path); });
    connect(dlg, &SignedBuildDialog::sizeReportRequested, this, [this](const QString &path) { showAndroidBuildSize(path); });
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
                              "classes by name (Gson, reflection) needs keep rules: QODE marks such calls in the editor.")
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

bool MainWindow::saveAndroidSigning(const QString &module, const QString &buildType, const QString &storeFile, const QString &storePassword,
                                    const QString &keyAlias, const QString &keyPassword)
{
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *m = moduleNamed(p, module);
    if (!m)
        return false;
    const QString title = tr("Save Signing in Build");
    const QString rel = QDir(root).relativeFilePath(m->buildFile);
    if (Document *doc = m_editors->documentForPath(m->buildFile); doc && doc->isModified()) {
        QMessageBox::warning(this, title, tr("%1 has unsaved changes. Save it first.").arg(rel));
        return false;
    }
    const AndroidProject::BuildType *bt = nullptr;
    for (const AndroidProject::BuildType &b : m->buildTypes)
        if (b.name == buildType)
            bt = &b;
    QString error;
    const QList<ResourceXml::Edit> edits =
        ReleaseConfig::signingEdits(resourceText(m->buildFile), m->buildFile.endsWith(QLatin1String(".kts")), bt, buildType, &error);
    if (edits.isEmpty()) {
        QMessageBox::warning(this, title, tr("Could not change %1: %2").arg(rel, error));
        return false;
    }
    const QString props = root + QStringLiteral("/keystore.properties");
    const QString ignore = root + QStringLiteral("/.gitignore");
    const QString ignoreText = QFileInfo::exists(ignore) ? resourceText(ignore) : QString();
    const QString ignoreAdd = ReleaseConfig::gitignoreAddition(ignoreText);
    QMessageBox box(QMessageBox::Question, title, tr("Sign every %1 build of %2 with the key %3?").arg(buildType, module, keyAlias),
                    QMessageBox::NoButton, this);
    QString info = tr("<ul><li><b>keystore.properties</b> in the project folder: the keystore's path, the alias and both passwords "
                      "(readable only by you)%1.</li>"
                      "<li><b>%2</b>: a signingConfigs block that reads that file, used by the %3 build type when the file is there "
                      "(a checkout without it still builds, unsigned).</li>%4</ul>"
                      "<p>Then <code>gradlew %5</code> in the terminal or on a build server signs the app too. Keep the keystore and "
                      "this file out of version control.</p>")
                       .arg(QFileInfo::exists(props) ? tr(", replacing the one there") : QString(), rel.toHtmlEscaped(), buildType.toHtmlEscaped(),
                            ignoreAdd.isEmpty() ? QString() : tr("<li><b>.gitignore</b>: keystore.properties added.</li>"),
                            AndroidProject::task(QStringLiteral("bundle"), buildType));
    box.setTextFormat(Qt::RichText);
    box.setInformativeText(info);
    box.addButton(tr("Save"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    if (box.exec() == QMessageBox::Cancel)
        return false;
    // The ignore line first, so the passwords are never in a folder git would pick up.
    if (!ignoreAdd.isEmpty() && !applyResourceEdits(ignore, {ResourceXml::Edit{int(ignoreText.size()), 0, ignoreAdd}}, &error)) {
        QMessageBox::warning(this, title, tr("Could not change .gitignore: %1").arg(error));
        return false;
    }
    // Owner-only from the first byte: QSaveFile's temporary file gets the mode before anything is written.
    QSaveFile out(props);
    out.setDirectWriteFallback(false);
    bool written = out.open(QIODevice::WriteOnly);
    if (written) {
        out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        out.write(ReleaseConfig::keystoreProperties(storeFile, storePassword, keyAlias, keyPassword).toLatin1());
        written = out.commit();
    }
    if (!written) {
        QMessageBox::warning(this, title, tr("Could not write keystore.properties: %1").arg(out.errorString()));
        return false;
    }
    QFile::setPermissions(props, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (!applyResourceEdits(m->buildFile, edits, &error)) {
        QMessageBox::warning(this, title, tr("Could not change %1: %2").arg(rel, error));
        return false;
    }
    statusBar()->showMessage(tr("%1 builds now sign with %2 (keystore.properties)").arg(buildType, keyAlias), 10000);
    return true;
}

// --- build size report ---------------------------------------------------------------------------------------------------

BuildSize::Inputs MainWindow::androidSizeInputs(const QString &file) const
{
    BuildSize::Inputs in;
    in.file = file;
    in.gradleHome = qEnvironmentVariable("GRADLE_USER_HOME", QDir::homePath() + QStringLiteral("/.gradle"));
    BuildSize::locate(file, &in.moduleDir, &in.variant);
    if (m_projects->hasProject()) {
        const AndroidProject p = AndroidProject::detect(m_projects->root());
        for (const AndroidProject::Module &m : p.modules()) {
            if (!m.namespace_.value.isEmpty())
                in.ownPackages << m.namespace_.value;
            if (!m.applicationId.value.isEmpty())
                in.ownPackages << m.applicationId.value;
        }
        in.ownPackages.removeDuplicates();
    }
    return in;
}

QString MainWindow::androidSizeKey(const BuildSize::Inputs &in) const
{
    if (in.moduleDir.isEmpty() || in.variant.isEmpty())
        return QString(); // a file from elsewhere: not compared with anything
    const bool inProject = m_projects->hasProject() && (Platform::samePath(in.moduleDir, m_projects->root()) || Platform::isUnder(in.moduleDir, m_projects->root()));
    const QString root = inProject ? m_projects->root() : in.moduleDir;
    QString module = QDir(root).relativeFilePath(in.moduleDir);
    if (module == QLatin1String("."))
        module = QStringLiteral("root");
    return BuildSize::storeKey(root, module, in.variant, in.file.endsWith(QLatin1String(".aab"), Qt::CaseInsensitive));
}

// The newest release APK / AAB of the app module (another build type when there is no release one).
QString MainWindow::newestAndroidRelease() const
{
    if (!m_projects->hasProject())
        return QString();
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    QFileInfo best, bestRelease;
    for (const AndroidProject::Module &m : p.modules()) {
        if (!m.isApp())
            continue;
        QDirIterator it(m.dir + QStringLiteral("/build/outputs"), {QStringLiteral("*.apk"), QStringLiteral("*.aab")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QFileInfo fi(it.next());
            if (fi.absoluteFilePath().contains(QLatin1String("/baselineProfiles/")))
                continue;
            if (!best.exists() || fi.lastModified() > best.lastModified())
                best = fi;
            QString dir, variant;
            if (BuildSize::locate(fi.absoluteFilePath(), &dir, &variant) && !variant.endsWith(QLatin1String("Debug"))
                && variant != QLatin1String("debug") && (!bestRelease.exists() || fi.lastModified() > bestRelease.lastModified()))
                bestRelease = fi;
        }
    }
    return bestRelease.exists() ? bestRelease.absoluteFilePath() : best.exists() ? best.absoluteFilePath() : QString();
}

void MainWindow::showAndroidBuildSize(const QString &given)
{
    QString file = given.isEmpty() ? newestAndroidRelease() : given;
    if (file.isEmpty()) {
        file = FileDialogs::getOpenFileName(this, tr("Analyze APK / Bundle Size"), m_projects->hasProject() ? m_projects->root() : QDir::homePath(),
                                            tr("Android packages (*.apk *.aab)"));
        if (file.isEmpty())
            return;
    }
    if (!m_buildSizeDialog) {
        m_buildSizeDialog = new BuildSizeDialog([this](const QString &f) { return androidSizeInputs(f); },
                                                [this](const BuildSize::Inputs &in) { return androidSizeKey(in); }, this);
        m_buildSizeDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_buildSizeDialog, &BuildSizeDialog::showInFolderRequested, this, [](const QString &path) { FileManager::revealInFileManager(path); });
    }
    m_buildSizeDialog->analyze(file);
    m_buildSizeDialog->show();
    m_buildSizeDialog->raise();
    m_buildSizeDialog->activateWindow();
}

// After a signed build: its size is recorded (the next build is compared with it), and the signed build dialog says
// how it changed.
void MainWindow::recordAndroidBuildSize()
{
    if (!m_signedBuild)
        return;
    const SignedBuild::Options o = m_signedBuild->options();
    const AndroidProject p = AndroidProject::detect(o.root);
    const AndroidProject::Module *m = moduleNamed(p, o.module);
    if (!m)
        return;
    const QStringList files = ReleaseConfig::outputs(m->dir, o.variant, androidApkDir(m->dir, o.variant), o.bundle);
    if (files.isEmpty())
        return;
    const QString file = files.first();
    const BuildSize::Inputs in = androidSizeInputs(file);
    const QString key = androidSizeKey(in);
    struct Result {
        BuildSize::Report report, previous;
    };
    auto result = std::make_shared<Result>();
    QThread *thread = QThread::create([result, in, key] {
        result->report = BuildSize::analyze(in);
        if (result->report.isValid() && !key.isEmpty())
            result->previous = BuildSize::rememberAndPrevious(key, result->report);
    });
    connect(thread, &QThread::finished, this, [this, thread, result, file] {
        thread->deleteLater();
        const BuildSize::Report &r = result->report, &prev = result->previous;
        auto *dlg = qobject_cast<SignedBuildDialog *>(m_signedBuildDialog.data());
        if (!r.isValid() || !dlg)
            return;
        QString html;
        if (prev.fileSize <= 0) {
            html = tr("Size Report: the first build QODE measured of this variant; the next one is compared with it.");
        } else {
            const qint64 d = r.fileSize - prev.fileSize;
            html = d == 0 ? tr("Same size as the previous build.") : tr("%1 since the previous build.").arg(BuildSize::deltaText(d));
            // the library that moved most
            QHash<QString, qint64> before;
            for (const BuildSize::Row &x : prev.libraries)
                before.insert(x.key, x.size);
            // the library that moved most: grown, new or removed
            QString topLabel, topNote;
            qint64 topDelta = 0;
            QSet<QString> now;
            for (const BuildSize::Row &x : r.libraries) {
                now.insert(x.key);
                const qint64 dl = x.size - before.value(x.key);
                if (qAbs(dl) > qAbs(topDelta)) {
                    topLabel = x.label;
                    topDelta = dl;
                    topNote = before.contains(x.key) ? QString() : tr("new");
                }
            }
            for (const BuildSize::Row &x : prev.libraries)
                if (!now.contains(x.key) && x.size > qAbs(topDelta)) {
                    topLabel = x.label;
                    topDelta = -x.size;
                    topNote = tr("removed");
                }
            if (!topLabel.isEmpty() && qAbs(topDelta) >= 10 * 1024)
                html += QLatin1Char(' ') + tr("Most of it: %1 %2%3.")
                                               .arg(topLabel.toHtmlEscaped(), BuildSize::deltaText(topDelta),
                                                    topNote.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(topNote));
        }
        dlg->setSizeSummary(file, html);
    });
    thread->start();
}
