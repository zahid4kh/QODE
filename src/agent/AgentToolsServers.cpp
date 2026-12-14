// The "servers" tool group: the servers QODE runs for the project (web dev server, Expo web Metro, Spring Boot, Ktor, Python web apps),
// listed, started, restarted, stopped and their logs read through Hooks::ide (MainWindowIdeServers.cpp). A start waits
// here, polling the server's state, until it runs or fails, so the model gets the outcome (and the log on a failure)
// in one call.
#include "AgentToolHelpers.h"

#include <QDateTime>
#include <QFileInfo>

namespace agent {

namespace {
constexpr int kDefaultWait = 120, kMaxWait = 300; // seconds; a Spring Boot / Ktor build can take a while

// The answer without the internal start counter.
QJsonObject shown(QJsonObject o)
{
    o.remove("starts");
    o.remove("summary");
    return o;
}

QString serverName(const QJsonObject &a)
{
    return str(a, "server").isEmpty() ? QStringLiteral("the server") : str(a, "server");
}

// The status of the server `id` names; with no id, of the only server (server_status without an id lists them all).
QJsonObject serverInfo(const std::function<QJsonObject(const QString &, const QJsonObject &)> &ide, const QString &id)
{
    if (!ide)
        return QJsonObject{{"error", "the IDE cannot be controlled right now"}};
    const QJsonObject r = ide(QStringLiteral("server_status"), QJsonObject{{"server", id}});
    if (!r.contains("servers"))
        return r;
    const QJsonArray list = r.value("servers").toArray();
    if (list.size() == 1)
        return list.first().toObject();
    QStringList ids;
    for (const QJsonValue &v : list)
        ids << v.toObject().value("server").toString();
    return QJsonObject{{"error", list.isEmpty() ? QStringLiteral("QODE runs no server in this project")
                                                : QStringLiteral("the project has several servers; pass server: %1").arg(ids.join(QStringLiteral(", ")))}};
}
} // namespace

ToolResult AgentTools::serverStatusTool(const QJsonObject &a)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    QJsonObject r = m_hooks.ide(QStringLiteral("server_status"), QJsonObject{{"server", str(a, "server")}});
    if (r.contains("error"))
        return fail(r.value("error").toString());
    if (r.contains("servers")) {
        QJsonArray list;
        for (const QJsonValue &v : r.value("servers").toArray())
            list.append(shown(v.toObject()));
        return success(QJsonObject{{"servers", list}}, r.value("summary").toString());
    }
    return success(shown(r), r.value("state").toString());
}

