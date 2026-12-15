// MainWindow's side of the chat's IDE tools (AgentTools::Hooks::ide): the model reads the window's state, shows and hides
// panels, switches the theme, toggles editor options, runs editor commands and checks / sets up language servers. Everything
// goes through the same QActions and functions as the menus, so the menus stay in sync. Paths arrive absolute and confined to
// the project; an "error" key in the answer goes back to the model as a failure.
#include "MainWindow.h"
#include "debug/DebugAdapters.h"
#include "android/AndroidBar.h"
#include "android/AndroidCheck.h"
#include "android/AndroidRunner.h"
#include "platform/Platform.h"

#include "SideSections.h"
#include "ai/AiHub.h"
#include "debug/DebugPanel.h"
#include "debug/DebugSession.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "expo/ExpoBar.h"
#include "jvm/JvmTools.h"
#include "ktor/KtorBar.h"
#include "project/ProjectFiles.h"
#include "spring/SpringBar.h"
#include "gradle/GradlePanel.h"
#include "maven/MavenPanel.h"
#include "lsp/LspManager.h"
#include "lsp/LspServers.h"
#include "media/MarkdownPreview.h"
#include "media/MediaPanel.h"
#include "webdev/DevServerBar.h"
#include "webdev/WebPreview.h"
#include "project/ProjectManager.h"
#include "python/PythonBar.h"
#include "settings/SettingsManager.h"
#include "settings/ThemeManager.h"
#include "http/HttpPanel.h"
#include "ktor/KtorPanel.h"
#include "spring/SpringPanel.h"
#include "terminal/Terminal.h"
#include "tasks/TasksPanel.h"
#include "terminal/TerminalPanel.h"

#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTextBlock>
#include <QTimer>

namespace {
QJsonObject error(const QString &message)
{
    return QJsonObject{{"error", message}};
}

// The side sections, in the order MainWindow adds them.
const QStringList kSections{"explorer", "version_control", "search", "tasks"};

// "Ubuntu 24.04 LTS (ubuntu, like debian)" from /etc/os-release, so the model picks the right package manager; on
// Windows the version ("Windows 11 Version 24H2"), where the install help names winget.
QString distribution()
{
    if (Platform::osTag() == QLatin1String("win"))
        return QSysInfo::prettyProductName();
    QFile f(QStringLiteral("/etc/os-release"));
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("unknown Linux");
    QHash<QString, QString> v;
    for (const QByteArray &line : f.readAll().split('\n')) {
        const int eq = line.indexOf('=');
        if (eq > 0)
            v.insert(QString::fromUtf8(line.left(eq)), QString::fromUtf8(line.mid(eq + 1)).remove(QLatin1Char('"')));
    }
    QString s = v.value(QStringLiteral("PRETTY_NAME"), QStringLiteral("Linux"));
    QStringList ids{v.value(QStringLiteral("ID"))};
    if (!v.value(QStringLiteral("ID_LIKE")).isEmpty())
        ids << QStringLiteral("like ") + v.value(QStringLiteral("ID_LIKE"));
    ids.removeAll(QString());
    return ids.isEmpty() ? s : QStringLiteral("%1 (%2)").arg(s, ids.join(QStringLiteral(", ")));
}

// What a server's installer needs that is not there ("" = nothing missing).
QString missingPrerequisites(const LspServerSpec &spec)
{
    switch (spec.installer) {
    case LspServerSpec::Installer::Npm:
        if (LspServers::nodeExecutable().isEmpty())
            return QStringLiteral("Node.js with npm");
        if (LspServers::npmExecutable().isEmpty())
            return QStringLiteral("npm");
        return {};
    case LspServerSpec::Installer::Pip:
        return LspServers::pythonExecutable().isEmpty() ? QStringLiteral("Python 3 (with venv)") : QString();
    case LspServerSpec::Installer::Jdtls: {
        const LspServers::JavaRuntime java = LspServers::findJava(21);
        if (!java.executable.isEmpty())
            return {};
        return java.major > 0 ? QStringLiteral("Java 21 or newer (only Java %1 found)").arg(java.major) : QStringLiteral("Java 21 or newer");
    }
    default:
        return {};
    }
}

QString statusName(LspManager::Status s, const QString &path)
{
    switch (s) {
    case LspManager::Status::Running: return QStringLiteral("running");
    case LspManager::Status::Starting: return QStringLiteral("starting");
    case LspManager::Status::NotFound: return QStringLiteral("not installed");
    case LspManager::Status::Crashed: return QStringLiteral("stopped (crashed)");
    default: return path.isEmpty() ? QStringLiteral("idle") : QStringLiteral("installed, not running (no open file needs it)");
    }
}
} // namespace

void MainWindow::wireIdeTools()
{
    m_ai->setIdeHandler([this](const QString &action, const QJsonObject &args) { return ideAction(action, args); });
}

