// Android lint: lint<Variant> in the terminal, its report in Tasks > Problems and the editor, Alt+Enter fixes and
// suppressions, the baseline. See dev-docs/android.md "Lint".
#include "MainWindow.h"
#include "android/AndroidBar.h"
#include "android/AndroidLint.h"
#include "android/AndroidProject.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "gradle/GradleBuildView.h"
#include "gradle/GradleEvents.h"
#include "gradle/GradlePanel.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"
#include "tasks/TasksPanel.h"
#include "terminal/ProblemScanner.h"
#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>

#include <algorithm>

namespace {

// A finding in an open document, held by text cursors so it moves with the edits around it (a fix or suppression
// applied above it, lines typed elsewhere). It is dropped when the text it covers changes.
struct LintAnchor {
    int issue = -1;
    QTextCursor start, end;
    QString original;
    QList<QList<QPair<QTextCursor, QTextCursor>>> fixes; // per fix, its edits in this file (same order as Fix::edits)
};

int positionOf(QTextDocument *doc, int line, int column) // 1-based → position, clamped to the line
{
    const QTextBlock b = doc->findBlockByNumber(qMax(0, line - 1));
    if (!b.isValid())
        return doc->characterCount() - 1;
    return b.position() + qBound(0, column - 1, b.length() - 1);
}

QString gradleCommand(const QString &root)
{
    const QString w = Platform::wrapperCommand(root, QStringLiteral("gradlew"));
    return w.isEmpty() ? QStringLiteral("gradle") : w;
}

QString taskPath(const QString &module, const QString &task)
{
    return (module == QLatin1String(":") ? QString() : module) + QLatin1Char(':') + task;
}

} // namespace

class AndroidLintState : public QObject
{
public:
    using QObject::QObject;
    QList<AndroidLint::Issue> issues;
    QHash<QString, qint64> seen;         // module folder → time of the report last read (or found at project open)
    QSet<QString> loaded;                // module folders whose report was read in this session
    QSet<int> handled;                   // findings fixed or suppressed from the editor: gone until lint runs again
    QList<BuildProblem> problems;        // one per issue, same order
    qint64 stamp = 0;                    // newest report read (ms)
    QHash<QString, QList<LintAnchor>> anchors; // pathKey → the findings of an open document
    QHash<QString, QPointer<QTextDocument>> anchoredIn;
    bool expecting = false;              // QODE started lint: announce the result
    QString target;                      // the module folder QODE ran lint for

    bool valid(const LintAnchor &a) const
    {
        if (a.start.isNull() || a.end.isNull() || a.start.document() != a.end.document())
            return false;
        QTextCursor c(a.start);
        c.setPosition(a.end.position(), QTextCursor::KeepAnchor);
        return c.selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n')) == a.original;
    }
};

QObject *MainWindow::androidLintSource() const
{
    return m_lint;
}

bool MainWindow::androidLintRunning() const
{
    return m_lint && m_lint->expecting;
}

QList<BuildProblem> MainWindow::androidLintProblems() const
{
    QList<BuildProblem> left;
    if (m_lint)
        for (int n = 0; n < m_lint->problems.size(); ++n)
            if (!m_lint->handled.contains(n))
                left << m_lint->problems.at(n);
    return left;
}

