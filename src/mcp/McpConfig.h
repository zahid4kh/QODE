#pragma once

#include <QJsonObject>
#include <QMap>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVector>

// MCP servers for the QODE chat: programs that speak the Model Context Protocol over stdin / stdout, or servers reached
// over HTTP, that give the agent more tools (Blender, databases, browsers, issue trackers, ...). This file is where they
// are configured: QODE's own lists (all projects in ~/.config/QODE-AGENTIC/mcp.json, one project in its data folder, both
// mode 0600 because `env` and `headers` often hold tokens) and what can be imported from Claude Code's configuration.
// Nothing is written inside the project.
namespace mcp {

struct ServerConfig {
    QString name;
    bool global = false;          // every project, or only the open one
    QString type = QStringLiteral("stdio"); // stdio (a program QODE starts) | http (Streamable HTTP) | sse (the older HTTP + SSE)
    QString command;              // stdio: a program on PATH or a full path ("uvx", "npx", "/opt/x/server")
    QStringList args;
    QMap<QString, QString> env;   // stdio: added to the environment; never shown to the model
    QString cwd;                  // stdio: "" = the project folder
    QString url;                  // http / sse: the endpoint ("https://mcp.example.com/mcp")
    QMap<QString, QString> headers; // http / sse: sent with every request ("Authorization": "Bearer ${TOKEN}"); never shown or logged
    bool enabled = true;
    bool trusted = false;         // its tools run without asking first (tools marked read-only never ask)

    bool remote() const { return type != QLatin1String("stdio"); }

    // Claude Code's shapes ({command, args, env, cwd} or {type, url, headers}) plus QODE's `disabled` / `trusted`.
    QJsonObject toJson() const;
    static ServerConfig fromJson(const QString &name, const QJsonObject &o);
    bool sameLaunch(const ServerConfig &o) const; // what a change needs a restart for (type, command line, env, URL, headers)
    QString commandLine() const;  // "uvx blender-mcp", quoted where needed; the URL for a remote server
};

// A server found in Claude Code's configuration.
struct Found {
    ServerConfig config;
    QString where;  // "user settings", "project ~/game", "this project's .mcp.json"
    QString type;   // stdio | http | sse (or a type QODE cannot use)
};

// QODE's servers: the global ones, then the project's (a project server hides a global one with the same name).
QVector<ServerConfig> load(const QString &projectDataDir);
bool save(const QVector<ServerConfig> &servers, const QString &projectDataDir, QString *error);

// Servers in ~/.claude.json (user scope, and the local scope of every project there) and in the open project's .mcp.json.
QVector<Found> claudeCodeServers(const QString &projectRoot);

// A pasted snippet as READMEs show it: {"mcpServers": {...}}, {"name": {"command" | "url": ...}} or one {"command" | "url": ...}.
QVector<ServerConfig> parseSnippet(const QString &text, QString *error);

// Arguments as one line that QProcess::splitCommand reads back: quoted where needed, a quote inside as """.
QString joinArgs(const QStringList &args);

// Letters, digits, '-' and '_': the name becomes part of the tool names the model sees.
bool validName(const QString &name);

// The environment a server starts with: QODE's own, a PATH that also has the usual per-user tool folders (a desktop
// launch often lacks ~/.local/bin, where uvx lives), then the configured variables with ${VAR} / ${VAR:-default} expanded.
QProcessEnvironment environment(const ServerConfig &config);
QString expand(const QString &text, const QProcessEnvironment &env);

// "http" / "streamable-http" / "streamableHttp" -> "http"; "sse" stays; anything else is returned as it is (not usable).
QString normalType(const QString &type);
bool supportedType(const QString &type);

} // namespace mcp