QJsonObject MainWindow::ideAction(const QString &action, const QJsonObject &args)
{
    if (action == QLatin1String("state"))
        return ideState();
    if (action == QLatin1String("current_file")) {
        Document *doc = m_editors->currentDocument();
        return QJsonObject{{"path", doc ? doc->filePath() : QString()}};
    }
    if (action == QLatin1String("set_theme"))
        return ideSetTheme(args.value("theme").toString());
    if (action == QLatin1String("show_panel"))
        return ideShowPanel(args.value("panel").toString(), args.value("visible").toBool(true));
    if (action == QLatin1String("open_file"))
        return ideOpenFile(args.value("path").toString(), args.value("line").toInt(), args.value("where").toString());
    if (action == QLatin1String("set_option"))
        return ideSetOption(args);
    if (action == QLatin1String("editor_command"))
        return ideEditorCommand(args.value("command").toString(), args.value("path").toString(), args.value("line").toInt());
    if (action == QLatin1String("check_servers"))
        return ideCheckServers(args.value("path").toString());
    if (action == QLatin1String("lsp_log"))
        return ideLspLog(args.value("server").toString(), args.value("path").toString(), args.value("lines").toInt(80), args.value("grep").toString());
    if (action == QLatin1String("web_project"))
        return ideWebProject();
    if (action == QLatin1String("install_server"))
        return ideInstallServer(args.value("server").toString());
    if (action == QLatin1String("http_send"))
        return ideHttpSend(args.value("path").toString(), args.value("request").toString(), args.value("line").toInt(), args.value("environment").toString());
    if (action == QLatin1String("http_poll"))
        return ideHttpPoll();
    if (action == QLatin1String("http_stop")) {
        ideHttpStop();
        return {};
    }
    if (action == QLatin1String("debug_breakpoints"))
        return ideBreakpoints(args);
    if (action == QLatin1String("debug_start"))
        return ideDebugStart(args.value("path").toString(), args.value("program").toString(), args.value("args").toString());
    if (action == QLatin1String("debug_state"))
        return ideDebugState(args.contains("frame") ? args.value("frame").toInt() : -1, args.value("expand").toString().toULongLong(), args.value("brief").toBool());
    if (action == QLatin1String("debug_control"))
        return ideDebugControl(args.value("what").toString());
    if (action == QLatin1String("debug_evaluate"))
        return ideDebugEvaluate(args.value("expression").toString(), args.value("frame").toInt());
    if (action == QLatin1String("terminal_output"))
        return ideTerminalOutput(args.value("tab").toInt(), args.value("lines").toInt(60));
    if (action == QLatin1String("test_command"))
        return ideTestCommand(args);
    if (action == QLatin1String("test_failures"))
        return ideTestFailures(args);
    if (action == QLatin1String("tool_groups"))
        return ideToolGroups();
    if (action.startsWith(QLatin1String("android_")) || action == QLatin1String("logcat"))
        return ideAndroid(action, args);
    if (action == QLatin1String("gradle_doctor"))
        return ideGradleDoctor(args);
    if (action == QLatin1String("compose_previews"))
        return ideComposePreviews(args);
    if (action == QLatin1String("problems"))
        return ideProblems(args.value("path").toString());
    if (action == QLatin1String("summary"))
        return ideSummary();
    if (action == QLatin1String("preview_status"))
        return idePreviewStatus();
    if (action.startsWith(QLatin1String("preview_")))
        return idePreviewAction(action, args);
    if (action == QLatin1String("server_status"))
        return ideServerStatus(args.value("server").toString());
    if (action == QLatin1String("server_control"))
        return ideServerControl(args.value("server").toString(), args.value("what").toString(), args.value("clean").toBool());
    if (action == QLatin1String("web_check"))
        return ideWebCheck(args);
    if (action == QLatin1String("server_log"))
        return ideServerLog(args.value("server").toString(), args.value("lines").toInt(80), args.value("grep").toString());
    return error(QStringLiteral("unknown IDE action '%1'").arg(action));
}

// The terminal's recent output (the current pane, or the first pane of tab `tab`, 1-based).
QJsonObject MainWindow::ideTerminalOutput(int tab, int lines)
{
    const QVector<TerminalPanel::Pane> panes = m_terminal->panes();
    if (panes.isEmpty() || !m_terminal->isRunning())
        return error(QStringLiteral("the terminal is not open; nothing has run in it"));
    QStringList tabs;
    const TerminalPanel::Pane *pick = nullptr;
    for (const TerminalPanel::Pane &p : panes) {
        if (!tabs.contains(p.tab))
            tabs << p.tab;
        if (!pick && (tab > 0 ? tabs.size() == tab && tabs.last() == p.tab : p.current))
            pick = &p;
    }
    if (!pick)
        return error(QStringLiteral("no terminal tab %1; tabs: %2").arg(tab).arg(tabs.join(QStringLiteral(", "))));
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    QString cwd = pick->terminal->currentDirectory();
    if (!root.isEmpty() && (Platform::samePath(cwd, root) || Platform::isUnder(cwd, root)))
        cwd = cwd == root ? QStringLiteral(".") : cwd.mid(root.size() + 1);
    QJsonObject o{{"tab", pick->tab}, {"folder", cwd}, {"command_running", pick->terminal->commandRunning()},
                  {"output", pick->terminal->recentOutput(qBound(1, lines, 300))}};
    if (tabs.size() > 1)
        o.insert("tabs", QJsonArray::fromStringList(tabs));
    return o;
}