void MainWindow::setupAndroidLint()
{
    m_lint = new AndroidLintState(this);
    connect(m_androidLintAct, &QAction::triggered, this, &MainWindow::runAndroidLint);
    connect(m_androidLintBaselineAct, &QAction::triggered, this, &MainWindow::createAndroidLintBaseline);
    connect(m_androidBar, &AndroidBar::lintRequested, this, &MainWindow::runAndroidLint);
    // A Gradle build QODE started in the terminal ended: lint's report, if one was written (also by `lint` typed into a
    // Run configuration, or the baseline task).
    connect(m_gradle->buildView(), &GradleBuildView::buildFinished, this, [this] { loadAndroidLint(m_lint->expecting); });
    // Findings of a document edited away from them disappear; a document opened later gets its findings.
    connect(m_editors, &EditorManager::documentStateChanged, this, [this] {
        if (Document *d = m_editors->currentDocument(); d && m_lint->anchors.contains(Platform::pathKey(d->filePath())))
            applyDiagnostics(d->filePath());
    });
    connect(m_editors, &EditorManager::documentAdded, this, [this](Document *doc) {
        for (const AndroidLint::Issue &i : std::as_const(m_lint->issues))
            if (Platform::samePath(i.path, doc->filePath())) {
                QTimer::singleShot(0, this, [this, path = doc->filePath()] { applyDiagnostics(path); });
                return;
            }
    });
    // The project changed: the reports already there are old news (findings of an earlier session, maybe other code).
    auto reset = [this] {
        clearAndroidLint();
        m_lint->seen.clear();
        m_lint->loaded.clear();
        if (!m_projects->hasProject())
            return;
        const AndroidProject p = AndroidProject::detect(m_projects->root());
        const QString wanted = p.pickVariant(SettingsManager::instance().androidVariant());
        for (const AndroidProject::Module &m : p.modules()) {
            const QString v = m.variantLike(wanted);
            const qint64 t = qMax(QFileInfo(AndroidLint::sarifReport(m.dir, v)).lastModified().toMSecsSinceEpoch(),
                                  QFileInfo(AndroidLint::xmlReport(m.dir, v)).lastModified().toMSecsSinceEpoch());
            m_lint->seen.insert(m.dir, t);
        }
    };
    connect(m_projects, &ProjectManager::projectOpened, this, reset);
    connect(m_projects, &ProjectManager::projectClosed, this, reset);
}

void MainWindow::runAndroidLint()
{
    if (!m_projects->hasProject() || !androidAvailable())
        return;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    // The application module: AGP lints the libraries it uses with it (checkDependencies), in one report.
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m && !p.modules().isEmpty())
        m = &p.modules().first();
    if (!m)
        return;
    const QString variant = m->variantLike(p.pickVariant(SettingsManager::instance().androidVariant()));
    if (variant.isEmpty())
        return;
    m_editors->saveAll();
    m_lint->expecting = true;
    m_lint->target = m->dir;
    applyAndroidEnvironment(root);
    runInTerminal(gradleCommand(root) + QLatin1Char(' ') + taskPath(m->path, AndroidProject::task(QStringLiteral("lint"), variant)), root);
    statusBar()->showMessage(tr("Android lint runs in the terminal; its findings show in Tasks > Problems when it ends"), 6000);
}

void MainWindow::clearAndroidLint()
{
    QStringList paths;
    for (const AndroidLint::Issue &i : std::as_const(m_lint->issues))
        if (!paths.contains(i.path))
            paths << i.path;
    m_lint->issues.clear();
    m_lint->handled.clear();
    m_lint->problems.clear();
    m_lint->anchors.clear();
    m_lint->anchoredIn.clear();
    m_lint->stamp = 0;
    m_tasks->clearProblems(m_lint);
    for (const QString &p : std::as_const(paths))
        applyDiagnostics(p);
}

