#include "QodeMcp.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

namespace claudecode {

namespace {
// The MCP revision answered when the CLI asks for none (it always names one).
constexpr const char *kProtocol = "2025-06-18";

QJsonObject rpcResult(const QJsonValue &id, const QJsonObject &result)
{
    return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
}

QJsonObject rpcError(const QJsonValue &id, int code, const QString &message)
{
    return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}
} // namespace

// What Claude Code gets. Not the file, edit, command or git tools (it has its own), not editor_command (it changes
// unsaved editor buffers while Claude Code writes the files on disk), and not yet the HTTP tools.
const QStringList &QodeMcp::exposed()
{
    static const QStringList names{
        // core
        "get_ide_state", "get_problems", "get_diagnostics", "semantic_search", "show_panel", "open_file", "terminal_output",
        "check_language_servers", "install_language_server", "language_server_log",
        // group "servers"
        "server_status", "server_start", "server_restart", "server_stop", "server_log", "web_project_info",
        // group "preview"
        "preview_status", "preview_screenshot", "preview_snapshot", "preview_console", "preview_network", "preview_check_routes", "preview_set_viewport", "preview_navigate", "preview_click",
        "preview_type", "preview_eval",
        // group "debug"
        "debug_breakpoints", "debug_start", "debug_state", "debug_step", "debug_evaluate", "debug_stop",
        // group "android"
        "android_status", "android_run", "android_launch", "android_check", "logcat", "android_screenshot", "android_resources",
        "compose_previews",
        // group "gradle"
        "gradle_doctor"};
    return names;
}

QodeMcp::QodeMcp(QObject *parent)
    : QObject(parent)
{
}

void QodeMcp::setHooks(const agent::AgentTools::Hooks &hooks)
{
    m_tools.setHooks(hooks);
    m_hasHooks = true;
}

void QodeMcp::setRoot(const QString &root)
{
    m_root = root;
    if (!root.isEmpty())
        m_tools.setRoot(root);
}

void QodeMcp::refreshGroups()
{
    m_groups.clear();
    if (m_tools.hooks().ide)
        for (const QJsonValue &v : m_tools.hooks().ide(QStringLiteral("tool_groups"), {}).value("groups").toArray())
            m_groups << v.toString();
    m_tools.setGroups(m_groups);
}

bool QodeMcp::runsWithoutAsking(const QString &cliToolName) const
{
    if (!cliToolName.startsWith(toolPrefix()))
        return false;
    const QString name = cliToolName.mid(toolPrefix().size());
    return exposed().contains(name) && !m_tools.asksFirst(name);
}

QString QodeMcp::stateBlock(bool *quiet) const
{
    if (quiet)
        *quiet = true;
    if (!isReady() || !m_tools.hooks().ide)
        return {};
    QStringList lines;
    for (const QJsonValue &v : m_tools.hooks().ide(QStringLiteral("summary"), {}).value("lines").toArray())
        lines << QStringLiteral("- ") + v.toString();
    if (quiet)
        *quiet = lines.isEmpty();
    if (lines.isEmpty())
        lines << QStringLiteral("- QODE runs no servers, reports no problems and no command is running in its terminal.");
    return QStringLiteral("<ide_state>What QODE runs and shows now (sent when it changes since your last message; the qode "
                          "tools have the details):\n%1</ide_state>").arg(lines.join(QLatin1Char('\n')));
}

void QodeMcp::handle(const QString &requestId, const QJsonObject &message)
{
    if (!message.contains("id")) { // a notification (initialized, cancelled): nothing to answer but the receipt
        // The CLI's MCP client gives up on a call (the user pressed Stop) with notifications/cancelled, naming the
        // JSON-RPC id; no control_cancel_request comes for it. A long call (debug_start, server_start) would otherwise
        // keep waiting and hold back every call queued after it.
        if (message.value("method").toString() == QLatin1String("notifications/cancelled"))
            cancelCall(message.value("params").toObject().value("requestId"));
        emit reply(requestId, QJsonObject());
        return;
    }
    m_queue.append({requestId, message});
    if (m_running.isEmpty())
        QTimer::singleShot(0, this, &QodeMcp::next);
}

void QodeMcp::cancel(const QString &requestId)
{
    if (requestId == m_running) {
        m_dropRunning = true;
        m_tools.cancel();
        return;
    }
    for (int i = 0; i < m_queue.size(); ++i)
        if (m_queue.at(i).id == requestId) {
            m_queue.removeAt(i);
            return;
        }
}

// The call stops waiting and still answers (its control request is open; the MCP client ignores the late result).
void QodeMcp::cancelCall(const QJsonValue &rpcId)
{
    if (rpcId.isUndefined() || rpcId.isNull())
        return;
    if (!m_running.isEmpty() && m_runningRpc == rpcId) {
        m_tools.cancel();
        return;
    }
    for (int i = 0; i < m_queue.size(); ++i)
        if (m_queue.at(i).message.value("id") == rpcId) {
            const Pending p = m_queue.takeAt(i);
            emit reply(p.id, rpcError(rpcId, -32800, QStringLiteral("request cancelled")));
            return;
        }
}

void QodeMcp::reset()
{
    m_queue.clear();
    if (!m_running.isEmpty()) {
        m_dropRunning = true;
        m_tools.cancel();
    }
}

void QodeMcp::next()
{
    if (!m_running.isEmpty() || m_queue.isEmpty())
        return;
    const Pending p = m_queue.takeFirst();
    m_running = p.id;
    m_runningRpc = p.message.value("id");
    m_dropRunning = false;
    const QJsonObject out = answer(p.message);
    const bool drop = m_dropRunning;
    m_running.clear();
    m_dropRunning = false;
    if (!drop)
        emit reply(p.id, out);
    if (!m_queue.isEmpty())
        QTimer::singleShot(0, this, &QodeMcp::next);
}

QJsonObject QodeMcp::answer(const QJsonObject &message)
{
    const QJsonValue id = message.value("id");
    const QString method = message.value("method").toString();
    const QJsonObject params = message.value("params").toObject();
    if (method == QLatin1String("initialize")) {
        refreshGroups();
        return rpcResult(id, QJsonObject{{"protocolVersion", params.value("protocolVersion").toString(QString::fromLatin1(kProtocol))},
                                         {"capabilities", QJsonObject{{"tools", QJsonObject()}}},
                                         {"serverInfo", QJsonObject{{"name", serverName()}, {"version", QStringLiteral(QODE_VERSION)}}},
                                         {"instructions", instructions()}});
    }
    if (method == QLatin1String("ping"))
        return rpcResult(id, QJsonObject());
    if (method == QLatin1String("tools/list")) {
        refreshGroups();
        return rpcResult(id, QJsonObject{{"tools", m_tools.mcpToolsJson(exposed())}});
    }
    if (method == QLatin1String("tools/call"))
        return rpcResult(id, callTool(params.value("name").toString(), params.value("arguments").toObject()));
    return rpcError(id, -32601, QStringLiteral("method not found: %1").arg(method));
}

QJsonObject QodeMcp::callTool(const QString &name, const QJsonObject &args)
{
    auto failed = [](const QString &text) {
        return QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}}, {"isError", true}};
    };
    if (!isReady())
        return failed(QStringLiteral("no project is open in QODE"));
    if (!exposed().contains(name))
        return failed(QStringLiteral("unknown tool '%1'").arg(name));
    m_tools.resetCancel();
    const agent::ToolResult r = m_tools.execute(name, args);
    QJsonArray content{QJsonObject{{"type", "text"}, {"text", QString::fromUtf8(QJsonDocument(r.response).toJson(QJsonDocument::Compact))}}};
    for (const QJsonValue &v : r.images) {
        const QJsonObject image = v.toObject();
        content.append(QJsonObject{{"type", "image"}, {"data", image.value("data")}, {"mimeType", image.value("mimeType")}});
    }
    return QJsonObject{{"content", content}, {"isError", !r.ok}};
}

