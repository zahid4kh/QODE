#include "McpConfig.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

namespace mcp {

namespace {
QString globalFile()
{
    return AppPaths::config(QStringLiteral("mcp.json"));
}

QString projectFile(const QString &dataDir)
{
    return dataDir.isEmpty() ? QString() : dataDir + QStringLiteral("/mcp.json");
}

QJsonObject readObject(const QString &path)
{
    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

QJsonObject serversOf(const QJsonObject &doc)
{
    return doc.value(QStringLiteral("mcpServers")).toObject();
}

bool writeServers(const QString &path, const QVector<ServerConfig> &servers, QString *error, const QJsonObject &keep = {})
{
    QJsonObject map = keep;
    for (const ServerConfig &s : servers)
        map.insert(s.name, s.toJson());
    if (map.isEmpty() && !QFileInfo::exists(path))
        return true;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        *error = QObject::tr("Cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    f.write(QJsonDocument(QJsonObject{{QStringLiteral("mcpServers"), map}}).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        *error = QObject::tr("Cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    Platform::makeOwnerOnly(path);
    return true;
}

QString home(const QString &path)
{
    const QString h = QDir::homePath();
    return path.startsWith(h + QLatin1Char('/')) ? QStringLiteral("~") + path.mid(h.size()) : path;
}

QString typeOf(const QJsonObject &o)
{
    const QString t = o.value(QStringLiteral("type")).toString();
    if (!t.isEmpty())
        return normalType(t);
    return o.contains(QStringLiteral("url")) || o.contains(QStringLiteral("serverUrl")) ? QStringLiteral("http") : QStringLiteral("stdio");
}

QMap<QString, QString> stringMap(const QJsonValue &v)
{
    QMap<QString, QString> out;
    const QJsonObject o = v.toObject();
    for (auto it = o.begin(); it != o.end(); ++it)
        out.insert(it.key(), it.value().toString());
    return out;
}

QJsonObject jsonMap(const QMap<QString, QString> &map)
{
    QJsonObject o;
    for (auto it = map.cbegin(); it != map.cend(); ++it)
        o.insert(it.key(), it.value());
    return o;
}

bool isServer(const QJsonObject &o)
{
    return o.contains(QStringLiteral("command")) || o.contains(QStringLiteral("url")) || o.contains(QStringLiteral("serverUrl"));
}
} // namespace

QString normalType(const QString &type)
{
    const QString t = type.trimmed().toLower();
    if (t == QLatin1String("http") || t == QLatin1String("streamable-http") || t == QLatin1String("streamablehttp")
        || t == QLatin1String("streamable_http"))
        return QStringLiteral("http");
    return t.isEmpty() ? QStringLiteral("stdio") : t;
}

bool supportedType(const QString &type)
{
    return type == QLatin1String("stdio") || type == QLatin1String("http") || type == QLatin1String("sse");
}

QJsonObject ServerConfig::toJson() const
{
    QJsonObject o;
    if (remote()) {
        o.insert(QStringLiteral("type"), type);
        o.insert(QStringLiteral("url"), url);
        if (!headers.isEmpty())
            o.insert(QStringLiteral("headers"), jsonMap(headers));
        if (!enabled)
            o.insert(QStringLiteral("disabled"), true);
        if (trusted)
            o.insert(QStringLiteral("trusted"), true);
        return o;
    }
    o.insert(QStringLiteral("command"), command);
    if (!args.isEmpty())
        o.insert(QStringLiteral("args"), QJsonArray::fromStringList(args));
    if (!env.isEmpty())
        o.insert(QStringLiteral("env"), jsonMap(env));
    if (!cwd.isEmpty())
        o.insert(QStringLiteral("cwd"), cwd);
    if (!enabled)
        o.insert(QStringLiteral("disabled"), true);
    if (trusted)
        o.insert(QStringLiteral("trusted"), true);
    return o;
}

ServerConfig ServerConfig::fromJson(const QString &name, const QJsonObject &o)
{
    ServerConfig s;
    s.name = name;
    s.type = typeOf(o);
    s.command = o.value(QStringLiteral("command")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("args")).toArray())
        s.args << v.toString();
    s.env = stringMap(o.value(QStringLiteral("env")));
    s.cwd = o.value(QStringLiteral("cwd")).toString();
    s.url = o.value(QStringLiteral("url")).toString(o.value(QStringLiteral("serverUrl")).toString()); // serverUrl: Windsurf's name
    s.headers = stringMap(o.value(QStringLiteral("headers")));
    s.enabled = !o.value(QStringLiteral("disabled")).toBool();
    s.trusted = o.value(QStringLiteral("trusted")).toBool();
    return s;
}

bool ServerConfig::sameLaunch(const ServerConfig &o) const
{
    if (type != o.type)
        return false;
    if (remote())
        return url == o.url && headers == o.headers;
    return command == o.command && args == o.args && env == o.env && cwd == o.cwd;
}

QString ServerConfig::commandLine() const
{
    return remote() ? url : joinArgs(QStringList{command} + args);
}

QString joinArgs(const QStringList &args)
{
    QStringList parts;
    for (const QString &a : args) {
        if (a.isEmpty() || a.contains(QRegularExpression(QStringLiteral("[\\s\"']")))) {
            QString q = a;
            q.replace(QLatin1Char('"'), QStringLiteral("\"\"\""));
            parts << QLatin1Char('"') + q + QLatin1Char('"');
        } else {
            parts << a;
        }
    }
    return parts.join(QLatin1Char(' '));
}

QVector<ServerConfig> load(const QString &projectDataDir)
{
    QVector<ServerConfig> out;
    QStringList projectNames;
    const QJsonObject project = serversOf(readObject(projectFile(projectDataDir)));
    for (auto it = project.begin(); it != project.end(); ++it)
        projectNames << it.key();
    const QJsonObject global = serversOf(readObject(globalFile()));
    for (auto it = global.begin(); it != global.end(); ++it) {
        if (projectNames.contains(it.key()))
            continue;
        ServerConfig s = ServerConfig::fromJson(it.key(), it.value().toObject());
        s.global = true;
        out << s;
    }
    for (auto it = project.begin(); it != project.end(); ++it)
        out << ServerConfig::fromJson(it.key(), it.value().toObject());
    return out;
}

bool save(const QVector<ServerConfig> &servers, const QString &projectDataDir, QString *error)
{
    QVector<ServerConfig> global, project;
    for (const ServerConfig &s : servers)
        (s.global || projectDataDir.isEmpty() ? global : project) << s;
    // A global server hidden by a project server of the same name was not in the list: it stays.
    QJsonObject hidden;
    const QJsonObject old = serversOf(readObject(globalFile()));
    for (const ServerConfig &s : std::as_const(project))
        if (old.contains(s.name) && std::none_of(global.cbegin(), global.cend(), [&s](const ServerConfig &g) { return g.name == s.name; }))
            hidden.insert(s.name, old.value(s.name));
    if (!writeServers(globalFile(), global, error, hidden))
        return false;
    return projectDataDir.isEmpty() || writeServers(projectFile(projectDataDir), project, error);
}

QVector<Found> claudeCodeServers(const QString &projectRoot)
{
    QVector<Found> out;
    auto add = [&out](const QJsonObject &map, const QString &where) {
        for (auto it = map.begin(); it != map.end(); ++it) {
            const QJsonObject o = it.value().toObject();
            Found f;
            f.config = ServerConfig::fromJson(it.key(), o);
            f.config.enabled = true;
            f.where = where;
            f.type = typeOf(o);
            out << f;
        }
    };
    const QJsonObject claude = readObject(QDir::homePath() + QStringLiteral("/.claude.json"));
    add(serversOf(claude), QObject::tr("user settings"));
    if (!projectRoot.isEmpty())
        add(serversOf(readObject(projectRoot + QStringLiteral("/.mcp.json"))), QObject::tr("this project's .mcp.json"));
    const QJsonObject projects = claude.value(QStringLiteral("projects")).toObject();
    // The open project first, then the others (a server set up for another folder works here too).
    QStringList roots = projects.keys();
    if (roots.removeOne(projectRoot))
        roots.prepend(projectRoot);
    for (const QString &root : std::as_const(roots))
        add(serversOf(projects.value(root).toObject()),
            root == projectRoot ? QObject::tr("this project") : QObject::tr("project %1").arg(home(root)));
    return out;
}

QVector<ServerConfig> parseSnippet(const QString &text, QString *error)
{
    // READMEs often show the snippet with a trailing comma or wrapped in a bare "mcpServers": {...} member.
    QString t = text.trimmed();
    while (t.endsWith(QLatin1Char(',')))
        t.chop(1);
    if (t.startsWith(QLatin1Char('"')))
        t = QLatin1Char('{') + t + QLatin1Char('}');
    t.remove(QRegularExpression(QStringLiteral(",\\s*(?=[}\\]])")));
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(t.toUtf8(), &pe);
    if (!doc.isObject()) {
        *error = QObject::tr("This is not valid JSON: %1.").arg(pe.errorString());
        return {};
    }
    QJsonObject root = doc.object();
    for (const char *key : {"mcpServers", "servers", "mcp"}) // Claude / Cursor, VS Code, and "mcp": {"servers": ...}
        if (root.value(QLatin1String(key)).isObject()) {
            root = root.value(QLatin1String(key)).toObject();
            if (root.value(QStringLiteral("servers")).isObject())
                root = root.value(QStringLiteral("servers")).toObject();
            break;
        }
    QVector<ServerConfig> out;
    auto take = [&out, error](const QString &name, const QJsonObject &o) {
        ServerConfig s = ServerConfig::fromJson(name, o);
        if (supportedType(s.type))
            out << s;
        else
            *error = QObject::tr("“%1” is a “%2” server, which QODE cannot use.").arg(name, s.type);
    };
    if (isServer(root)) {
        take(QString(), root);
    } else {
        for (auto it = root.begin(); it != root.end(); ++it)
            if (isServer(it.value().toObject()))
                take(it.key(), it.value().toObject());
    }
    if (out.isEmpty() && error->isEmpty())
        *error = QObject::tr("No server with a \"command\" or a \"url\" was found in the text.");
    return out;
}

bool validName(const QString &name)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]{1,40}$"));
    return re.match(name).hasMatch();
}