void MainWindow::loadAndroidLint(bool announce)
{
    if (!m_projects->hasProject())
        return;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const QString wanted = p.pickVariant(SettingsManager::instance().androidVariant());
    // Only reports written since they were last read count: a lint run of this session.
    GradleEvents::Build build;
    if (announce) {
        QFile f(GradleEvents::eventsFile(m_projects->root()));
        if (f.open(QIODevice::ReadOnly))
            build = GradleEvents::parseLast(QString::fromUtf8(f.readAll()));
    }
    auto reportCurrent = [&build](const QString &module, const QString &variant) {
        const QString task = taskPath(module, AndroidProject::task(QStringLiteral("lintReport"), variant));
        for (const GradleEvents::Task &t : build.tasks)
            if (t.path == task)
                return t.state == QLatin1String("EXECUTED") || t.state == QLatin1String("UP-TO-DATE") || t.state == QLatin1String("FROM-CACHE");
        return false;
    };
    bool changed = false;
    QList<AndroidLint::Issue> all;
    qint64 newest = 0;
    QString error;
    for (const AndroidProject::Module &m : p.modules()) {
        qint64 stamp = 0;
        QString e;
        const QList<AndroidLint::Issue> found = AndroidLint::read(m.dir, m.variantLike(wanted), &stamp, &e);
        if (stamp <= 0)
            continue;
        // The module QODE ran lint for: its report is current even when Gradle found the task up to date (same inputs),
        // as long as the report task ran or was up to date in this build (not when the build failed before lint).
        if (stamp > m_lint->seen.value(m.dir) || (announce && Platform::samePath(m.dir, m_lint->target) && reportCurrent(m.path, m.variantLike(wanted)))) {
            changed = true;
            m_lint->seen.insert(m.dir, stamp);
            m_lint->loaded.insert(m.dir);
            if (!e.isEmpty())
                error = e;
        }
        if (!m_lint->loaded.contains(m.dir))
            continue; // a report from before this session
        newest = qMax(newest, stamp);
        // The application's report includes its libraries' findings (checkDependencies): no duplicates.
        for (const AndroidLint::Issue &i : found) {
            const bool dup = std::any_of(all.cbegin(), all.cend(), [&i](const AndroidLint::Issue &o) {
                return o.id == i.id && o.line == i.line && o.column == i.column && Platform::samePath(o.path, i.path);
            });
            if (!dup)
                all << i;
        }
    }
    if (!changed) {
        if (announce)
            m_lint->expecting = false; // the build ended without a report: it failed before lint ran
        return;
    }
    m_lint->expecting = false;
    clearAndroidLint();
    m_lint->issues = all;
    m_lint->stamp = newest;
    QList<BuildProblem> problems;
    int errors = 0, warnings = 0;
    QStringList paths;
    for (const AndroidLint::Issue &i : std::as_const(all)) {
        BuildProblem b;
        b.path = i.path;
        b.line = i.line;
        b.column = i.column;
        b.error = i.severity == AndroidLint::Issue::Error;
        b.message = i.message;
        b.code = i.id;
        QStringList detail;
        if (!i.summary.isEmpty())
            detail << tr("Android lint, %1: %2").arg(i.category.isEmpty() ? tr("check") : i.category, i.summary);
        if (!i.explanation.isEmpty())
            detail << i.explanation;
        if (!i.url.isEmpty())
            detail << i.url;
        b.detail = detail.join(QStringLiteral("\n\n"));
        problems << b;
        ++(b.error ? errors : warnings);
        if (!paths.contains(i.path))
            paths << i.path;
    }
    m_tasks->addProblems(m_lint, problems);
    m_lint->problems = problems;
    for (const QString &path : std::as_const(paths))
        applyDiagnostics(path);
    if (!announce)
        return;
    if (all.isEmpty()) {
        statusBar()->showMessage(error.isEmpty() ? tr("Android lint found nothing") : tr("Android lint's report could not be read: %1").arg(error), 8000);
        return;
    }
    statusBar()->showMessage(tr("Android lint: %1, %2. Alt+Enter on one in the editor offers its fix or a suppression.")
                                 .arg(tr("%n error(s)", nullptr, errors), tr("%n warning(s)", nullptr, warnings)),
                             10000);
    showTasks(false);
    m_tasks->showProblems();
}

void MainWindow::markLintHandled(const QList<int> &issues)
{
    for (const int i : issues)
        m_lint->handled.insert(i);
    // The others in open files may have moved with the edit: their rows follow the text.
    for (auto it = m_lint->anchors.cbegin(); it != m_lint->anchors.cend(); ++it)
        for (const LintAnchor &anchor : it.value())
            if (anchor.issue < m_lint->problems.size() && m_lint->valid(anchor)) {
                m_lint->problems[anchor.issue].line = anchor.start.blockNumber() + 1;
                m_lint->problems[anchor.issue].column = anchor.start.positionInBlock() + 1;
            }
    QList<BuildProblem> left;
    for (int n = 0; n < m_lint->problems.size(); ++n)
        if (!m_lint->handled.contains(n))
            left << m_lint->problems.at(n);
    m_tasks->clearProblems(m_lint);
    m_tasks->addProblems(m_lint, left);
}