ToolResult AgentTools::serverControlTool(const QString &what, const QJsonObject &a)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    const QJsonObject before = serverInfo(m_hooks.ide, str(a, "server"));
    if (before.contains("error"))
        return fail(before.value("error").toString());
    const QString server = before.value("server").toString();
    if (what != QLatin1String("stop"))
        flushEdits(); // the server builds what is on disk
    const bool clean = what == QLatin1String("restart") && a.value("clean").toBool();
    const QJsonObject r = m_hooks.ide(QStringLiteral("server_control"), QJsonObject{{"server", server}, {"what", what}, {"clean", clean}});
    if (r.contains("error"))
        return fail(r.value("error").toString());
    if (r.value("already").toBool())
        return success(QJsonObject{{"server", server}, {"state", "running"}, {"url", r.value("url")}, {"note", "it was already running; use server_restart to restart it"}},
                       QStringLiteral("already running"));

    QJsonObject now;
    auto status = [&] {
        now = m_hooks.ide(QStringLiteral("server_status"), QJsonObject{{"server", server}});
        return now.value("state").toString();
    };
    if (what == QLatin1String("stop")) {
        waitUntil([&] { return status() != QLatin1String("running") && now.value("state").toString() != QLatin1String("starting"); }, 10000, m_cancelled);
        return success(shown(now), now.value("state").toString());
    }

    const int started = before.value("starts").toInt();
    const int waitSec = qBound(0, a.value("wait_seconds").toInt(kDefaultWait), kMaxWait);
    const bool settled = waitUntil([&] { return status() != QLatin1String("starting") && now.value("starts").toInt() > started; }, waitSec * 1000, m_cancelled);
    QJsonObject out = shown(now);
    if (clean)
        out.insert("cleared", r.value("cleared").toArray());
    const QString state = now.value("state").toString();
    // The log's tail tells why it failed (or what it is doing when it is still starting).
    auto tail = [&](int lines) {
        const QJsonObject log = m_hooks.ide(QStringLiteral("server_log"), QJsonObject{{"server", server}, {"lines", lines}});
        return log.value("log").toString();
    };
    if (!settled) {
        out.insert("note", m_cancelled ? QStringLiteral("stopped waiting (the user pressed Stop); the server keeps starting")
                                       : QStringLiteral("still starting after %1 s; check again with server_status or server_log").arg(waitSec));
        out.insert("log_tail", tail(25));
        return success(out, m_cancelled ? QStringLiteral("stopped waiting") : QStringLiteral("still starting"));
    }
    if (state != QLatin1String("running")) {
        ToolResult f = fail(QStringLiteral("%1 %2").arg(server, state == QLatin1String("failed") ? QStringLiteral("failed to start") : QStringLiteral("stopped")));
        f.response = out;
        f.response.insert("error", f.summary + (now.contains("failure") ? QStringLiteral(": ") + now.value("failure").toString() : QString()));
        f.response.insert("log_tail", tail(60));
        return f;
    }
    return success(out, QStringLiteral("running at %1").arg(now.value("url").toString()));
}

ToolResult AgentTools::serverLogTool(const QJsonObject &a)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    QJsonObject args{{"server", str(a, "server")}, {"lines", a.value("lines").toInt(80)}};
    if (!str(a, "grep").isEmpty())
        args.insert("grep", str(a, "grep"));
    const QJsonObject r = m_hooks.ide(QStringLiteral("server_log"), args);
    if (r.contains("error"))
        return fail(r.value("error").toString());
    return success(shown(r), r.value("summary").toString());
}