QString expand(const QString &text, const QProcessEnvironment &env)
{
    static const QRegularExpression re(QStringLiteral("\\$\\{([A-Za-z_][A-Za-z0-9_]*)(?::-([^}]*))?\\}"));
    QString out;
    qsizetype last = 0;
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += text.mid(last, m.capturedStart() - last);
        const QString value = env.value(m.captured(1));
        out += value.isEmpty() ? m.captured(2) : value;
        last = m.capturedEnd();
    }
    return out + text.mid(last);
}

QProcessEnvironment environment(const ServerConfig &config)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QStringList path = env.value(QStringLiteral("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts);
    const QString h = QDir::homePath();
    QStringList extra{h + QStringLiteral("/.local/bin"), h + QStringLiteral("/.cargo/bin"), h + QStringLiteral("/.bun/bin"),
                      h + QStringLiteral("/.deno/bin"), h + QStringLiteral("/.npm-global/bin"), QStringLiteral("/usr/local/bin")};
    extra << Platform::extraBinDirs();
    for (const QString &d : std::as_const(extra)) {
        const QString dir = QDir::toNativeSeparators(d); // as PATH spells it on Windows
        if (!path.contains(dir) && QFileInfo(dir).isDir())
            path << dir;
    }
    env.insert(QStringLiteral("PATH"), path.join(QDir::listSeparator()));
    const QProcessEnvironment base = env;
    for (auto it = config.env.cbegin(); it != config.env.cend(); ++it)
        env.insert(it.key(), expand(it.value(), base));
    return env;
}

} // namespace mcp