// The server's instructions, which the CLI puts into the model's system prompt.
QString QodeMcp::instructions() const
{
    QString text = QStringLiteral(
        "You run inside QODE, the IDE the user is looking at. These tools see and drive it.\n"
        "- Errors: after editing a file, call get_diagnostics with its path: the language server's errors and warnings of the "
        "current text (QODE opens the file for its server). get_problems lists everything QODE knows is wrong: language "
        "servers' reports and compiler errors from QODE's terminal. Both are cheaper than a build.\n"
        "- terminal_output shows what the user ran in QODE's terminal (\"why did that fail?\").\n"
        "- check_language_servers says which language servers are installed and running; language_server_log has a server's "
        "own log when diagnostics look missing or wrong or a server crashed.\n"
        "- open_file shows the user a file at a line; show_panel shows parts of the window.\n"
        "- Where a tool's text says run_command, use your Bash tool.");
    if (m_groups.contains(QLatin1String("servers")))
        text += QStringLiteral(
            "\n- QODE runs this project's servers (web dev server, an Expo app's web version, Spring Boot, Ktor, a Django / Flask / FastAPI app). Before starting "
            "a server or asking the user to, call server_status: one that is running is already up at its url. Start, restart "
            "and stop them with server_start / server_restart / server_stop, never with Bash: a second dev server takes another "
            "port and QODE's preview does not show it, and Bash waits for a command that never ends. server_log has their "
            "output (build errors, stack traces). When the user wants to see or try the app and its server is stopped, offer "
            "to start it.\n"
            "- In a web app, web_project_info is the overview (framework, versions, scripts, whether node_modules is installed, "
            "dev server, web language servers, preview) with next steps; read it when you start on the app. server_restart "
            "with clean=true is a hard restart: it deletes the framework's dev cache (.next, node_modules/.vite ...) while the "
            "server is stopped, for stale pages and errors that outlive their fix.");
    if (m_groups.contains(QLatin1String("preview")))
        text += QStringLiteral(
            "\n- QODE shows the dev server's page in its web preview. preview_status says whether it is shown and what it shows; "
            "show_panel web_preview opens it. After a visual change, look at it with preview_screenshot (preview_set_viewport "
            "for phone / tablet / desktop) before you answer, and read preview_console when the page is blank or broken. "
            "preview_snapshot gives the page as a text outline (roles, names, values, link targets) for a fraction of a "
            "screenshot's tokens: use it to read content and find elements; its [ref=eN] go to preview_click / preview_type "
            "instead of a CSS selector. preview_click / preview_type / preview_eval try what you built. Preview answers list the "
            "page's failed requests (failed_requests), and a click's answer the requests it started: when a button does "
            "nothing, a 500 there points at the server (server_log). preview_network lists failed and slow requests. "
            "preview_check_routes loads every page of the app and answers with one table (status, error overlay, hydration, "
            "console errors, failed requests): run it after a refactor or a change to shared code before saying it works; "
            "dynamic routes need params / paths with real values.");
    if (m_groups.contains(QLatin1String("debug")))
        text += QStringLiteral(
            "\n- QODE has a debugger for Java and Kotlin, for C, C++ and Rust (GDB or lldb-dap) and for Python (debugpy). To find out why code "
            "misbehaves at run time, debug it instead of adding print statements: debug_breakpoints add at the lines to look at "
            "(the user sees them in the editor), debug_start (a file with a main function, a Kotlin script, a .py file, the Gradle / "
            "Maven / Cargo / Python project, or with program a C / C++ executable you built with -g; it answers at the first stop with the frames "
            "and variables), then debug_state, debug_step and debug_evaluate. debug_stop when done and remove the breakpoints "
            "you added. A JVM program prints in the terminal (terminal_output), a native or Python one in debug_state's output field.");
    if (m_groups.contains(QLatin1String("android")))
        text += QStringLiteral(
            "\n- Android app: QODE builds, installs and runs it. After editing, call android_check (compiles it as the build does; "
            "QODE's own check only runs when a file is saved in its editor, not for files you write). The Kotlin language server "
            "does not know new resources or R: trust android_check there. android_run builds and starts the app on the device in "
            "use (never gradlew installDebug / adb install with Bash) and answers a crash with its trace and the screen, android_launch starts an activity or a deep link with extras, android_screenshot shows its screen, logcat its log "
            "(is:crash for a crash), compose_previews draws a Kotlin file's @Preview functions without a device (pass file: the "
            "files you write are not tracked). android_resources lists, reads and sets strings, colours and other values (set escapes "
            "text and picks the file; missing_translations shows what each language lacks). The qode:android skill has the workflow.");
    return text;
}

} // namespace claudecode
