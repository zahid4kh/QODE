// "Fix with QODE": a failed terminal command (a test run from a ▶ lens included), errors in Tasks > Problems, an
// Android app crash in the Logcat panel, an error in the web preview, the debugger's uncaught exception, a failed .http
// request, a failed build in the Gradle panel or merge conflicts ("Resolve with QODE") start a QODE chat with the error
// quoted, the project files it names pointed at, and the lines around each error spot sent along so the model can start
// on the fix without reading them first.
#include "MainWindow.h"

#include "ai/AiEnv.h"
#include "ai/AiHub.h"
#include "android/LogcatPanel.h"
#include "debug/DebugPanel.h"
#include "debug/DebugSession.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "platform/Platform.h"
#include "project/ProjectFiles.h"
#include "project/ProjectManager.h"
#include "tasks/TasksPanel.h"
#include "terminal/Terminal.h"
#include "terminal/TerminalPanel.h"
#include "webdev/WebPreview.h"
#include "editor/TextEncoding.h"
#include "expo/ExpoBar.h"
#include "git/GitRepository.h"
#include "gradle/GradleBuildView.h"
#include "gradle/GradlePanel.h"
#include "http/HttpFile.h"
#include "http/HttpRunner.h"
#include "ktor/KtorBar.h"
#include "ktor/KtorSource.h"
#include "spring/SpringBar.h"
#include "spring/SpringEndpoints.h"
#include "webdev/DevServerBar.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>

namespace {
constexpr int kMaxFiles = 5;       // files pointed at
constexpr int kContext = 8;        // lines above and below an error spot
constexpr int kMaxExcerpt = 4000;  // characters per file
constexpr int kMaxProblems = 30;   // listed in the quote

// A header whose value is a credential: shown as "***" in what the model gets.
bool secretHeader(const QString &name)
{
    static const QRegularExpression re(QStringLiteral("authorization|cookie|token|secret|api[-_]?key|password|session"), QRegularExpression::CaseInsensitiveOption);
    return re.match(name).hasMatch();
}

// Whether a route path ("/users/{id}", Ktor's "/files/{path...}") serves `path` ("/users/42").
bool routeMatches(const QString &route, const QString &path)
{
    const QStringList want = route.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const QStringList got = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (int i = 0; i < want.size(); ++i) {
        const QString &w = want.at(i);
        if (w.startsWith(QLatin1Char('{')) && (w.endsWith(QLatin1String("...}")) || w == QLatin1String("*") || w == QLatin1String("{...}")))
            return true; // tail card
        if (i >= got.size())
            return w.startsWith(QLatin1Char('{')) && w.endsWith(QLatin1String("?}")) && i == want.size() - 1;
        if (w == QLatin1String("*") || (w.startsWith(QLatin1Char('{')) && w.endsWith(QLatin1Char('}'))))
            continue;
        if (w != got.at(i))
            return false;
    }
    return want.size() == got.size();
}

// Folders whose files are not the project's own code (dependencies, build output).
bool generated(const QString &rel)
{
    static const QRegularExpression re(QStringLiteral("(^|/)(node_modules|build|dist|target|out|\\.gradle|\\.git|\\.venv|venv|site-packages|__pycache__|\\.next)/"));
    return re.match(rel).hasMatch();
}
} // namespace

void MainWindow::createFixActions()
{
    connect(m_terminal, &TerminalPanel::fixRequested, this, &MainWindow::fixFailedCommand);
    connect(m_tasks, &TasksPanel::fixRequested, this, &MainWindow::fixProblems);
}

