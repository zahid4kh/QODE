#include "android/AppLaunch.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>

namespace AppLaunch {

namespace {

const QString kView = QStringLiteral("android.intent.action.VIEW");

// One word for the device's sh: as is when it holds nothing the shell reads, else in single quotes.
QString quote(const QString &s)
{
    static const QRegularExpression safe(QStringLiteral("^[A-Za-z0-9_./:@%+=,-]+$"));
    if (!s.isEmpty() && safe.match(s).hasMatch())
        return s;
    QString q = s;
    q.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    return QLatin1Char('\'') + q + QLatin1Char('\'');
}

QString fillAppId(QString s, const QString &appId)
{
    if (!appId.isEmpty())
        s.replace(QLatin1String("${applicationId}"), appId);
    return s;
}

// A pathPattern / pathAdvancedPattern as a path a user can start from: wildcards dropped, escapes undone.
QString patternPath(QString p)
{
    p.replace(QLatin1String(".*"), QString());
    p.replace(QLatin1String(".+"), QString());
    p.remove(QRegularExpression(QStringLiteral(R"re(\[[^\]]*\][*+]?)re")));
    p.replace(QLatin1String("\\\\"), QLatin1String("\\"));
    p.remove(QLatin1Char('\\'));
    return p;
}

} // namespace

QJsonObject Request::toJson() const
{
    QJsonArray ex;
    for (const Extra &e : extras)
        ex.append(QJsonObject{{"key", e.key}, {"type", e.type}, {"value", e.value}});
    QJsonObject o;
    if (!activity.isEmpty())
        o.insert("activity", activity);
    if (!uri.isEmpty())
        o.insert("uri", uri);
    if (!action.isEmpty())
        o.insert("action", action);
    o.insert("onlyApp", onlyApp);
    o.insert("stopFirst", stopFirst);
    if (!ex.isEmpty())
        o.insert("extras", ex);
    return o;
}

Request Request::fromJson(const QJsonObject &o)
{
    Request r;
    r.activity = o.value("activity").toString();
    r.uri = o.value("uri").toString();
    r.action = o.value("action").toString();
    r.onlyApp = o.value("onlyApp").toBool(true);
    r.stopFirst = o.value("stopFirst").toBool();
    for (const QJsonValue &v : o.value("extras").toArray()) {
        const QJsonObject e = v.toObject();
        r.extras << Extra{e.value("key").toString(), e.value("type").toString(), e.value("value").toString()};
    }
    return r;
}

const QStringList &extraTypes()
{
    static const QStringList types{QStringLiteral("string"), QStringLiteral("int"), QStringLiteral("long"), QStringLiteral("float"),
                                   QStringLiteral("boolean")};
    return types;
}

bool parseExtra(const QString &text, Extra *out)
{
    const int eq = text.indexOf(QLatin1Char('='));
    if (eq <= 0)
        return false;
    out->key = text.left(eq).trimmed();
    QString v = text.mid(eq + 1);
    if (out->key.isEmpty())
        return false;
    static const QRegularExpression whole(QStringLiteral("^-?[0-9]+$"));
    static const QRegularExpression decimal(QStringLiteral("^-?[0-9]*\\.[0-9]+$"));
    if (v.size() >= 2 && v.startsWith(QLatin1Char('"')) && v.endsWith(QLatin1Char('"'))) {
        out->type = QStringLiteral("string");
        out->value = v.mid(1, v.size() - 2);
    } else if (v == QLatin1String("true") || v == QLatin1String("false")) {
        out->type = QStringLiteral("boolean");
        out->value = v;
    } else if (whole.match(v).hasMatch()) {
        bool fits = false;
        v.toInt(&fits);
        out->type = fits ? QStringLiteral("int") : QStringLiteral("long");
        out->value = v;
    } else if (decimal.match(v).hasMatch()) {
        out->type = QStringLiteral("float");
        out->value = v;
    } else {
        out->type = QStringLiteral("string");
        out->value = v;
    }
    return true;
}

QString validate(const Request &r)
{
    if (r.activity.isEmpty() && r.uri.trimmed().isEmpty())
        return QStringLiteral("Choose an activity or enter a deep link");
    if (r.activity.isEmpty()) {
        static const QRegularExpression placeholder(QStringLiteral(R"re(\{[^}/]*\})re"));
        const auto m = placeholder.match(r.uri);
        if (m.hasMatch())
            return QStringLiteral("Fill in %1 in the link").arg(m.captured(0));
        if (!r.uri.contains(QLatin1Char(':')))
            return QStringLiteral("The link needs a scheme (myapp://… or https://…)");
        if (r.uri.contains(QLatin1Char('\n')))
            return QStringLiteral("The link is on one line");
    }
    if (!r.activity.isEmpty() && r.appId.isEmpty())
        return QStringLiteral("No application id found: set applicationId or namespace in the app's build file");
    for (const Extra &e : r.extras) {
        if (e.key.trimmed().isEmpty())
            return QStringLiteral("An extra has no name");
        bool ok = true;
        if (e.type == QLatin1String("int"))
            e.value.trimmed().toInt(&ok);
        else if (e.type == QLatin1String("long"))
            e.value.trimmed().toLongLong(&ok);
        else if (e.type == QLatin1String("float"))
            e.value.trimmed().toFloat(&ok);
        else if (e.type == QLatin1String("boolean"))
            ok = QStringList{QStringLiteral("true"), QStringLiteral("false")}.contains(e.value.trimmed().toLower());
        else if (e.type != QLatin1String("string"))
            return QStringLiteral("%1: the type is one of %2").arg(e.key, extraTypes().join(QStringLiteral(", ")));
        if (!ok)
            return QStringLiteral("%1 is not a valid %2: %3").arg(e.key, e.type, e.value);
    }
    return QString();
}

QString shellCommand(const Request &r)
{
    QStringList w{QStringLiteral("am"), QStringLiteral("start"), QStringLiteral("-W")};
    if (r.stopFirst)
        w << QStringLiteral("-S");
    const QString action = !r.action.isEmpty() ? r.action : r.activity.isEmpty() ? kView : QString();
    if (!action.isEmpty())
        w << QStringLiteral("-a") << quote(action);
    if (r.activity.isEmpty()) {
        // As a tap on a link does: VIEW + BROWSABLE (a filter that wants links declares that category).
        if (action == kView)
            w << QStringLiteral("-c") << QStringLiteral("android.intent.category.BROWSABLE");
        w << QStringLiteral("-d") << quote(r.uri.trimmed());
    } else {
        w << QStringLiteral("-n") << quote(r.appId + QLatin1Char('/') + r.activity);
    }
    for (const Extra &e : r.extras) {
        static const QHash<QString, QString> flag{{QStringLiteral("string"), QStringLiteral("--es")},
                                                  {QStringLiteral("int"), QStringLiteral("--ei")},
                                                  {QStringLiteral("long"), QStringLiteral("--el")},
                                                  {QStringLiteral("float"), QStringLiteral("--ef")},
                                                  {QStringLiteral("boolean"), QStringLiteral("--ez")}};
        const QString value = e.type == QLatin1String("string") ? e.value : e.value.trimmed().toLower();
        w << flag.value(e.type, QStringLiteral("--es")) << quote(e.key.trimmed()) << quote(value);
    }
    if (r.activity.isEmpty() && r.onlyApp && !r.appId.isEmpty())
        w << quote(r.appId); // the package: the intent goes to this app only
    return w.join(QLatin1Char(' '));
}

Outcome parse(int exitCode, const QString &output)
{
    Outcome o;
    const QStringList lines = output.split(QLatin1Char('\n'));
    QString error, warning;
    bool statusOk = false;
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("Status: ")))
            statusOk = line.mid(8) == QLatin1String("ok");
        else if (line.startsWith(QLatin1String("Activity: ")))
            o.activity = line.mid(10);
        else if (line.startsWith(QLatin1String("TotalTime: ")))
            o.totalMs = line.mid(11).toInt();
        else if (line.startsWith(QLatin1String("Error: ")) && error.isEmpty())
            error = line.mid(7);
        else if (line.startsWith(QLatin1String("Warning: ")) && warning.isEmpty())
            warning = line.mid(9);
        else if (line.contains(QLatin1String("SecurityException")) && error.isEmpty())
            error = line.section(QLatin1String("SecurityException: "), 1);
    }
    if (!error.isEmpty() || (!statusOk && o.activity.isEmpty())) {
        if (error.contains(QLatin1String("not exported")))
            error = QStringLiteral("Android refused: the activity is not exported, so only the app itself can start it");
        else if (error.contains(QLatin1String("does not exist")))
            error = QStringLiteral("%1 (is this build of the app installed? Run it once)").arg(error);
        else if (error.contains(QLatin1String("unable to resolve Intent")))
            error = QStringLiteral("No activity of the app accepts this link (check the intent filter's scheme, host and path, "
                                   "and that the installed build has it)");
        o.message = !error.isEmpty() ? error : exitCode != 0 ? output.trimmed().section(QLatin1Char('\n'), -1) : QStringLiteral("am start gave no answer");
        return o;
    }
    o.ok = true;
    if (!warning.isEmpty()) {
        // "Activity not started, its current task has been brought to the front" / "intent has been delivered to currently
        // running top-most instance": the app was already there, nothing new started.
        o.totalMs = -1;
        o.message = QStringLiteral("Android started nothing new: %1 (%2). Stop the app first for a fresh start.")
                        .arg(warning.section(QLatin1String(", "), 1).trimmed().isEmpty() ? warning : warning.section(QLatin1String(", "), 1).trimmed(),
                             o.activity.isEmpty() ? QStringLiteral("the app") : o.activity);
        return o;
    }
    QString started = o.activity.isEmpty() ? QStringLiteral("Started") : QStringLiteral("Started %1").arg(o.activity);
    if (o.totalMs >= 0)
        started += QStringLiteral(" in %1 ms").arg(o.totalMs);
    o.message = started;
    return o;
}