QJsonObject MainWindow::ideProblems(const QString &path) const
{
    if (!m_projects->hasProject())
        return error(QStringLiteral("no project is open"));
    const QString root = m_projects->root();
    const QString scope = path.isEmpty() ? root : path;
    auto inScope = [&scope](const QString &p) { return Platform::samePath(p, scope) || Platform::isUnder(p, scope); };
    QJsonArray rows;
    QStringList paths = m_lsp->diagnosticPaths();
    std::sort(paths.begin(), paths.end());
    for (const QString &p : std::as_const(paths)) {
        if (!inScope(p))
            continue;
        for (const LspDiagnostic &d : m_lsp->diagnostics(p))
            rows.append(QJsonObject{{"path", p}, {"line", d.startLine + 1}, {"column", d.startColumn + 1}, {"severity", d.severity},
                                    {"message", d.message}, {"source", d.source.isEmpty() ? d.server : d.source}, {"code", d.code}});
    }
    for (const auto &[from, b] : m_tasks->problemsBySource()) {
        if (!inScope(b.path))
            continue;
        // Where it came from: the Android build check (a background compile after a save), Android Run's build, Android
        // lint, or a command in the terminal. None is a language server's report.
        const QString source = from && from == m_androidCheck    ? QStringLiteral("android build check")
                               : from && from == m_androidRunner ? QStringLiteral("android run")
                               : from && from == androidLintSource() ? QStringLiteral("android lint")
                                                                 : QStringLiteral("terminal");
        QJsonObject row{{"path", b.path}, {"line", b.line}, {"column", b.column}, {"severity", b.error ? 1 : 2},
                        {"message", b.message}, {"source", source}, {"build", true}};
        if (!b.code.isEmpty())
            row.insert(QStringLiteral("code"), b.code);
        rows.append(row);
    }
    QJsonArray open;
    for (const QString &p : m_editors->openFilePaths())
        if (inScope(p))
            open.append(p);
    return QJsonObject{{"rows", rows}, {"open", open}};
}