// The project files `text` names, with the first line it names in each, in the order they come up: path:line[:col]
// (absolute, or relative to `folder` or the project), Python's File "…", line N, and JVM stack frames (Name.kt:12)
// matched by file name when only one project file has it.
QList<QPair<QString, int>> MainWindow::fixLocations(const QString &text, const QString &folder) const
{
    QList<QPair<QString, int>> out;
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    if (root.isEmpty())
        return out;
    QHash<QString, QString> byName; // file name -> path ("" when several files have it)
    bool namesBuilt = false;
    auto add = [&](QString path, int line) {
        if (path.startsWith(QLatin1String("file://")))
            path = Platform::uriToPath(path); // file:///C:/x is C:/x on Windows, not /C:/x
        path = QDir::fromNativeSeparators(path); // D:\x\y.kt from a Windows tool
        QString abs;
        if (QFileInfo(path).isAbsolute()) {
            abs = path;
        } else if (!path.contains(QLatin1Char('/'))) {
            if (!namesBuilt) {
                for (const QString &f : m_projectFiles->files()) {
                    const QString name = QFileInfo(f).fileName();
                    byName.insert(name, byName.contains(name) ? QString() : f);
                }
                namesBuilt = true;
            }
            abs = QFileInfo::exists(QDir(folder).filePath(path)) ? QDir(folder).filePath(path) : byName.value(path);
        } else {
            for (const QString &base : {folder, root})
                if (!base.isEmpty() && QFileInfo::exists(QDir(base).filePath(path))) {
                    abs = QDir(base).filePath(path);
                    break;
                }
        }
        if (abs.isEmpty())
            return;
        abs = QDir::cleanPath(abs);
        if (!Platform::isUnder(abs, root) || !QFileInfo(abs).isFile() || AiEnv::isSensitive(abs) || generated(abs.mid(root.size() + 1)))
            return;
        for (const auto &l : std::as_const(out))
            if (Platform::samePath(l.first, abs))
                return;
        out.append({abs, line});
    };
    // A Windows path may start with a drive (C:\ or C:/) and use '\'.
    static const QRegularExpression location(
        QStringLiteral("((?:file://)?(?:[A-Za-z]:(?=[\\\\/]))?(?:~|\\.{1,2})?[\\w./\\\\+@-]*[\\w+-]\\.[A-Za-z0-9+]{1,8}):(\\d+)"));
    static const QRegularExpression python(QStringLiteral("File \"([^\"]+)\", line (\\d+)"));
    static const QRegularExpression frame(QStringLiteral("\\(([\\w$]+\\.(?:java|kt|kts|scala|groovy)):(\\d+)\\)"));
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        // In the order of the line: whichever pattern matched earliest goes first.
        QList<QPair<int, QPair<QString, int>>> hits;
        for (const QRegularExpression *re : {&python, &frame, &location}) {
            auto it = re->globalMatch(line);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                hits.append({int(m.capturedStart()), {m.captured(1), m.captured(2).toInt()}});
            }
        }
        std::sort(hits.begin(), hits.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (const auto &h : std::as_const(hits))
            add(h.second.first, h.second.second);
        if (out.size() >= kMaxFiles)
            break;
    }
    return out;
}

// The lines of `path` around `lines` (1-based; 0 = none), numbered, in a code block headed by what it covers, from the
// editor's copy when the file is open.
QString MainWindow::fixExcerpt(const QString &path, const QList<int> &lines) const
{
    QString text;
    if (Document *d = m_editors->documentForPath(path)) {
        text = d->text();
    } else {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || f.size() > 2 * 1024 * 1024)
            return {};
        text = TextEncoding::decode(f.readAll()).text;
    }
    const QStringList all = text.split(QLatin1Char('\n'));
    QList<QPair<int, int>> ranges; // 0-based, inclusive, merged
    QList<int> sorted = lines;
    std::sort(sorted.begin(), sorted.end());
    for (int l : std::as_const(sorted)) {
        if (l < 1 || l > all.size())
            continue;
        const int from = qMax(0, l - 1 - kContext), to = qMin(int(all.size()) - 1, l - 1 + kContext);
        if (!ranges.isEmpty() && from <= ranges.last().second + 1)
            ranges.last().second = qMax(ranges.last().second, to);
        else
            ranges.append({from, to});
    }
    if (ranges.isEmpty())
        return {};
    // What the excerpt covers, so the model knows when it has the whole file.
    int last = int(all.size());
    while (last > 0 && all.at(last - 1).trimmed().isEmpty())
        --last;
    QStringList spans;
    for (const auto &[from, to] : std::as_const(ranges))
        spans << QStringLiteral("%1-%2").arg(from + 1).arg(to + 1);
    QString out = ranges.size() == 1 && ranges.first().first == 0 && ranges.first().second + 1 >= last
                      ? QStringLiteral("the whole file\n")
                      : QStringLiteral("lines %1 of %2\n").arg(spans.join(QStringLiteral(", "))).arg(all.size());
    out += QStringLiteral("```\n");
    const int width = int(QString::number(all.size()).size());
    for (const auto &[from, to] : std::as_const(ranges)) {
        if (!out.endsWith(QLatin1String("```\n")))
            out += QStringLiteral("   …\n");
        for (int i = from; i <= to; ++i)
            out += QStringLiteral("%1| %2\n").arg(i + 1, width).arg(all.at(i));
        if (out.size() > kMaxExcerpt)
            return out.left(kMaxExcerpt) + QStringLiteral("…\n```");
    }
    return out + QStringLiteral("```");
}

// The chat: `files` are pointed at (chips in the bubble) and those with a line get their excerpt in the request.
void MainWindow::startFixChat(const QString &display, const QString &intro, const QString &quote, const QString &quoteLead,
                              const QList<QPair<QString, int>> &spots, const QJsonArray &images)
{
    QStringList files;
    QHash<QString, QList<int>> lines;
    for (const auto &[path, line] : spots) {
        const QString rel = ideRelative(path);
        if (!files.contains(rel)) {
            if (files.size() >= kMaxFiles)
                continue;
            files << rel;
        }
        if (line > 0 && lines.value(rel).size() < 4)
            lines[rel] << line;
    }
    QString request = intro;
    QStringList excerpts;
    for (const QString &rel : std::as_const(files)) {
        if (!lines.contains(rel))
            continue;
        const QString text = fixExcerpt(QDir(m_projects->root()).filePath(rel), lines.value(rel));
        if (!text.isEmpty())
            excerpts << QStringLiteral("%1, %2").arg(rel, text);
    }
    if (!excerpts.isEmpty())
        request += QStringLiteral("\n\nThe files' current text around the error spots (no need to read these lines again):\n\n") + excerpts.join(QStringLiteral("\n\n"));
    setAgentVisible(true);
    m_ai->startFix(display, request, files, quote, quoteLead, images);
}