QVector<LspDiagnostic> MainWindow::androidLintDiagnostics(const QString &path)
{
    QVector<LspDiagnostic> out;
    if (!m_lint || m_lint->issues.isEmpty())
        return out;
    Document *doc = m_editors->documentForPath(path);
    if (!doc)
        return out;
    const QString key = Platform::pathKey(path);
    QTextDocument *text = doc->textDocument();
    // Anchor the file's findings once per document, when its text is still what lint saw: not edited, not changed on
    // disk since the report.
    if (m_lint->anchoredIn.value(key) != text) {
        QList<LintAnchor> list;
        const bool fresh = !doc->isModified() && QFileInfo(path).lastModified().toMSecsSinceEpoch() <= m_lint->stamp;
        for (int n = 0; fresh && n < m_lint->issues.size(); ++n) {
            const AndroidLint::Issue &i = m_lint->issues.at(n);
            if (!Platform::samePath(i.path, path) || i.line <= 0)
                continue;
            LintAnchor a;
            a.issue = n;
            const int from = positionOf(text, i.line, i.column);
            int to = i.endLine > 0 ? positionOf(text, i.endLine, i.endColumn) : from;
            if (to <= from) { // no range: the word at the position
                const QString line = text->findBlock(from).text();
                int col = from - text->findBlock(from).position(), end = col;
                while (end < line.size() && (line.at(end).isLetterOrNumber() || line.at(end) == QLatin1Char('_')))
                    ++end;
                to = from + qMax(1, end - col);
            }
            a.start = QTextCursor(text);
            a.start.setPosition(from);
            a.end = QTextCursor(text);
            a.end.setPosition(qMin(to, text->characterCount() - 1));
            QTextCursor sel(text);
            sel.setPosition(from);
            sel.setPosition(a.end.position(), QTextCursor::KeepAnchor);
            a.original = sel.selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
            for (const AndroidLint::Fix &f : i.fixes) {
                QList<QPair<QTextCursor, QTextCursor>> edits;
                for (const AndroidLint::Edit &e : f.edits) {
                    if (!Platform::samePath(e.path, path)) {
                        edits.clear();
                        break; // a fix that also changes another file: not offered
                    }
                    QTextCursor s(text), t(text);
                    s.setPosition(positionOf(text, e.startLine, e.startColumn));
                    t.setPosition(positionOf(text, e.endLine, e.endColumn));
                    edits.append({s, t});
                }
                a.fixes.append(edits);
            }
            list << a;
        }
        m_lint->anchors.insert(key, list);
        m_lint->anchoredIn.insert(key, text);
    }
    for (const LintAnchor &a : m_lint->anchors.value(key)) {
        if (m_lint->handled.contains(a.issue) || !m_lint->valid(a))
            continue;
        const AndroidLint::Issue &i = m_lint->issues.at(a.issue);
        LspDiagnostic d;
        d.startLine = a.start.blockNumber();
        d.startColumn = a.start.positionInBlock();
        d.endLine = a.end.blockNumber();
        d.endColumn = a.end.positionInBlock();
        d.severity = i.severity == AndroidLint::Issue::Error     ? LspDiagnostic::Error
                     : i.severity == AndroidLint::Issue::Warning ? LspDiagnostic::Warning
                                                                 : LspDiagnostic::Information;
        d.message = i.message;
        d.source = QStringLiteral("Android lint");
        d.code = i.id;
        d.server = QStringLiteral("android-lint");
        out << d;
    }
    return out;
}