QJsonObject MainWindow::ideSummary()
{
    QStringList lines;
    QStringList servers;
    for (const IdeServer &s : ideServers()) {
        const QJsonObject o = ideServerInfo(s);
        const QString state = o.value("state").toString();
        servers << (state == QLatin1String("running") ? QStringLiteral("%1 running at %2").arg(s.id, o.value("url").toString())
                                                      : QStringLiteral("%1 %2").arg(s.id, state));
    }
    if (!servers.isEmpty())
        lines << QStringLiteral("Servers QODE runs: %1").arg(servers.join(QStringLiteral("; ")));
    if (m_serverBar && m_serverBar->isAvailable()) {
        // A web app: what it is, and the one problem that stops everything else (no install yet).
        const QString dir = m_serverBar->workDir();
        const QString fw = m_serverBar->project().framework;
        QString line = QStringLiteral("Web app: %1 (%2)").arg(fw.isEmpty() ? QStringLiteral("Node.js") : fw, m_serverBar->manager());
        const QString rel = QDir(m_projects->root()).relativeFilePath(dir);
        if (rel != QLatin1String("."))
            line += QStringLiteral(" in %1").arg(rel);
        if (!QFileInfo(QDir(dir).filePath(QStringLiteral("node_modules"))).isDir())
            line += QStringLiteral(", dependencies not installed (no node_modules)");
        lines << line + QStringLiteral("; web_project_info has the details");
    }
#ifdef QODE_HAS_WEBENGINE
    if (previewAvailable()) {
        const QJsonObject p = idePreviewStatus();
        QString line = p.value("visible").toBool() ? QStringLiteral("Web preview: shown") : QStringLiteral("Web preview: hidden");
        if (p.value("visible").toBool() && p.contains("url")) {
            line += QStringLiteral(", %1 on %2").arg(p.value("url").toString(), p.value("device").toString());
            // The page's route and the file behind it: what "this page" means in the user's message.
            const QJsonObject route = p.value("route").toObject();
            if (!route.isEmpty()) {
                QString file = route.value("file").toString();
                if (route.contains("line"))
                    file += QStringLiteral(":%1").arg(route.value("line").toInt());
                line += QStringLiteral(" (route %1, served by %2)").arg(route.value("pattern").toString(), file);
            }
            const QJsonObject pageError = p.value("page_error").toObject();
            if (!pageError.isEmpty())
                line += QStringLiteral(", the page shows an error: %1: %2 (preview_status has it in full)")
                            .arg(pageError.value("title").toString(), pageError.value("message").toString().section(QLatin1Char('\n'), 0, 0).left(200));
            const int errors = p.value("console").toObject().value("errors").toInt();
            if (errors > 0)
                line += QStringLiteral(", %1 console error%2").arg(errors).arg(errors == 1 ? "" : "s");
            // A failed request is what "the button does nothing" usually means.
            const QJsonArray failed = p.value("failed_requests").toArray();
            if (!failed.isEmpty()) {
                QString first = failed.first().toString();
                const int body = int(first.indexOf(QLatin1String("): ")));
                if (body > 0)
                    first.truncate(body + 1); // without the answer's body
                line += QStringLiteral(", failed request%1: %2 (preview_network)")
                            .arg(failed.size() == 1 && !p.contains("failed_requests_more") ? "" : "s", first.left(160));
            }
        }
        lines << line;
    }
#endif
    const QJsonArray rows = ideProblems(QString()).value("rows").toArray();
    int errors = 0, warnings = 0;
    QSet<QString> files;
    for (const QJsonValue &v : rows) {
        const int sev = v.toObject().value("severity").toInt();
        if (sev > 2)
            continue;
        sev == 1 ? ++errors : ++warnings;
        files.insert(v.toObject().value("path").toString());
    }
    if (errors + warnings > 0)
        lines << QStringLiteral("Problems: %1 error%2, %3 warning%4 in %5 file%6 (get_problems lists them)")
                     .arg(errors).arg(errors == 1 ? "" : "s").arg(warnings).arg(warnings == 1 ? "" : "s")
                     .arg(files.size()).arg(files.size() == 1 ? "" : "s");
    if (m_debug && m_debug->state() != DebugSession::State::Idle) {
        const QString state = ideDebugState(0, 0, true).value("state").toString();
        QString line = QStringLiteral("Debugger: a program is %1").arg(state);
        if (m_debug->state() == DebugSession::State::Suspended && !m_debug->lastStop().frames.isEmpty()) {
            const DebugStop &stop = m_debug->lastStop();
            const DebugFrame &f = stop.frames.first();
            const QString file = resolveSource(f.pkgPath, f.sourceName);
            line += QStringLiteral(" (%1) at %2:%3").arg(stop.reason, file.isEmpty() ? f.sourceName : ideRelative(file)).arg(f.line);
        }
        lines << line + QStringLiteral(" (debug_state shows it)");
    }
    if (androidAvailable() && (m_androidRunner->isRunning() || m_androidBar->appRunning())) {
        const AndroidRunner::State st = m_androidRunner->state();
        const QString run = st == AndroidRunner::State::Building     ? QStringLiteral(", building")
                            : st == AndroidRunner::State::Installing ? QStringLiteral(", installing")
                            : m_androidRunner->isLive()              ? QStringLiteral(", live reload on")
                                                                     : QString();
        lines << QStringLiteral("Android: %1 %2 on %3%4").arg(m_androidAppId, m_androidBar->appRunning() ? QStringLiteral("running") : QStringLiteral("not running"),
                                                            androidDeviceSerial(), run);
    }
    if (m_terminal->isRunning())
        for (const TerminalPanel::Pane &pane : m_terminal->panes())
            if (pane.terminal->commandRunning()) {
                lines << QStringLiteral("Terminal: a command is running in tab %1 (terminal_output shows it)").arg(pane.tab);
                break;
            }
    return QJsonObject{{"lines", QJsonArray::fromStringList(lines)}};
}

// The chat's tool groups this project offers (AgentTools::allGroups): the preview tools where the web preview has
// something to show, the server tools where QODE runs a server, HTTP requests where there are .http files or a
// Spring Boot / Ktor server, the debugger in Java / Kotlin projects, the Android tools where the Android bar shows (an
// app module). Core tools are always there.
QJsonObject MainWindow::ideToolGroups() const
{
    const bool web = m_serverBar && m_serverBar->isAvailable();
    const bool expo = m_expoBar && m_expoBar->isAvailable();
    const bool spring = m_springBar && m_springBar->isAvailable();
    const bool ktor = m_ktorBar && m_ktorBar->isAvailable();
    const bool python = m_pythonBar && m_pythonBar->isAvailable();
    bool httpFiles = false, debugFiles = false;
    for (const QString &f : m_projectFiles->files()) {
        httpFiles = httpFiles || f.endsWith(QLatin1String(".http")) || f.endsWith(QLatin1String(".rest"));
        if (!debugFiles) {
            const QString language = DebugAdapters::languageOf(f);
            debugFiles = !language.isEmpty(); // jvm, native, python
        }
        if (httpFiles && debugFiles)
            break;
    }
    QJsonArray groups;
#ifdef QODE_HAS_WEBENGINE
    if (web || expo || python)
        groups.append(QStringLiteral("preview"));
#endif
    if (web || expo || spring || ktor || python)
        groups.append(QStringLiteral("servers"));
    if (httpFiles || spring || ktor || python)
        groups.append(QStringLiteral("http"));
    if (debugFiles || (m_projects->hasProject() && (JvmTools::isJvmBuild(m_projects->root()) || DebugAdapters::isNativeProject(m_projects->root()))))
        groups.append(QStringLiteral("debug"));
    if (androidAvailable())
        groups.append(QStringLiteral("android"));
    if (m_projects->hasProject())
        for (const char *name : {"settings.gradle.kts", "settings.gradle", "build.gradle.kts", "build.gradle"})
            if (QFileInfo::exists(m_projects->root() + QLatin1Char('/') + QLatin1String(name))) {
                groups.append(QStringLiteral("gradle"));
                break;
            }
    return QJsonObject{{"groups", groups}};
}