QStringList exampleUris(const AndroidProject::Activity &a, const QString &appId, int max)
{
    QStringList out;
    for (const AndroidProject::IntentFilter &f : a.filters) {
        if (!f.actions.contains(kView))
            continue;
        // Android combines a filter's <data> parts: every scheme with every host with every path.
        QStringList schemes, hosts, paths;
        for (const AndroidProject::IntentData &d : f.data) {
            auto add = [](QStringList &list, const QString &v) {
                if (!v.isEmpty() && !list.contains(v))
                    list << v;
            };
            add(schemes, fillAppId(d.scheme, appId));
            QString host = fillAppId(d.host, appId);
            if (host.startsWith(QLatin1String("*.")))
                host = host.mid(2);
            if (host == QLatin1String("*"))
                host.clear();
            if (!host.isEmpty() && !d.port.isEmpty())
                host += QLatin1Char(':') + d.port;
            add(hosts, host);
            add(paths, fillAppId(d.path, appId));
            add(paths, fillAppId(d.pathPrefix, appId));
            if (!d.pathPattern.isEmpty())
                add(paths, patternPath(fillAppId(d.pathPattern, appId)));
        }
        if (hosts.isEmpty())
            hosts << QString();
        if (paths.isEmpty())
            paths << QString();
        for (const QString &s : std::as_const(schemes))
            for (const QString &h : std::as_const(hosts))
                for (QString p : std::as_const(paths)) {
                    if (!p.isEmpty() && !p.startsWith(QLatin1Char('/')))
                        p.prepend(QLatin1Char('/'));
                    const QString uri = h.isEmpty() && p.isEmpty() ? s + QStringLiteral("://") : s + QStringLiteral("://") + h + p;
                    if (!out.contains(uri))
                        out << uri;
                    if (out.size() >= max)
                        return out;
                }
    }
    return out;
}