QList<QPair<QString, std::function<void()>>> MainWindow::androidLintActions(Document *doc, CodeEditor *editor)
{
    QList<QPair<QString, std::function<void()>>> out;
    if (!m_lint || m_lint->issues.isEmpty() || !doc || !editor)
        return out;
    const QString path = doc->filePath();
    androidLintDiagnostics(path); // anchors the file's findings if that has not happened yet
    const int line = editor->textCursor().blockNumber();
    const QList<LintAnchor> anchors = m_lint->anchors.value(Platform::pathKey(path));
    QPointer<CodeEditor> guard(editor);
    QStringList suppressedIds;
    for (const LintAnchor &a : anchors) {
        if (m_lint->handled.contains(a.issue) || !m_lint->valid(a) || line < a.start.blockNumber() || line > a.end.blockNumber())
            continue;
        const AndroidLint::Issue &issue = m_lint->issues.at(a.issue);
        // Lint's own fixes ("Change to 1.19.1", "Delete label").
        for (int f = 0; f < issue.fixes.size() && f < a.fixes.size(); ++f) {
            const QList<QPair<QTextCursor, QTextCursor>> edits = a.fixes.at(f);
            if (edits.isEmpty())
                continue;
            QStringList texts;
            for (const AndroidLint::Edit &e : issue.fixes.at(f).edits)
                texts << e.text;
            const int index = a.issue;
            out << qMakePair(tr("Lint: %1 (%2)").arg(issue.fixes.at(f).description, issue.id),
                             std::function<void()>([this, guard, edits, texts, path, index] {
                                 if (!guard)
                                     return;
                                 // From the end backwards, as one undo step.
                                 QList<int> order;
                                 for (int n = 0; n < edits.size(); ++n)
                                     order << n;
                                 std::sort(order.begin(), order.end(), [&edits](int x, int y) { return edits.at(x).first.position() > edits.at(y).first.position(); });
                                 QTextCursor c(guard->document());
                                 c.beginEditBlock();
                                 for (const int n : std::as_const(order)) {
                                     c.setPosition(edits.at(n).first.position());
                                     c.setPosition(edits.at(n).second.position(), QTextCursor::KeepAnchor);
                                     c.insertText(texts.at(n));
                                 }
                                 c.endEditBlock();
                                 markLintHandled({index});
                                 applyDiagnostics(path);
                             }));
        }
        // Suppression where lint looks for it (once per id on the line).
        const AndroidLint::Suppress how = AndroidLint::suppressionFor(path);
        if (how == AndroidLint::Suppress::None || suppressedIds.contains(issue.id))
            continue;
        suppressedIds << issue.id;
        const QString title = how == AndroidLint::Suppress::Annotation ? tr("Suppress %1 with @SuppressLint").arg(issue.id)
                              : how == AndroidLint::Suppress::ToolsIgnore ? tr("Suppress %1 with tools:ignore").arg(issue.id)
                                                                          : tr("Suppress %1 with a noinspection comment").arg(issue.id);
        const QTextCursor start = a.start;
        const QString id = issue.id;
        // The findings of this id on the same line go with it.
        QList<int> covered;
        for (const LintAnchor &o : anchors)
            if (m_lint->issues.at(o.issue).id == id && o.start.blockNumber() == a.start.blockNumber())
                covered << o.issue;
        out << qMakePair(title, std::function<void()>([this, guard, start, id, path, covered] {
                             if (!guard || start.isNull())
                                 return;
                             const QList<AndroidLint::Change> changes = AndroidLint::suppression(
                                 path, guard->toPlainText(), start.blockNumber() + 1, start.positionInBlock() + 1, id);
                             if (changes.isEmpty()) {
                                 statusBar()->showMessage(tr("No place found to suppress %1 here").arg(id), 5000);
                                 return;
                             }
                             QList<AndroidLint::Change> sorted = changes;
                             std::sort(sorted.begin(), sorted.end(), [](const AndroidLint::Change &x, const AndroidLint::Change &y) { return x.position > y.position; });
                             QTextCursor c(guard->document());
                             c.beginEditBlock();
                             for (const AndroidLint::Change &ch : std::as_const(sorted)) {
                                 c.setPosition(ch.position);
                                 c.setPosition(ch.position + ch.length, QTextCursor::KeepAnchor);
                                 c.insertText(ch.text);
                             }
                             c.endEditBlock();
                             // Lint confirms on its next run.
                             markLintHandled(covered);
                             applyDiagnostics(path);
                         }));
    }
    return out;
}