QHash<QString, QAction *> MainWindow::ideOptionActions() const
{
    return {{"word_wrap", m_wordWrapAct},
            {"minimap", m_minimapAct},
            {"breadcrumbs", m_breadcrumbsAct},
            {"sticky_scroll", m_stickyAct},
            {"edit_predictions", m_predictAct},
            {"indent_guides", m_indentGuidesAct},
            {"inline_blame", m_blameInlineAct},
            {"blame_gutter", m_blameGutterAct},
            {"hidden_files", m_hiddenFilesAct},
            {"parameter_hints", m_hintParamsAct},
            {"type_hints", m_hintTypesAct},
            {"semantic_highlighting", m_semanticAct},
            {"symbol_highlight", m_symbolHighlightAct},
            {"light_bulb", m_lightBulbAct},
            {"format_on_save", m_formatOnSaveAct},
            {"organize_imports_on_save", m_organizeOnSaveAct},
            {"fix_all_on_save", m_fixOnSaveAct},
            {"trim_trailing_whitespace", m_trimAct},
            {"insert_final_newline", m_finalNewlineAct},
            {"auto_activate_venv", m_venvAct}};
}

QJsonObject MainWindow::ideState() const
{
    QJsonObject out;
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    if (Document *doc = m_editors->currentDocument()) {
        const QString p = doc->filePath();
        out.insert("current_file", !root.isEmpty() && Platform::isUnder(p, root) ? p.mid(root.size() + 1) : p);
    }

    const QString active = SettingsManager::instance().theme();
    QJsonObject current{{"id", active}};
    QJsonArray themes;
    for (const ThemeManager::Info &info : ThemeManager::instance().themes()) {
        themes.append(QJsonObject{{"id", info.id}, {"name", info.name}, {"dark", info.dark}});
        if (info.id == active)
            current = QJsonObject{{"id", info.id}, {"name", info.name}, {"dark", info.dark}};
    }
    out.insert("theme", QJsonObject{{"current", current}, {"available", themes}});

    QJsonObject panels;
    const bool side = m_explorerAct->isChecked();
    panels.insert("sidebar", side);
    for (int i = 0; i < kSections.size(); ++i)
        panels.insert(kSections.at(i), side && m_side->isExpanded(i));
    panels.insert("terminal", m_terminal->isVisible());
    panels.insert("editor", m_editorColumn->isVisible());
    QString right = QStringLiteral("hidden");
    if (m_rightStack->parentWidget()->isVisible()) {
        QWidget *w = m_rightStack->currentWidget();
        right = w == m_md ? QStringLiteral("markdown preview")
              : w == m_gradle ? QStringLiteral("gradle")
              : w == m_maven ? QStringLiteral("maven")
              : w == m_spring ? QStringLiteral("spring_boot")
              : w == m_ktor ? QStringLiteral("ktor")
              : w == m_http ? QStringLiteral("http_client")
              : w == m_webPreview ? QStringLiteral("web_preview")
              : w == m_debugPanel ? QStringLiteral("debugger")
                              : QStringLiteral("image / video / svg preview");
    }
    panels.insert("right_panel", right);
    panels.insert("gradle_available", m_gradleAct->isVisible());
    panels.insert("maven_available", m_mavenAct->isVisible());
    panels.insert("spring_boot_available", m_springAct->isVisible());
    panels.insert("ktor_available", m_ktorAct->isVisible());
#ifdef QODE_HAS_WEBENGINE
    panels.insert("web_preview_available", previewAvailable());
    if (previewAvailable())
        out.insert("web_preview", idePreviewStatus());
#else
    panels.insert("web_preview_available", false);
#endif
    out.insert("panels", panels);

    QJsonObject options;
    const auto acts = ideOptionActions();
    for (auto it = acts.cbegin(); it != acts.cend(); ++it)
        options.insert(it.key(), it.value()->isChecked());
    options.insert("fullscreen", isFullScreen());
    options.insert("ui_zoom", SettingsManager::instance().uiZoom());
    out.insert("options", options);
    return out;
}

QJsonObject MainWindow::ideSetTheme(const QString &wanted)
{
    const QString w = wanted.trimmed();
    QStringList names;
    for (const ThemeManager::Info &info : ThemeManager::instance().themes()) {
        if (info.id.compare(w, Qt::CaseInsensitive) == 0 || info.name.compare(w, Qt::CaseInsensitive) == 0) {
            SettingsManager::instance().setTheme(info.id);
            return QJsonObject{{"theme", info.name}, {"dark", info.dark}, {"summary", QStringLiteral("now %1").arg(info.name)}};
        }
        names << QStringLiteral("%1 (%2)").arg(info.id, info.dark ? QStringLiteral("dark") : QStringLiteral("light"));
    }
    return error(QStringLiteral("no theme '%1'; available: %2").arg(w, names.join(QStringLiteral(", "))));
}