void MainWindow::fixFailedCommand(const FailedCommand &failure)
{
    if (!m_projects->hasProject())
        return;
    const QString root = m_projects->root();
    // A test run from a ▶ lens: its test file goes first, and the request says it is about a failing test.
    const bool test = !m_lastTestClass.isEmpty() && failure.command.contains(m_lastTestClass);
    QList<QPair<QString, int>> spots;
    if (test && QFileInfo::exists(m_lastTestFile))
        spots.append({m_lastTestFile, 0});
    for (const BuildProblem &p : failure.problems)
        if (Platform::isUnder(p.path, root) && !AiEnv::isSensitive(p.path))
            spots.append({p.path, p.line});
    for (const auto &l : fixLocations(failure.output, failure.folder)) {
        bool known = false;
        for (auto &s : spots)
            if (s.first == l.first) {
                if (s.second == 0)
                    s.second = l.second;
                known = true;
            }
        if (!known)
            spots.append(l);
    }

    const QString command = failure.command.isEmpty() ? tr("a command") : failure.command;
    const QString where = failure.folder == root || failure.folder.isEmpty() ? tr("the project folder") : ideRelative(failure.folder);
    QString display, intro;
    if (test) {
        const QString name = m_lastTestClass.section(QLatin1Char('.'), -1);
        display = tr("Fix the failing test in %1.").arg(name);
        intro = tr("A test run in the terminal failed (exit code %1, run in %2). The output is quoted above; the test file is %3. "
                   "Find out why the test fails. Fix the code under test when it is wrong; change the test only when the test itself is wrong, and say which it was. "
                   "Then run the test again to check.")
                    .arg(failure.exitCode).arg(where, ideRelative(m_lastTestFile));
    } else {
        display = tr("Fix this: %1 failed (exit code %2).").arg(command.left(80)).arg(failure.exitCode);
        intro = tr("This command failed in the terminal (exit code %1, run in %2): %3\n"
                   "Its output is quoted above. Find the cause and fix it, then run the command again (or a quicker one that checks the same thing) to make sure it works.")
                    .arg(failure.exitCode).arg(where, command);
    }
    const QString quote = QStringLiteral("$ %1\n%2").arg(failure.command, failure.output);
    startFixChat(display, intro, quote, QStringLiteral("The command and its output in the terminal:"), spots);
}

void MainWindow::fixProblems(const QList<BuildProblem> &problems)
{
    if (!m_projects->hasProject() || problems.isEmpty())
        return;
    QStringList listed;
    QList<QPair<QString, int>> spots;
    int errors = 0;
    for (const BuildProblem &p : problems) {
        errors += p.error ? 1 : 0;
        if (listed.size() < kMaxProblems) {
            QString at = ideRelative(p.path);
            if (p.line > 0)
                at += QStringLiteral(":%1").arg(p.line) + (p.column > 0 ? QStringLiteral(":%1").arg(p.column) : QString());
            listed << QStringLiteral("%1: %2: %3").arg(at, p.error ? QStringLiteral("error") : QStringLiteral("warning"), p.message);
        }
        if (!AiEnv::isSensitive(p.path))
            spots.append({p.path, p.line});
    }
    if (problems.size() > listed.size())
        listed << tr("… and %n more", nullptr, int(problems.size() - listed.size()));

    const BuildProblem &first = problems.first();
    const QString kind = errors > 0 ? (problems.size() == 1 ? tr("error") : tr("errors")) : (problems.size() == 1 ? tr("warning") : tr("warnings"));
    const QString display = problems.size() == 1
                                ? tr("Fix this %1 in %2.").arg(kind, QFileInfo(first.path).fileName() + (first.line > 0 ? QStringLiteral(":%1").arg(first.line) : QString()))
                                : tr("Fix these %1 %2.").arg(problems.size()).arg(kind);
    const QString intro = problems.size() == 1
                              ? tr("The compiler reported the %1 quoted above when the user built the project in the terminal. "
                                   "Fix its cause, then build again to check that it is gone.").arg(kind)
                              : tr("The compiler reported the %1 quoted above when the user built the project in the terminal. "
                                   "Fix their cause (one mistake often produces several), then build again to check that they are gone.").arg(kind);
    startFixChat(display, intro, listed.join(QLatin1Char('\n')), QStringLiteral("From Tasks > Problems:"), spots);
}