void MainWindow::createAndroidLintBaseline()
{
    if (!m_projects->hasProject() || !androidAvailable())
        return;
    const QString root = m_projects->root();
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m && !p.modules().isEmpty())
        m = &p.modules().first();
    if (!m)
        return;
    const QString variant = m->variantLike(p.pickVariant(SettingsManager::instance().androidVariant()));
    QString text;
    if (!FileManager::readText(m->buildFile, &text)) {
        QMessageBox::warning(this, tr("Lint Baseline"), tr("Could not read %1.").arg(QDir::toNativeSeparators(m->buildFile)));
        return;
    }
    const bool kts = m->buildFile.endsWith(QLatin1String(".kts"));
    static const QRegularExpression hasBaseline(QStringLiteral(R"(\bbaseline\s*=?\s*file\s*\()"));
    const bool configured = hasBaseline.match(text).hasMatch();
    const QString rel = QDir(root).relativeFilePath(m->buildFile);
    const QString line = kts ? QStringLiteral("baseline = file(\"lint-baseline.xml\")") : QStringLiteral("baseline file(\"lint-baseline.xml\")");
    QMessageBox box(QMessageBox::Question, tr("Lint Baseline"),
                    (configured ? tr("%1 already names a lint baseline.").arg(rel)
                                : tr("QODE adds this to the android { } block of %1:\n\n    lint {\n        %2\n    }").arg(rel, line)) +
                        tr("\n\nThen it runs %1 in the terminal: lint records today's findings in the baseline file and from then on "
                           "reports only new ones.")
                            .arg(taskPath(m->path, AndroidProject::task(QStringLiteral("updateLintBaseline"), variant))),
                    QMessageBox::Cancel, this);
    QPushButton *go = box.addButton(configured ? tr("Update Baseline") : tr("Add and Create"), QMessageBox::AcceptRole);
    box.setDefaultButton(go);
    box.exec();
    if (box.clickedButton() != go)
        return;
    if (!configured) {
        const int end = AndroidProject::androidBlockEnd(text);
        if (end < 0) {
            QMessageBox::warning(this, tr("Lint Baseline"), tr("No android { } block found in %1.").arg(rel));
            return;
        }
        static const QRegularExpression lintBlock(QStringLiteral(R"(\blint\s*\{)"));
        const QRegularExpressionMatch existing = lintBlock.match(text.left(end));
        if (existing.hasMatch())
            text.insert(int(existing.capturedEnd()), QStringLiteral("\n        ") + line);
        else
            text.insert(end, QStringLiteral("    lint {\n        %1\n    }\n").arg(line));
        QString error;
        if (Document *open = m_editors->documentForPath(m->buildFile); open && open->isModified()) {
            QMessageBox::warning(this, tr("Lint Baseline"), tr("%1 has unsaved changes. Save it first.").arg(rel));
            return;
        }
        if (!FileManager::writeText(m->buildFile, text, &error)) {
            QMessageBox::warning(this, tr("Lint Baseline"), tr("Could not change %1: %2").arg(rel, error));
            return;
        }
    }
    m_lint->expecting = true;
    m_lint->target = m->dir;
    applyAndroidEnvironment(root);
    // The baseline, then lint again: the list shows what is left (nothing until new findings come).
    runInTerminal(gradleCommand(root) + QLatin1Char(' ') + taskPath(m->path, AndroidProject::task(QStringLiteral("updateLintBaseline"), variant)) +
                      QLatin1Char(' ') + taskPath(m->path, AndroidProject::task(QStringLiteral("lint"), variant)),
                  root);
}