QJsonObject MainWindow::ideShowPanel(const QString &panel, bool visible)
{
    const QString done = visible ? QStringLiteral("shown") : QStringLiteral("hidden");
    if (panel == QLatin1String("sidebar")) {
        m_explorerAct->setChecked(visible);
        return QJsonObject{{"summary", done}};
    }
    if (const int section = kSections.indexOf(panel); section >= 0) {
        if (visible)
            m_explorerAct->setChecked(true);
        m_side->setExpanded(section, visible);
        return QJsonObject{{"summary", done}};
    }
    if (panel == QLatin1String("terminal")) {
        if (visible) {
            showTerminal();
            m_terminal->ensureStarted();
        } else if (m_terminal->isVisible()) {
            toggleTerminal();
        }
        return QJsonObject{{"summary", done}};
    }
    if (panel == QLatin1String("editor")) {
        if (!visible && !m_agentIsland->isVisible())
            return error(QStringLiteral("the editor is the only thing shown; it cannot be hidden"));
        m_editorHiddenByUser = !visible;
        setEditorColumnVisible(visible);
        return QJsonObject{{"summary", done}};
    }
    QWidget *island = m_rightStack->parentWidget();
    if (panel == QLatin1String("right_panel")) {
        if (!visible) {
            if (island->isVisible())
                hideMedia();
            return QJsonObject{{"summary", done}};
        }
        if (island->isVisible())
            return QJsonObject{{"summary", QStringLiteral("already shown")}};
        return error(QStringLiteral("the right panel needs something to show: use open_file with where=preview, or the gradle / maven / spring_boot / ktor panel"));
    }
    if (panel == QLatin1String("web_preview")) {
#ifndef QODE_HAS_WEBENGINE
        return error(QStringLiteral("this QODE was built without the web preview (Qt WebEngine)"));
#endif
        if (!previewAvailable())
            return error(QStringLiteral("this project has nothing to preview (no web dev server, Expo app or Python web app)"));
        const bool shown = rightPanelShows(m_webPreview);
        if (shown != visible)
            toggleWebPreview();
        return QJsonObject{{"summary", done}};
    }
    if (panel == QLatin1String("gradle") || panel == QLatin1String("spring_boot")) {
        const bool gradle = panel == QLatin1String("gradle");
        if (!(gradle ? m_gradleAct : m_springAct)->isVisible())
            return error(gradle ? QStringLiteral("this is not a Gradle project") : QStringLiteral("this is not a Spring Boot project"));
        const bool shown = rightPanelShows(gradle ? static_cast<QWidget *>(m_gradle) : static_cast<QWidget *>(m_spring));
        if (shown != visible)
            gradle ? toggleGradlePanel() : toggleSpringPanel();
        return QJsonObject{{"summary", done}};
    }
    if (panel == QLatin1String("maven")) {
        if (!m_mavenAct->isVisible())
            return error(QStringLiteral("this is not a Maven project"));
        const bool shown = rightPanelShows(m_maven);
        if (shown != visible)
            toggleMavenPanel();
        return QJsonObject{{"summary", done}};
    }
    if (panel == QLatin1String("ktor")) {
        if (!m_ktorAct->isVisible())
            return error(QStringLiteral("this is not a Ktor server project"));
        const bool shown = rightPanelShows(m_ktor);
        if (shown != visible)
            toggleKtorPanel();
        return QJsonObject{{"summary", done}};
    }
    return error(QStringLiteral("unknown panel '%1'").arg(panel));
}

QJsonObject MainWindow::ideOpenFile(const QString &path, int line, const QString &where)
{
    if (MediaPanel::isMedia(path)) {
        showMedia(path);
        return QJsonObject{{"summary", QStringLiteral("shown in the right panel")}};
    }
    m_editorHiddenByUser = false;
    if (!(line > 0 ? m_editors->openFileAt(path, line) : m_editors->openFile(path)))
        return error(QStringLiteral("the file could not be opened"));
    setEditorColumnVisible(true);
    if (where != QLatin1String("preview"))
        return QJsonObject{{"summary", QStringLiteral("opened in the editor")}};
    Document *doc = m_editors->currentDocument();
    if (!EditorManager::isPreviewable(doc))
        return error(QStringLiteral("only images, videos, Markdown and SVG can be previewed; the file was opened in the editor instead"));
    if (!(m_rightStack->parentWidget()->isVisible() && m_previewDoc == doc))
        togglePreview();
    return QJsonObject{{"summary", QStringLiteral("previewed in the right panel")}};
}