// An uncaught exception of the Android app, from the Logcat panel: the trace quoted, the frames in project code pointed at.
void MainWindow::fixAndroidCrash(const QString &trace, qint64 seq)
{
    if (!m_projects->hasProject() || trace.isEmpty())
        return;
    // "\tat com.example.app.MainActivity.onCreate(MainActivity.kt:19)" → the project file and line.
    static const QRegularExpression frame(QStringLiteral(R"(^\s*at\s+([\w$.]+)\.[\w$<>-]+\(([\w$.-]+\.(?:kt|java)):(\d+)\))"));
    QList<QPair<QString, int>> spots;
    QStringList lines = trace.split(QLatin1Char('\n'));
    for (const QString &line : std::as_const(lines)) {
        const QRegularExpressionMatch m = frame.match(line);
        if (!m.hasMatch())
            continue;
        const QString cls = m.captured(1);
        const QString pkgPath = cls.left(qMax(0, cls.lastIndexOf(QLatin1Char('.')))).replace(QLatin1Char('.'), QLatin1Char('/'));
        const QString path = resolveSource(pkgPath, m.captured(2));
        if (!path.isEmpty() && !AiEnv::isSensitive(path))
            spots.append({path, m.captured(3).toInt()});
    }
    for (QString &line : lines)
        if (line.startsWith(QLatin1Char('\t')))
            line.replace(0, 1, QStringLiteral("    "));
    if (lines.size() > 120) { // the cause chain stays; the frames of framework code past that add nothing
        const int dropped = int(lines.size()) - 120;
        lines = lines.mid(0, 120);
        lines << tr("… %n more lines", nullptr, dropped);
    }
    QString summary;
    for (const QString &line : std::as_const(lines)) {
        const QString l = line.trimmed();
        if (!l.isEmpty() && !l.startsWith(QLatin1String("FATAL EXCEPTION")) && !l.startsWith(QLatin1String("Process:")) && !l.startsWith(QLatin1String("at "))) {
            summary = l;
            break;
        }
    }
    const QString where = spots.isEmpty() ? QString() : QStringLiteral(" (%1:%2)").arg(QFileInfo(spots.first().first).fileName()).arg(spots.first().second);
    const QString display = summary.isEmpty() ? tr("Fix this crash of the Android app.") : tr("Fix this crash: %1%2").arg(summary.left(100), where);
    QString intro = tr("The Android app crashed on the device with the uncaught exception quoted above (from the device log). "
                       "Find the cause and fix it in the project's code; when a \"Caused by\" is listed, the last one is usually the root. "
                       "Then check that the app still builds. The user runs it again on the device to confirm.");
    // What led up to it: the app's log in the 30 s before (what the user did, what the app reported), then what the
    // screen showed right after (taken when the crash was announced). The request is masked by startFix.
    const QStringList before = m_logcatPanel ? m_logcatPanel->logcat()->before(seq, 30, 60) : QStringList();
    if (!before.isEmpty())
        intro += tr("\n\nThe app's log in the 30 s before the crash (level I and up, oldest first):\n") + before.join(QLatin1Char('\n'));
    QJsonArray images;
    if (m_androidCrashScreen.seq == seq && seq >= 0) {
        if (!m_androidCrashScreen.activity.isEmpty())
            intro += tr("\n\nResumed activity right after the crash: %1").arg(m_androidCrashScreen.activity);
        if (!m_androidCrashScreen.window.isEmpty())
            intro += tr("\nFocused window: %1").arg(m_androidCrashScreen.window);
        if (!m_androidCrashScreen.png.isEmpty()) {
            intro += tr("\nThe attached picture is the device's screen right after the crash.");
            images.append(QJsonObject{{"mimeType", "image/png"}, {"data", QString::fromLatin1(m_androidCrashScreen.png.toBase64())}});
        }
    }
    // What changed since the last run that stayed up (the local history's snapshots of both builds).
    int changed = 0;
    const QString diff = androidCrashDiff(seq, 12000, &changed);
    if (!diff.isEmpty())
        intro += tr("\n\nThis is the first crash since the last run that stayed up; %n file(s) changed in the project since then "
                    "(the likely cause; from QODE's local history):\n", nullptr, changed) + diff;
    startFixChat(display, intro, lines.join(QLatin1Char('\n')), QStringLiteral("The crash in the device log (Logcat):"), spots, images);
}