QStringList navDeepLinks(const AndroidProject::Module &m, const QString &appId)
{
    QStringList out;
    auto add = [&](QString uri) {
        uri = fillAppId(uri.trimmed(), appId);
        if (uri.isEmpty() || uri.contains(QLatin1Char('$')))
            return; // a Kotlin string template: not known before the app runs
        if (!uri.contains(QLatin1String("://")))
            uri.prepend(QLatin1String("https://")); // a nav graph's "www.example.com/x" means http and https
        if (!out.contains(uri))
            out << uri;
    };
    static const QRegularExpression xmlLink(QStringLiteral(R"re(<deepLink\b[^>]*?\buri\s*=\s*"([^"]+)")re"));
    static const QRegularExpression ktLink(QStringLiteral(
        R"re(\buriPattern\s*=\s*"([^"]+)"|navDeepLink\s*<[^>]+>\s*\(\s*(?:basePath\s*=\s*)?"([^"]+)"|\bdeepLink\s*\(\s*"([^"]+)"\s*\))re"));
    const QString src = m.dir + QStringLiteral("/src");
    QDirIterator it(src, {QStringLiteral("*.xml"), QStringLiteral("*.kt"), QStringLiteral("*.java")}, QDir::Files, QDirIterator::Subdirectories);
    int files = 0;
    while (it.hasNext() && files < 4000 && out.size() < 40) {
        const QString path = it.next();
        const QString rel = path.mid(src.size());
        if (rel.startsWith(QLatin1String("/test")) || rel.startsWith(QLatin1String("/androidTest")))
            continue;
        const bool xml = path.endsWith(QLatin1String(".xml"));
        if (xml && !rel.contains(QLatin1String("/res/navigation")))
            continue;
        if (it.fileInfo().size() > 1024 * 1024)
            continue;
        ++files;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QString text = QString::fromUtf8(f.readAll());
        if (xml ? !text.contains(QLatin1String("deepLink")) : !text.contains(QLatin1String("eepLink")) && !text.contains(QLatin1String("uriPattern")))
            continue;
        auto matches = (xml ? xmlLink : ktLink).globalMatch(text);
        while (matches.hasNext()) {
            const auto mt = matches.next();
            for (int i = 1; i <= mt.lastCapturedIndex(); ++i)
                if (!mt.captured(i).isEmpty())
                    add(mt.captured(i));
        }
    }
    return out;
}

QString shortName(const QString &activity, const QString &ns)
{
    if (!ns.isEmpty() && activity.startsWith(ns + QLatin1Char('.')))
        return activity.mid(ns.size());
    return activity;
}

} // namespace AppLaunch