QJsonObject MainWindow::ideSetOption(const QJsonObject &args)
{
    const QString option = args.value("option").toString();
    if (option == QLatin1String("ui_zoom")) {
        if (!args.contains("percent"))
            return error(QStringLiteral("pass percent (50-400; 100 is normal)"));
        auto &s = SettingsManager::instance();
        s.setUiZoom(args.value("percent").toInt());
        return QJsonObject{{"ui_zoom", s.uiZoom()}, {"summary", QStringLiteral("zoom %1%").arg(s.uiZoom())}};
    }
    if (!args.contains("enabled"))
        return error(QStringLiteral("pass enabled (true or false)"));
    const bool on = args.value("enabled").toBool();
    const QString state = on ? QStringLiteral("on") : QStringLiteral("off");
    if (option == QLatin1String("fullscreen")) {
        if (on != isFullScreen())
            m_fullscreenAct->trigger();
        return QJsonObject{{"summary", state}};
    }
    QAction *act = ideOptionActions().value(option);
    if (!act)
        return error(QStringLiteral("unknown option '%1'").arg(option));
    const bool was = act->isChecked();
    act->setChecked(on); // the action's toggled() stores the setting, as the menu does
    return QJsonObject{{"summary", was == on ? QStringLiteral("was already %1").arg(state) : state}};
}

QJsonObject MainWindow::ideEditorCommand(const QString &command, const QString &path, int line)
{
    m_editorHiddenByUser = false;
    if (!m_editors->openFile(path))
        return error(QStringLiteral("the file could not be opened"));
    setEditorColumnVisible(true);
    QPointer<Document> doc = m_editors->documentForPath(path);
    CodeEditor *ed = doc ? m_editors->editorFor(doc) : nullptr;
    if (!ed)
        return error(QStringLiteral("the file is not shown in an editor"));

    if (command.endsWith(QLatin1String("fold_all"))) {
        command == QLatin1String("fold_all") ? ed->foldAll() : ed->unfoldAll();
        return QJsonObject{{"summary", QStringLiteral("done")}};
    }
    if (command == QLatin1String("fold") || command == QLatin1String("unfold")) {
        const QTextBlock b = ed->document()->findBlockByNumber(qMax(1, line) - 1);
        if (!b.isValid())
            return error(QStringLiteral("line %1 is past the end of the file").arg(line));
        QTextCursor c(b);
        ed->setTextCursor(c);
        command == QLatin1String("fold") ? ed->foldCurrent() : ed->unfoldCurrent();
        return QJsonObject{{"summary", QStringLiteral("done")}};
    }
    if (command == QLatin1String("format")) {
        QString note;
        const auto c = connect(m_editors, &EditorManager::statusMessage, this, [&note](const QString &t) { note = t; });
        const bool ok = m_editors->formatCurrent();
        disconnect(c);
        if (!ok)
            return error(note.isEmpty() ? QStringLiteral("no formatter is available for this file") : note);
        return QJsonObject{{"result", note}, {"summary", note.isEmpty() ? QStringLiteral("formatted") : note}};
    }

    static const QHash<QString, QString> kinds{{"organize_imports", "source.organizeImports"},
                                               {"remove_unused_imports", "source.removeUnusedImports"},
                                               {"add_missing_imports", "source.addMissingImports"},
                                               {"fix_all", "source.fixAll"}};
    const QString kind = kinds.value(command);
    if (kind.isEmpty())
        return error(QStringLiteral("unknown command '%1'").arg(command));
    const LspServerSpec *spec = LspServers::forFile(path);
    if (!spec)
        return error(QStringLiteral("no language server handles this kind of file"));
    // A file opened just now: give its server a few seconds to start.
    QElapsedTimer clock;
    clock.start();
    while (doc && !m_lsp->isServed(doc) && clock.elapsed() < 8000) {
        bool missing = false;
        for (const LspManager::ServerState &st : m_lsp->servers(false))
            if (st.id == spec->id && st.status == LspManager::Status::NotFound)
                missing = true;
        if (missing)
            break;
        QEventLoop wait;
        QTimer::singleShot(200, &wait, &QEventLoop::quit);
        wait.exec();
    }
    if (!doc)
        return error(QStringLiteral("the file was closed"));
    if (!m_lsp->isServed(doc))
        return error(QStringLiteral("the %1 language server is not running for this file; use check_language_servers").arg(spec->displayName));
    const int applied = m_lsp->applySourceActionsBlocking(doc, {kind}, 8000);
    return QJsonObject{{"applied", applied}, {"summary", applied > 0 ? QStringLiteral("done") : QStringLiteral("the language server had nothing to do")}};
}