// An error the web preview shows (the framework's overlay, a hydration mismatch, a page that went blank): the report
// quoted, the files it names and the open page's route file pointed at.
void MainWindow::fixPreviewError(const QString &title, const QString &message, const QString &report)
{
    if (!m_projects->hasProject() || !m_webPreview)
        return;
    // Locations as the overlays and bundlers write them: "./app/page.tsx:5:3", "app/page.tsx (5:3) @ Home",
    // "webpack-internal:///(app-pages-browser)/./app/page.tsx:5", "http://localhost:3000/src/App.tsx?t=123:12:3".
    QString text = report;
    static const QRegularExpression internal(QStringLiteral(R"(webpack-internal:///(?:\([^)]*\)/)?|https?://(?:localhost|127\.0\.0\.1)(?::\d+)?/)"));
    static const QRegularExpression query(QStringLiteral(R"((\.[A-Za-z]{1,5})\?[\w=&.-]*:(\d+))"));
    static const QRegularExpression paren(QStringLiteral(R"(([\w./@-]+\.[A-Za-z]{1,5}) \((\d+):(\d+)\))"));
    text.replace(internal, QString()).replace(query, QStringLiteral("\\1:\\2")).replace(paren, QStringLiteral("\\1:\\2:\\3"));

    QString folder = m_projects->root();
    if (m_serverBar && m_webPreview->currentTarget() == QLatin1String("web"))
        folder = m_serverBar->workDir();
    for (const ExpoApp &a : m_expoBar->apps())
        if (m_webPreview->currentTarget() == QLatin1String("expo:") + a.rel)
            folder = a.dir;
    QList<QPair<QString, int>> spots = fixLocations(text, folder);
    WebRoute route;
    QString routeFile;
    const bool hasRoute = m_webPreview->currentRoute(&route, &routeFile);
    if (hasRoute && !AiEnv::isSensitive(routeFile)) {
        bool known = false;
        for (const auto &s : std::as_const(spots))
            known = known || Platform::samePath(s.first, routeFile);
        if (!known)
            spots.append({routeFile, route.line});
    }

    const QString url = m_webPreview->currentUrl().toString();
    QString first = message.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (first.size() > 100)
        first = first.left(100) + QStringLiteral("…");
    const QString display = tr("Fix this error in the preview: %1: %2").arg(title, first);
    QString intro = tr("The web app's page %1 in QODE's preview shows the error quoted above (%2). ").arg(url, title);
    if (hasRoute)
        intro += tr("The page is the route %1, served by %2. ").arg(route.path, ideRelative(routeFile));
    intro += tr("Find the cause and fix it. The dev server reloads saved files by itself; afterwards check that the error is gone "
                "(preview_status, or preview_screenshot to look at the page) and, for a build error, the server's output (server_log).");
    startFixChat(display, intro, report, QStringLiteral("The error in the web preview:"), spots);
}

// The uncaught exception the debugger is paused at: the exception, the top frames (project frames as file:line), the
// variables of the first project frame; the session stays paused so the model can look further with the debug tools.
void MainWindow::fixDebugException()
{
    if (!m_projects->hasProject() || m_debug->state() != DebugSession::State::Suspended)
        return;
    const DebugStop stop = m_debug->lastStop();
    if (stop.reason != QLatin1String("exception"))
        return;
    QList<QPair<QString, int>> spots;
    QStringList stack;
    int projectFrame = -1;
    for (int i = 0; i < stop.frames.size() && i < 15; ++i) {
        const DebugFrame &f = stop.frames.at(i);
        const QString file = !f.path.isEmpty() ? f.path : f.sourceName.isEmpty() ? QString() : resolveSource(f.pkgPath, f.sourceName);
        const QString method = QStringLiteral("%1.%2").arg(f.className.section(QLatin1Char('.'), -1), f.method);
        if (file.isEmpty()) {
            stack << QStringLiteral("  #%1 %2 (%3:%4)").arg(i).arg(method, f.sourceName.isEmpty() ? f.className : f.sourceName).arg(f.line);
            continue;
        }
        stack << QStringLiteral("  #%1 %2 at %3:%4").arg(i).arg(method, ideRelative(file)).arg(f.line);
        if (projectFrame < 0)
            projectFrame = i;
        if (!AiEnv::isSensitive(file))
            spots.append({file, f.line});
    }
    if (stop.frames.size() > 15)
        stack << tr("  … %n more frames", nullptr, int(stop.frames.size()) - 15);

    QString quote = tr("Uncaught exception in thread \"%1\": %2").arg(stop.threadName, stop.exception);
    quote += QStringLiteral("\n") + tr("Stack (project frames with their file):") + QLatin1Char('\n') + stack.join(QLatin1Char('\n'));
    // The variables of the frame where the project's code threw (or let it through), as the debug panel shows them.
    const int frame = qMax(0, projectFrame);
    const QJsonObject state = ideDebugState(frame, 0, false);
    QStringList vars;
    for (const QJsonValue &v : state.value("variables").toArray()) {
        const QJsonObject o = v.toObject();
        if (vars.size() >= 30)
            break;
        QString value = o.value("value").toString();
        if (value.size() > 120)
            value = value.left(120) + QStringLiteral("…");
        vars << QStringLiteral("  %1: %2 = %3").arg(o.value("name").toString(), o.value("type").toString().section(QLatin1Char('.'), -1), value);
    }
    if (!vars.isEmpty() && frame < stop.frames.size()) {
        const DebugFrame &f = stop.frames.at(frame);
        quote += QStringLiteral("\n") + tr("Variables of frame #%1 (%2.%3):").arg(frame).arg(f.className.section(QLatin1Char('.'), -1), f.method)
                 + QLatin1Char('\n') + vars.join(QLatin1Char('\n'));
    }

    QString first = stop.exception.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (first.size() > 100)
        first = first.left(100) + QStringLiteral("…");
    const QString where = spots.isEmpty() ? QString() : QStringLiteral(" (%1:%2)").arg(QFileInfo(spots.first().first).fileName()).arg(spots.first().second);
    const QString display = tr("Fix this exception: %1%2").arg(first, where);
    const QString intro = tr("The program (%1) is paused in QODE's debugger at the uncaught exception quoted above, with its stack and the variables of frame #%2. "
                             "The session is still paused: the debug tools (debug_state with another frame or an object_id, debug_evaluate) can inspect more. "
                             "Find the cause and fix it in the project's code; then stop the session (debug_control stop) and run the program or its test again to check.")
                              .arg(m_debugPanel && !m_debugPanel->target().isEmpty() ? m_debugPanel->target() : tr("the program"))
                              .arg(frame);
    startFixChat(display, intro, quote, QStringLiteral("The exception in the debugger:"), spots);
}