void AgentTools::registerServerTools()
{
    m_groupText.insert(QStringLiteral("servers"),
                       QStringLiteral("Servers\n"
                                      "- QODE runs this project's servers (web dev server, an Expo app's web version, Spring Boot, Ktor, a Django / Flask / FastAPI app). Use "
                                      "server_status / server_start / server_restart / server_stop / server_log for them, never run_command: "
                                      "run_command waits for the command to end, and a server never ends.\n"
                                      "- When the user reports an error from the running app, or after a change the server does not reload by "
                                      "itself (build files, configuration, server code without hot reload), read server_log, restart it and "
                                      "check that it comes back up.\n"
                                      "- Each message's [Editor context] lists the servers and their state: one listed as running is up at that "
                                      "url; never start it again or ask the user to start it.\n"
                                      "- When the user wants to see or try the app and its server is stopped, offer to start it (or start it when "
                                      "they asked for something that needs it running); do not start servers unasked.\n"
                                      "- Web apps: web_project_info tells what the app is (framework, versions, scripts, config files), whether its "
                                      "dependencies are installed, env variables the code reads that are not set, the dev server, the web language servers and the preview, with next steps. Read "
                                      "it first when you start working on a web app. Without node_modules the server cannot start: offer the "
                                      "install (run_command) first.\n"
                                      "- Hard restart: when a web page shows an error that is already fixed in the code, a stale page or a build "
                                      "error that stays after a plain restart (corrupt dev cache), or after changing the framework config, "
                                      "tsconfig paths or dependencies, use server_restart with clean=true: it stops the server, deletes the "
                                      "framework's dev cache (.next, node_modules/.vite ...) and starts it again. Say so to the user first.\n"
                                      "- Debugging a web app: combine server_log (the server side: build errors, server components, API "
                                      "routes), preview_console (the browser side), get_diagnostics (TypeScript and ESLint as the editor sees "
                                      "them) and language_server_log (when the editor's diagnostics look missing or wrong).\n"
                                      "- While a web app's dev server runs, your edits of its files are saved after each round of tool calls and "
                                      "the last edit of such a file answers with dev_server_after_edit: the errors the server printed since "
                                      "(build errors, failed requests), the error overlay the preview's page shows and its new console errors. "
                                      "Fix what your edits broke before you answer; {\"ok\": true} means the server and the page took the change."));
    auto serverParam = Param{"server", "string", "Server id from server_status (web, expo:<folder>, spring, ktor). Optional when there is only one.", false};
    auto detail = [this](const QString &verb) {
        return [this, verb](const QJsonObject &a) {
            const QJsonObject s = serverInfo(m_hooks.ide, str(a, "server"));
            QString text = QStringLiteral("%1 %2").arg(verb, s.value("name").toString(serverName(a)));
            if (!s.value("folder").toString().isEmpty())
                text += QStringLiteral(" in %1").arg(s.value("folder").toString());
            return text + QStringLiteral(":\n\n") + s.value("command").toString();
        };
    };

    Spec status{"server_status", "The servers QODE runs for this project: id, name, state (stopped, starting, running, failed), port and url "
                                 "when running, the command it runs.",
                makeSchema({serverParam}), Risk::ReadOnly, [this](const QJsonObject &a) { return serverStatusTool(a); },
                [](const QJsonObject &a) { return str(a, "server").isEmpty() ? QStringLiteral("Check the servers") : QStringLiteral("Check %1").arg(str(a, "server")); }, {}};
    status.group = QStringLiteral("servers");
    add(status);

    Spec start{"server_start", "Start a server the way QODE's toolbar does (its configured command, environment and port) and wait until it "
                               "runs or fails; a failure answers with the end of its log. Unsaved edits are saved first. The user approves it.",
               makeSchema({serverParam, {"wait_seconds", "integer", "How long to wait for it to come up. Default 120, max 300.", false}}),
               Risk::Dangerous, [this](const QJsonObject &a) { return serverControlTool(QStringLiteral("start"), a); },
               [](const QJsonObject &a) { return QStringLiteral("Start %1").arg(serverName(a)); }, detail(QStringLiteral("Start"))};
    start.group = QStringLiteral("servers");
    add(start);

    Spec restart{"server_restart", "Stop a server and start it again (or start it when it is stopped), then wait like server_start. For changes it "
                                   "does not pick up by itself. clean=true makes it a hard restart of the web dev server: its dev cache "
                                   "(.next, node_modules/.vite, .svelte-kit ...) is deleted while it is stopped.",
                 makeSchema({serverParam, {"wait_seconds", "integer", "Default 120, max 300.", false},
                             {"clean", "boolean", "Web dev server only: delete the framework's dev cache before starting (stale pages, errors that "
                                                  "outlive their fix, config changes). Default false.", false}}),
                 Risk::Dangerous, [this](const QJsonObject &a) { return serverControlTool(QStringLiteral("restart"), a); },
                 [](const QJsonObject &a) {
                     return a.value("clean").toBool() ? QStringLiteral("Hard restart %1 (clear its cache)").arg(serverName(a))
                                                      : QStringLiteral("Restart %1").arg(serverName(a));
                 },
                 [detail](const QJsonObject &a) {
                     QString text = detail(QStringLiteral("Restart"))(a);
                     if (a.value("clean").toBool())
                         text += QStringLiteral("\n\nThe framework's dev cache (.next, node_modules/.vite …) is deleted first; it is rebuilt on start.");
                     return text;
                 }};
    restart.group = QStringLiteral("servers");
    add(restart);

    Spec stop{"server_stop", "Stop a running server.", makeSchema({serverParam}), Risk::Edit,
              [this](const QJsonObject &a) { return serverControlTool(QStringLiteral("stop"), a); },
              [](const QJsonObject &a) { return QStringLiteral("Stop %1").arg(serverName(a)); }, {}};
    stop.group = QStringLiteral("servers");
    add(stop);

    Spec info{"web_project_info", "The web app QODE runs (web projects only): framework, package.json name and scripts, the versions of the "
                                  "main packages as installed, package manager and lockfile, whether the dependencies are installed, config "
                                  "and .env file names, the routes (pages, API routes and generated files with the file of each, from the file-based "
                                  "router or the routes declared in code), the env variables the code reads that no .env file loaded in development sets "
                                  "(env.missing, names and where they are read, never values) or that browser code cannot see without the public prefix, "
                                  "dev caches, the dev server's state and url, the web language servers, the preview, "
                                  "and next_steps (what to offer the user). Changes nothing.",
              makeSchema({}), Risk::ReadOnly,
              [this](const QJsonObject &) { return ideTool(QStringLiteral("web_project"), {}, QStringLiteral("read")); },
              [](const QJsonObject &) { return QStringLiteral("Look at the web app"); }, {}};
    info.group = QStringLiteral("servers");
    add(info);

    Spec log{"server_log", "The end of a server's output (this run, or the last one): build errors, stack traces, requests.",
             makeSchema({serverParam, {"lines", "integer", "How many of the last lines. Default 80, max 400.", false},
                         {"grep", "string", "Only lines matching this (case-insensitive regular expression), e.g. \"error|exception\".", false}}),
             Risk::ReadOnly, [this](const QJsonObject &a) { return serverLogTool(a); },
             [](const QJsonObject &a) {
                 const QString s = QStringLiteral("Read the log of %1").arg(serverName(a));
                 return str(a, "grep").isEmpty() ? s : s + QStringLiteral(" (“%1”)").arg(shorten(str(a, "grep"), 30));
             }, {}};
    log.group = QStringLiteral("servers");
    add(log);
}