QJsonObject MainWindow::ideCheckServers(const QString &path)
{
    QList<const LspServerSpec *> specs;
    QJsonObject out{{"distribution", distribution()}};
    if (!path.isEmpty()) {
        if (const LspServerSpec *main = LspServers::forFile(path))
            specs << main;
        specs << LspServers::companionsFor(path, m_projects->hasProject() ? m_projects->root() : QString());
        if (specs.isEmpty()) {
            out.insert("note", QStringLiteral("QODE knows no language server for .%1 files").arg(QFileInfo(path).suffix()));
            return out;
        }
    } else {
        for (const LspServerSpec &s : LspServers::all())
            specs << &s;
    }
    const QList<LspManager::ServerState> states = m_lsp->servers();
    QSet<QString> helpGiven; // the web servers share one install and one text
    QJsonArray rows;
    for (const LspServerSpec *spec : std::as_const(specs)) {
        LspManager::ServerState st;
        for (const LspManager::ServerState &s : states)
            if (s.id == spec->id)
                st = s;
        const bool installed = st.status != LspManager::Status::NotFound;
        QJsonObject row{{"id", spec->id}, {"name", spec->displayName}, {"status", statusName(st.status, st.path)},
                        {"installed", installed}, {"qode_can_install", spec->installable}};
        if (spec->companion)
            row.insert("companion", QStringLiteral("runs next to the file's main server"));
        if (!st.path.isEmpty())
            row.insert("executable", st.path);
        if (!st.detail.isEmpty() && st.status != LspManager::Status::Running)
            row.insert("detail", st.detail);
        const QString missing = spec->installable ? missingPrerequisites(*spec) : QString();
        if (!missing.isEmpty())
            row.insert("missing_prerequisites", missing);
        const QString key = spec->managedId.isEmpty() ? spec->id : spec->managedId;
        if ((!installed || !missing.isEmpty()) && !helpGiven.contains(key)) {
            row.insert("install_help", spec->installHelp);
            helpGiven.insert(key);
        }
        rows.append(row);
    }
    out.insert("servers", rows);
    return out;
}

QJsonObject MainWindow::ideLspLog(const QString &server, const QString &path, int lines, const QString &grep)
{
    QStringList ids;
    if (!server.trimmed().isEmpty()) {
        if (!LspServers::byId(server.trimmed()))
            return error(QStringLiteral("no language server '%1'; take the id from check_language_servers").arg(server));
        ids << server.trimmed();
    } else if (!path.isEmpty()) {
        if (const LspServerSpec *main = LspServers::forFile(path))
            ids << main->id;
        for (const LspServerSpec *c : LspServers::companionsFor(path, m_projects->hasProject() ? m_projects->root() : QString()))
            ids << c->id;
        if (ids.isEmpty())
            return error(QStringLiteral("QODE knows no language server for .%1 files").arg(QFileInfo(path).suffix()));
    }
    const QRegularExpression re(grep, QRegularExpression::CaseInsensitiveOption);
    const int n = qBound(1, lines, 400);
    QJsonArray out;
    QStringList bits;
    for (const LspManager::ServerState &st : m_lsp->servers(false)) {
        if (!ids.isEmpty() && !ids.contains(st.id))
            continue;
        QStringList log = m_lsp->logOf(st.id);
        if (ids.isEmpty() && log.isEmpty())
            continue; // the overview lists only servers that said something
        if (!grep.isEmpty()) {
            QStringList keep;
            for (const QString &l : std::as_const(log))
                if (re.isValid() ? re.match(l).hasMatch() : l.contains(grep, Qt::CaseInsensitive))
                    keep << l;
            log = keep;
        }
        const int take = ids.isEmpty() ? qMin(n, 20) : n;
        const QStringList tail = log.mid(qMax(0, int(log.size()) - take));
        QString text = tail.join(QLatin1Char('\n'));
        if (text.size() > 12000)
            text = QStringLiteral("…") + text.right(12000);
        QJsonObject o{{"server", st.id}, {"name", st.name}, {"status", statusName(st.status, st.path)}, {"log", text}};
        if (log.size() > tail.size())
            o.insert("earlier_lines", int(log.size() - tail.size()));
        if (!st.detail.isEmpty())
            o.insert("detail", st.detail);
        if (!st.progress.isEmpty())
            o.insert("busy_with", st.progress);
        if (!st.importError.isEmpty())
            o.insert("import_error", st.importError);
        out.append(o);
        bits << QStringLiteral("%1 %2").arg(st.id, statusName(st.status, st.path));
    }
    if (out.isEmpty())
        return QJsonObject{{"servers", out}, {"summary", ids.isEmpty() ? QStringLiteral("no language server has logged anything") : QStringLiteral("no log")}};
    return QJsonObject{{"servers", out}, {"summary", bits.join(QStringLiteral(" · "))}};
}

QJsonObject MainWindow::ideInstallServer(const QString &id)
{
    const LspServerSpec *spec = LspServers::byId(id.trimmed());
    if (!spec)
        return error(QStringLiteral("no language server '%1'; take the id from check_language_servers").arg(id));
    if (!spec->installable)
        return error(QStringLiteral("QODE cannot set up %1 itself; give the user the install command for their system "
                                    "(check_language_servers has it) to run in a terminal")
                         .arg(spec->displayName));
    const QString missing = missingPrerequisites(*spec);
    if (!missing.isEmpty())
        return error(QStringLiteral("%1 must be installed first (by the user: sudo apt … / winget …): give the user the command for "
                                    "their system from check_language_servers")
                         .arg(missing));
    if (!installLspServer(spec->id))
        return error(QStringLiteral("the user closed the installer without setting the server up; do not retry"));
    return QJsonObject{{"installed", spec->displayName}, {"summary", QStringLiteral("%1 set up").arg(spec->displayName)}};
}