// A request from a .http file that failed (4xx / 5xx, or no response): the request as written (variables left as
// {{name}}, so no environment value reaches the model), the status, the response headers (credentials masked) and the
// body clipped to 4 KB; the .http file and the Spring / Ktor handler of the route are the files.
void MainWindow::fixHttpRequest(const HttpResult &result)
{
    if (!m_projects->hasProject() || result.file.isEmpty())
        return;
    QString text;
    if (Document *d = m_editors->documentForPath(result.file)) {
        text = d->text();
    } else {
        QFile f(result.file);
        if (f.open(QIODevice::ReadOnly))
            text = TextEncoding::decode(f.readAll()).text;
    }
    const HttpFileParse parse = HttpFile::parse(text);
    const HttpRequestSpec *spec = nullptr;
    for (const HttpRequestSpec &r : parse.requests)
        if (r.line == result.requestLine)
            spec = &r;
    if (!spec)
        return;

    // The request block as written, from its request line to the block's end, comments left out.
    const QStringList all = text.split(QLatin1Char('\n'));
    QStringList written;
    bool inBody = false;
    for (int i = spec->line; i <= spec->lastLine && i < all.size(); ++i) {
        QString line = all.at(i);
        if (line.trimmed().isEmpty())
            inBody = i > spec->line;
        if (!inBody && i > spec->line && (line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1String("//"))))
            continue;
        const int colon = line.indexOf(QLatin1Char(':'));
        if (!inBody && i > spec->line && colon > 0 && secretHeader(line.left(colon)))
            line = line.left(colon + 1) + QStringLiteral(" ***");
        written << line;
    }
    while (!written.isEmpty() && written.last().trimmed().isEmpty())
        written.removeLast();
    const QString rel = ideRelative(result.file);

    QString quote = tr("The request in %1 (line %2), as written:").arg(rel).arg(spec->line + 1) + QLatin1Char('\n') + written.join(QLatin1Char('\n')) + QStringLiteral("\n\n");
    QString status;
    if (result.ok()) {
        status = QStringLiteral("%1 %2").arg(result.status).arg(result.reason);
        quote += tr("Response: %1 (%2 ms)").arg(status).arg(result.ms) + QLatin1Char('\n');
        for (const auto &[name, value] : result.headers) {
            const QString n = QString::fromLatin1(name);
            quote += QStringLiteral("%1: %2\n").arg(n, secretHeader(n) ? QStringLiteral("***") : QString::fromLatin1(value));
        }
        QString body = QString::fromUtf8(result.body.left(4096));
        if (result.body.size() > 4096)
            body += tr("\n… (%1 bytes in all)").arg(result.body.size());
        if (!body.trimmed().isEmpty())
            quote += QLatin1Char('\n') + body;
    } else {
        status = HttpRunner::describeError(result);
        static const QRegularExpression tags(QStringLiteral("<[^>]*>"));
        status.remove(tags);
        quote += tr("No response: %1").arg(status);
    }

    // The handler: a Spring mapping or Ktor route whose method and path match the URL that went out.
    QList<QPair<QString, int>> spots{{result.file, spec->line + 1}};
    QString handler;
    const QString path = result.request.url.path();
    QVector<SpringEndpoint> endpoints;
    if (m_springBar && m_springBar->isAvailable())
        endpoints += SpringEndpoints::scan(m_springBar->project().sourceRoots()).endpoints;
    if (m_ktorBar && m_ktorBar->isAvailable())
        endpoints += KtorSource::scan(m_ktorBar->project().sourceRoots()).http.endpoints;
    for (const SpringEndpoint &e : std::as_const(endpoints)) {
        if ((e.method == spec->method.toUpper() || e.method == QLatin1String("ANY")) && routeMatches(e.path, path) && !AiEnv::isSensitive(e.file)) {
            spots.append({e.file, e.line});
            handler = tr(" The route is handled by %1 in %2:%3.").arg(e.handler.isEmpty() ? e.title() : e.handler, ideRelative(e.file)).arg(e.line);
            break;
        }
    }

    const QString label = QStringLiteral("%1 %2").arg(spec->method, spec->url.left(80));
    const QString display = result.ok() ? tr("Fix this request: %1 answered %2.").arg(label, status) : tr("Fix this request: %1 got no response.").arg(label);
    QString intro = result.ok()
                        ? tr("This request from %1 got %2 (quoted above).").arg(rel, status)
                        : tr("This request from %1 got no response (quoted above).").arg(rel);
    intro += handler;
    intro += tr(" Find out whether the request or the server is wrong and fix that (say which it was). Variables in {{ }} come from the file or its environment; their values are not shown here. "
                "Then send the request again (http_request) to check.");
    startFixChat(display, intro, quote, QStringLiteral("The failed request:"), spots);
}