namespace {
// Files a web dev server rebuilds the page from.
bool webSource(const QString &path)
{
    static const QStringList exts{"js", "jsx", "ts", "tsx", "mjs", "cjs", "mts", "cts", "vue", "svelte", "astro", "css", "scss",
                                  "sass", "less", "mdx", "md", "html", "json"};
    return exts.contains(QFileInfo(path).suffix().toLower());
}

// The lines of a dev server's output that report a failure, each with the lines that follow it up to a blank one (the
// code frame, the import trace), at most `limit` characters.
QString serverErrors(const QString &output, int limit = 3000)
{
    static const QRegularExpression bad(
        QStringLiteral(R"re(\berror\b|⨯|✖|✘|failed to (?:compile|load|resolve)|module not found|can(?:no|')t find module|cannot resolve|)re"
                       R"re(syntaxerror|typeerror|referenceerror|unexpected token|internal server error|pre-transform error|\[plugin:|)re"
                       R"re(\b(?:GET|POST|PUT|PATCH|DELETE)\b\s+\S+\s+5\d\d\b)re"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression none(QStringLiteral(R"(\b0 errors?\b|\bno errors?\b|errorBoundary|error\.(?:tsx|jsx|js|vue|svelte)\b)"),
                                         QRegularExpression::CaseInsensitiveOption);
    const QStringList lines = output.split(QLatin1Char('\n'));
    QStringList out;
    int size = 0;
    for (int i = 0; i < lines.size() && size < limit; ++i) {
        if (!bad.match(lines.at(i)).hasMatch() || none.match(lines.at(i)).hasMatch())
            continue;
        for (int j = i; j < lines.size() && j < i + 12; ++j) {
            if (j > i && lines.at(j).trimmed().isEmpty())
                break;
            out << lines.at(j).trimmed().left(400);
            size += int(out.last().size()) + 1;
            i = j;
        }
    }
    QString text = out.join(QLatin1Char('\n'));
    if (text.size() > limit)
        text = text.left(limit) + QStringLiteral("\n…");
    return maskSecrets(text);
}
} // namespace

void AgentTools::beginRound()
{
    // Taken before the round's edits: the editor's autosave may save them (and the server rebuild) before the check.
    m_roundMarks = m_hooks.ide ? m_hooks.ide(QStringLiteral("web_check"), QJsonObject{{"phase", "marks"}}).value("servers").toObject() : QJsonObject();
}

AgentTools::DevCheck AgentTools::startDevCheck(const QVector<ToolResult> &results)
{
    DevCheck c;
    if (!m_hooks.ide)
        return c;
    QJsonArray files;
    for (const ToolResult &r : results) {
        QString abs, err;
        if (r.ok && r.hasChange && webSource(r.change.path) && resolve(r.change.path, &abs, &err)) {
            files.append(abs);
            c.path = r.change.path;
        }
    }
    if (files.isEmpty())
        return c;
    const QJsonObject m = m_hooks.ide(QStringLiteral("web_check"), QJsonObject{{"phase", "mark"}, {"files", files}});
    c.server = m.value("server").toString();
    if (c.server.isEmpty())
        return c;
    const QJsonObject before = m_roundMarks.value(c.server).toObject();
    const QJsonObject &from = before.isEmpty() ? m : before;
    c.mark = qint64(from.value("mark").toDouble());
    c.console = from.value("console").toInt(-1);
    flushEdits(); // the server rebuilds from what is on disk
    c.savedAt = QDateTime::currentMSecsSinceEpoch();
    return c;
}

ToolResult AgentTools::finishDevCheck(const DevCheck &c)
{
    QJsonObject r;
    auto read = [&] {
        r = m_hooks.ide(QStringLiteral("web_check"), QJsonObject{{"phase", "read"}, {"server", c.server}, {"mark", double(c.mark)}, {"console", c.console}});
    };
    // A bundler sees a saved file within a few hundred ms and the page reloads after it: at least 2 s after the save,
    // then until the server has printed nothing for 0.8 s and the page is not loading, 8 s at most.
    waitUntil([&] {
        read();
        const qint64 since = QDateTime::currentMSecsSinceEpoch() - c.savedAt;
        if (since < 2000)
            return false;
        return since >= 8000 || (r.value("quiet_ms").toInt() >= 800 && !r.value("loading").toBool());
    }, 9000, m_cancelled);
    read();
    if (r.contains("error"))
        return fail(r.value("error").toString());

    QJsonObject out;
    QStringList found;
    const QString errors = serverErrors(r.value("output").toString());
    if (!errors.isEmpty()) {
        out.insert("server_output", errors);
        found << QStringLiteral("errors in the server's output");
    }
    const QJsonObject page = r.value("page_error").toObject();
    if (!page.isEmpty()) {
        out.insert("page_error", page);
        found << QStringLiteral("the page shows %1").arg(page.value("title").toString());
    }
    const QJsonArray console = r.value("console_errors").toArray();
    if (!console.isEmpty()) {
        out.insert("console_errors", console);
        found << plural(int(console.size()), "console error", "console errors");
    }
    if (found.isEmpty()) {
        out.insert("ok", true);
        if (!r.value("page_shown").toBool())
            out.insert("note", QStringLiteral("only the server's output was checked: the page is not open in the preview, so a page error would not show here"));
    } else {
        out.insert("fix", QStringLiteral("fix what your edits broke before you answer; errors that are not about your change may be older"));
        out.insert("page", r.value("url").toString());
    }
    if (m_cancelled)
        out.insert("note", QStringLiteral("stopped waiting (the user pressed Stop)"));
    ToolResult t = success(out, found.isEmpty() ? QStringLiteral("no errors") : found.join(QStringLiteral(", ")));
    t.call = devCheckCall(c.server);
    return t;
}

} // namespace agent