// The Gradle panel's failed build: the failed tasks with Gradle's message, the "What went wrong" block of the terminal
// it ran in, and the compiler errors it collected; their files (Kotlin's e: file:///… form included) are the files.
void MainWindow::fixGradleBuild()
{
    if (!m_projects->hasProject() || !m_gradle)
        return;
    const GradleEvents::Build &build = m_gradle->buildView()->build();
    const QList<BuildProblem> &problems = m_gradle->buildView()->problems();
    QStringList failedTasks, lines;
    for (const GradleEvents::Task &t : build.tasks) {
        if (t.state != QLatin1String("FAILED"))
            continue;
        failedTasks << t.path;
        lines << tr("Task %1 FAILED").arg(t.path) + (t.detail.isEmpty() ? QString() : QStringLiteral(": ") + t.detail);
    }
    // Gradle's own account, from the terminal the build ran in: "* What went wrong:" up to "* Try:".
    const QString output = ideTerminalOutput(0, 300).value("output").toString();
    const int from = output.lastIndexOf(QLatin1String("* What went wrong:"));
    QString wrong;
    if (from >= 0) {
        int to = output.indexOf(QLatin1String("* Try:"), from);
        if (to < 0)
            to = output.indexOf(QLatin1String("BUILD FAILED"), from);
        wrong = output.mid(from, to < 0 ? 3000 : qMin(3000, int(to - from))).trimmed();
    }
    if (!wrong.isEmpty())
        lines << QString() << wrong;

    QList<QPair<QString, int>> spots;
    QStringList errors;
    const QString root = m_projects->root();
    for (const BuildProblem &p : problems) {
        if (errors.size() < kMaxProblems) {
            QString at = ideRelative(p.path);
            if (p.line > 0)
                at += QStringLiteral(":%1").arg(p.line) + (p.column > 0 ? QStringLiteral(":%1").arg(p.column) : QString());
            errors << QStringLiteral("%1: %2: %3").arg(at, p.error ? QStringLiteral("error") : QStringLiteral("warning"), p.message);
        }
        if (Platform::isUnder(p.path, root) && !AiEnv::isSensitive(p.path))
            spots.append({p.path, p.line});
    }
    if (problems.size() > errors.size())
        errors << tr("… and %n more", nullptr, int(problems.size() - errors.size()));
    if (!errors.isEmpty())
        lines << QString() << tr("Compiler messages:") << errors;
    for (const auto &l : fixLocations(wrong, root)) {
        bool known = false;
        for (const auto &s : std::as_const(spots))
            known = known || Platform::samePath(s.first, l.first);
        if (!known)
            spots.append(l);
    }
    if (lines.isEmpty())
        return;

    const QString tasks = failedTasks.isEmpty() ? tr("the build") : failedTasks.join(QStringLiteral(", "));
    const QString display = errors.isEmpty() ? tr("Fix this Gradle build failure: %1 failed.").arg(tasks)
                                             : tr("Fix this Gradle build failure: %1 failed with %n compiler message(s).", nullptr, int(problems.size())).arg(tasks);
    const QString intro = tr("A Gradle build QODE ran failed in %1 (quoted above: Gradle's message and the compiler's). "
                             "Find the cause and fix it (one mistake often produces several errors), then build again in the terminal "
                             "(the same task, e.g. ./gradlew %2) to check that it passes.")
                              .arg(tasks, failedTasks.isEmpty() ? QStringLiteral("build") : failedTasks.first());
    startFixChat(display, intro, lines.join(QLatin1Char('\n')), QStringLiteral("The failed build in the Gradle panel:"), spots);
}

// Merge conflicts from the Version Control panel: the operation (merge, rebase, cherry-pick, revert) with its branches,
// and each conflict hunk of the files (ours, the merge base when git wrote it, theirs) with line numbers. The model is
// asked to keep both sides' intent and to leave staging and continuing the operation to the user.
void MainWindow::resolveConflicts(const QStringList &paths)
{
    if (!m_projects->hasProject() || paths.isEmpty() || !m_git->isRepo())
        return;
    constexpr int kMaxHunks = 8, kMaxHunkLines = 60;
    const QDir git(m_git->gitDir());
    auto firstLine = [&git](const QString &name) {
        QFile f(git.filePath(name));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readLine()).trimmed() : QString();
    };
    QString operation;
    QString ours = m_git->isDetached() ? QStringLiteral("HEAD") : m_git->branch();
    if (git.exists(QStringLiteral("rebase-merge")) || git.exists(QStringLiteral("rebase-apply"))) {
        const QString dir = git.exists(QStringLiteral("rebase-merge")) ? QStringLiteral("rebase-merge") : QStringLiteral("rebase-apply");
        QString branch = firstLine(dir + QStringLiteral("/head-name"));
        branch.remove(QStringLiteral("refs/heads/"));
        const QString onto = firstLine(dir + QStringLiteral("/onto")).left(10);
        operation = tr("a rebase of %1 onto %2 (in a rebase, \"ours\" / HEAD is the branch being rebased onto and \"theirs\" is the commit being replayed)")
                        .arg(branch.isEmpty() ? tr("the branch") : branch, onto.isEmpty() ? tr("another branch") : onto);
    } else if (QFileInfo::exists(git.filePath(QStringLiteral("MERGE_HEAD")))) {
        const QString msg = firstLine(QStringLiteral("MERGE_MSG"));
        operation = tr("a merge into %1%2").arg(ours, msg.isEmpty() ? QString() : QStringLiteral(" (\"%1\")").arg(msg));
    } else if (QFileInfo::exists(git.filePath(QStringLiteral("CHERRY_PICK_HEAD")))) {
        operation = tr("a cherry-pick of %1 onto %2").arg(firstLine(QStringLiteral("CHERRY_PICK_HEAD")).left(10), ours);
    } else if (QFileInfo::exists(git.filePath(QStringLiteral("REVERT_HEAD")))) {
        operation = tr("a revert of %1 on %2").arg(firstLine(QStringLiteral("REVERT_HEAD")).left(10), ours);
    } else {
        operation = tr("a git operation on %1 (a stash pop or an applied patch)").arg(ours);
    }

    QStringList blocks, files;
    QList<QPair<QString, int>> spots;
    int hunks = 0, skipped = 0;
    for (const QString &path : paths) {
        if (AiEnv::isSensitive(path) || !Platform::isUnder(path, m_projects->root())) {
            ++skipped;
            continue;
        }
        QString text;
        if (Document *d = m_editors->documentForPath(path)) {
            text = d->text();
        } else {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly) || f.size() > 2 * 1024 * 1024)
                continue;
            text = TextEncoding::decode(f.readAll()).text;
        }
        const QStringList lines = text.split(QLatin1Char('\n'));
        const QString rel = ideRelative(path);
        int inFile = 0, firstHunk = 0;
        for (int i = 0; i < lines.size(); ++i) {
            if (!lines.at(i).startsWith(QLatin1String("<<<<<<<")))
                continue;
            int end = i + 1;
            while (end < lines.size() && !lines.at(end).startsWith(QLatin1String(">>>>>>>")))
                ++end;
            if (end >= lines.size())
                break;
            ++inFile;
            if (firstHunk == 0)
                firstHunk = i + 1;
            if (hunks < kMaxHunks) {
                QString block = tr("%1, lines %2-%3:").arg(rel).arg(i + 1).arg(end + 1) + QStringLiteral("\n");
                const int width = int(QString::number(end + 1).size());
                for (int k = i; k <= end; ++k) {
                    if (k - i == kMaxHunkLines && end - k > 1) {
                        block += tr("   … %n more lines", nullptr, end - k) + QLatin1Char('\n');
                        k = end;
                    }
                    block += QStringLiteral("%1| %2\n").arg(k + 1, width).arg(lines.at(k));
                }
                blocks << block;
            }
            ++hunks;
            i = end;
        }
        files << (inFile > 0 ? tr("%1 (%n conflict(s))", nullptr, inFile).arg(rel) : tr("%1 (no conflict markers: deleted on one side, or binary)").arg(rel));
        spots.append({path, 0}); // the hunks are quoted with their line numbers; no excerpt on top
    }
    if (files.isEmpty())
        return;
    QString quote = tr("Conflicts from %1.").arg(operation) + QLatin1Char('\n') + tr("Files: %1").arg(files.join(QStringLiteral(", "))) + QStringLiteral("\n\n");
    quote += blocks.join(QLatin1Char('\n'));
    if (hunks > blocks.size())
        quote += QLatin1Char('\n') + tr("… %n more conflict(s) not quoted: read the files.", nullptr, hunks - int(blocks.size()));
    if (skipped > 0)
        quote += QLatin1Char('\n') + tr("(%n conflicted file(s) left out: secret or outside the project)", nullptr, skipped);

    const QString display = paths.size() == 1 ? tr("Resolve the merge conflict in %1.").arg(QFileInfo(paths.first()).fileName())
                                              : tr("Resolve the merge conflicts in %n files.", nullptr, int(files.size()));
    const QString intro = tr("Git stopped with conflicts during %1 (quoted above). Resolve each conflict in the files: "
                             "work out what each side meant to do and keep both intents (combine them; pick one side only when they truly exclude each other, and say why), "
                             "remove every conflict marker (<<<<<<<, |||||||, =======, >>>>>>>), and check that the result still builds or passes its checks. "
                             "Do not run git commands that write (git_add, git_commit, merge / rebase --continue or --abort) unless the user asks: "
                             "say when the files are ready, so the user can mark them resolved (Stage) in the Version Control panel and continue.")
                              .arg(operation);
    startFixChat(display, intro, quote, QStringLiteral("The merge conflicts:"), spots);
}
