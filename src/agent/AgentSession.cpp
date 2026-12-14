#include "AgentSession.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>

namespace agent {

namespace {
QString kindName(Block::Kind k)
{
    return k == Block::Thought ? QStringLiteral("thought") : k == Block::Tool ? QStringLiteral("tool") : QStringLiteral("text");
}
}

QJsonObject Block::toJson() const
{
    QJsonObject o{{QStringLiteral("kind"), kindName(kind)}, {QStringLiteral("text"), text}};
    if (kind == Tool) {
        o.insert(QStringLiteral("name"), name);
        o.insert(QStringLiteral("ok"), ok);
        o.insert(QStringLiteral("summary"), summary);
        if (hasChange)
            o.insert(QStringLiteral("change"), change.toJson());
        if (!trace.isEmpty())
            o.insert(QStringLiteral("trace"), trace);
    }
    return o;
}

Block Block::fromJson(const QJsonObject &o)
{
    Block b;
    const QString k = o.value(QStringLiteral("kind")).toString();
    b.kind = k == QLatin1String("thought") ? Thought : k == QLatin1String("tool") ? Tool : Text;
    b.text = o.value(QStringLiteral("text")).toString();
    if (b.kind == Tool) {
        b.name = o.value(QStringLiteral("name")).toString();
        b.done = true; // a saved tool call is over, even if the run was cut short
        b.ok = o.value(QStringLiteral("ok")).toBool();
        b.summary = o.value(QStringLiteral("summary")).toString();
        b.trace = o.value(QStringLiteral("trace")).toString();
        if (o.contains(QStringLiteral("change"))) {
            b.hasChange = true;
            b.change = AiChange::fromJson(o.value(QStringLiteral("change")).toObject());
        }
    }
    return b;
}

QString Message::answer() const
{
    QStringList parts;
    for (const Block &b : blocks)
        if (b.kind == Block::Text && !b.text.trimmed().isEmpty())
            parts << b.text.trimmed();
    return parts.join(QStringLiteral("\n\n"));
}

QString Message::actions() const
{
    QStringList edited, other;
    for (const Block &b : blocks) {
        if (b.kind != Block::Tool || !b.ok)
            continue;
        if (b.hasChange) {
            if (!edited.contains(b.change.path))
                edited << b.change.path;
        } else if (b.name == QLatin1String("run_command") || b.name == QLatin1String("delete_path") || b.name == QLatin1String("move_path")
                   || b.name == QLatin1String("copy_path") || b.name == QLatin1String("create_directory")) {
            other << b.text;
        } else if (b.name == QLatin1String("set_theme") || b.name == QLatin1String("show_panel") || b.name == QLatin1String("open_file")
                   || b.name == QLatin1String("set_option") || b.name == QLatin1String("editor_command")
                   || b.name == QLatin1String("install_language_server")) {
            // IDE calls often end the turn with no answer; without this the turn vanishes from the history and the
            // next request looks like it still has to be done
            other << (b.summary.isEmpty() ? b.text : QStringLiteral("%1 — %2").arg(b.text, b.summary));
        }
    }
    QStringList out;
    if (!edited.isEmpty())
        out << QStringLiteral("changed files: %1").arg(edited.join(QStringLiteral(", ")));
    if (!other.isEmpty())
        out << QStringLiteral("also: %1").arg(other.mid(0, 12).join(QStringLiteral("; ")));
    return out.join(QStringLiteral("; "));
}

QString Message::buildDigest(int maxChars) const
{
    QStringList lines;
    int size = 0, left = 0;
    for (const Block &b : blocks) {
        if (b.kind != Block::Tool || b.trace.isEmpty())
            continue;
        if (size + b.trace.size() + 1 > maxChars) {
            ++left;
            continue;
        }
        lines << b.trace;
        size += int(b.trace.size()) + 1;
    }
    if (left > 0)
        lines << QStringLiteral("(%1 more calls not listed)").arg(left);
    return lines.join(QLatin1Char('\n'));
}

QJsonObject RequestStats::toJson() const
{
    QJsonObject o{{QStringLiteral("prompt"), prompt}, {QStringLiteral("cached"), cached}, {QStringLiteral("output"), output},
                  {QStringLiteral("thinking"), thinking}, {QStringLiteral("ms"), ms}, {QStringLiteral("firstMs"), firstMs},
                  {QStringLiteral("thinkMs"), thinkMs}};
    if (cacheWrite)
        o.insert(QStringLiteral("cacheWrite"), cacheWrite);
    if (!exact)
        o.insert(QStringLiteral("estimated"), true);
    if (stopped)
        o.insert(QStringLiteral("stopped"), true);
    if (!model.isEmpty())
        o.insert(QStringLiteral("model"), model);
    return o;
}

RequestStats RequestStats::fromJson(const QJsonObject &o)
{
    RequestStats r;
    r.prompt = o.value(QStringLiteral("prompt")).toInt();
    r.cached = o.value(QStringLiteral("cached")).toInt();
    r.cacheWrite = o.value(QStringLiteral("cacheWrite")).toInt();
    r.output = o.value(QStringLiteral("output")).toInt();
    r.thinking = o.value(QStringLiteral("thinking")).toInt();
    r.ms = o.value(QStringLiteral("ms")).toInteger();
    r.firstMs = o.value(QStringLiteral("firstMs")).toInteger(-1);
    r.thinkMs = o.value(QStringLiteral("thinkMs")).toInteger();
    r.exact = !o.value(QStringLiteral("estimated")).toBool();
    r.stopped = o.value(QStringLiteral("stopped")).toBool();
    r.model = o.value(QStringLiteral("model")).toString();
    r.done = true;
    return r;
}

QString formatElapsed(qint64 ms)
{
    const qint64 s = qMax<qint64>(0, ms) / 1000;
    if (s < 60)
        return QStringLiteral("%1s").arg(s);
    if (s < 3600)
        return QStringLiteral("%1m %2s").arg(s / 60).arg(s % 60);
    return QStringLiteral("%1h %2m").arg(s / 3600).arg((s % 3600) / 60, 2, 10, QLatin1Char('0'));
}

QJsonObject Message::toJson() const
{
    QJsonObject o{{QStringLiteral("role"), role}, {QStringLiteral("text"), text}, {QStringLiteral("time"), time.toString(Qt::ISODate)}};
    if (!files.isEmpty())
        o.insert(QStringLiteral("files"), QJsonArray::fromStringList(files));
    if (!quote.isEmpty())
        o.insert(QStringLiteral("quote"), quote);
    if (!images.isEmpty())
        o.insert(QStringLiteral("images"), images);
    if (!blocks.isEmpty()) {
        QJsonArray a;
        for (const Block &b : blocks)
            a.append(b.toJson());
        o.insert(QStringLiteral("blocks"), a);
    }
    if (!model.isEmpty())
        o.insert(QStringLiteral("model"), model);
    if (!sent.isEmpty())
        o.insert(QStringLiteral("sent"), sent);
    if (turn >= 0)
        o.insert(QStringLiteral("turn"), turn);
    if (!mode.isEmpty())
        o.insert(QStringLiteral("mode"), mode);
    if (!plan.isEmpty()) {
        QJsonArray steps;
        for (const PlanStep &st : plan)
            steps.append(QJsonObject{{QStringLiteral("text"), st.text}, {QStringLiteral("done"), st.done}});
        o.insert(QStringLiteral("plan"), steps);
    }
    if (requests > 0)
        o.insert(QStringLiteral("usage"), QJsonObject{{QStringLiteral("requests"), requests}, {QStringLiteral("prompt"), promptTokens},
                                                      {QStringLiteral("cached"), cachedTokens}, {QStringLiteral("output"), outputTokens},
                                                      {QStringLiteral("context"), contextTokens}});
    if (!requestLog.isEmpty()) {
        QJsonArray a;
        for (const RequestStats &r : requestLog)
            a.append(r.toJson());
        o.insert(QStringLiteral("requestLog"), a);
    }
    if (ms > 0)
        o.insert(QStringLiteral("ms"), ms);
    if (!digest.isEmpty())
        o.insert(QStringLiteral("digest"), digest);
    return o;
}

Message Message::fromJson(const QJsonObject &o)
{
    Message m;
    m.role = o.value(QStringLiteral("role")).toString();
    m.text = o.value(QStringLiteral("text")).toString();
    m.time = QDateTime::fromString(o.value(QStringLiteral("time")).toString(), Qt::ISODate);
    m.model = o.value(QStringLiteral("model")).toString();
    m.sent = o.value(QStringLiteral("sent")).toString();
    m.quote = o.value(QStringLiteral("quote")).toString();
    m.images = o.value(QStringLiteral("images")).toArray();
    m.turn = o.value(QStringLiteral("turn")).toInt(-1);
    m.mode = o.value(QStringLiteral("mode")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("plan")).toArray())
        m.plan.append({v.toObject().value(QStringLiteral("text")).toString(), v.toObject().value(QStringLiteral("done")).toBool()});
    const QJsonObject u = o.value(QStringLiteral("usage")).toObject();
    m.requests = u.value(QStringLiteral("requests")).toInt();
    m.promptTokens = u.value(QStringLiteral("prompt")).toInt();
    m.cachedTokens = u.value(QStringLiteral("cached")).toInt();
    m.outputTokens = u.value(QStringLiteral("output")).toInt();
    m.contextTokens = u.value(QStringLiteral("context")).toInt();
    for (const QJsonValue &v : o.value(QStringLiteral("requestLog")).toArray())
        m.requestLog.append(RequestStats::fromJson(v.toObject()));
    m.ms = o.value(QStringLiteral("ms")).toInteger();
    m.digest = o.value(QStringLiteral("digest")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("files")).toArray())
        m.files << v.toString();
    for (const QJsonValue &v : o.value(QStringLiteral("blocks")).toArray())
        m.blocks.append(Block::fromJson(v.toObject()));
    return m;
}

QJsonArray userParts(const QString &text, const QJsonArray &images)
{
    QJsonArray parts;
    for (const QJsonValue &img : images)
        parts.append(QJsonObject{{QStringLiteral("inlineData"), img}});
    if (!text.isEmpty() || parts.isEmpty())
        parts.append(QJsonObject{{QStringLiteral("text"), text}});
    return parts;
}

Session Session::create(const QString &model)
{
    Session s;
    s.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8) + QLatin1Char('-') + QString::number(QDateTime::currentSecsSinceEpoch(), 36);
    s.model = model;
    s.created = s.updated = QDateTime::currentDateTime();
    return s;
}

QJsonArray Session::history() const
{
    struct Turn {
        QString role, text;
        QJsonArray images;
    };
    QVector<Turn> turns;
    auto add = [&turns](const QString &role, const QString &text, const QJsonArray &images = {}) {
        if (text.trimmed().isEmpty() && images.isEmpty())
            return;
        if (!turns.isEmpty() && turns.last().role == role) { // the API wants the roles to alternate
            Turn &last = turns.last();
            last.text += (last.text.isEmpty() || text.isEmpty() ? QString() : QStringLiteral("\n\n")) + text;
            for (const QJsonValue &img : images)
                last.images.append(img);
        } else {
            turns.append({role, text, images});
        }
    };
    int from = 0;
    for (int i = messages.size() - 1; i >= 0; --i)
        if (messages.at(i).role == QLatin1String("summary")) {
            from = i;
            break;
        }
    for (int i = from; i < messages.size(); ++i) {
        const Message &m = messages.at(i);
        if (m.role == QLatin1String("summary")) {
            add(QStringLiteral("user"), QStringLiteral("[Summary of the earlier conversation, which was compacted]\n\n%1").arg(m.text));
            add(QStringLiteral("model"), QStringLiteral("Understood. I will continue from this summary."));
        } else if (m.role == QLatin1String("user")) {
            add(QStringLiteral("user"), m.sent.isEmpty() ? m.text : m.sent, m.images);
        } else if (m.role == QLatin1String("assistant")) {
            QString text = m.answer();
            if (!m.digest.isEmpty()) {
                text += QStringLiteral("\n\n[What I did in this turn: my tool calls and what they showed]\n%1").arg(m.digest);
            } else {
                const QString acts = m.actions();
                if (!acts.isEmpty())
                    text += QStringLiteral("\n\n(%1)").arg(acts);
            }
            add(QStringLiteral("model"), text);
        }
    }
    while (!turns.isEmpty() && turns.first().role != QLatin1String("user"))
        turns.removeFirst();
    QJsonArray out;
    for (const Turn &t : turns)
        out.append(QJsonObject{{QStringLiteral("role"), t.role}, {QStringLiteral("parts"), userParts(t.text, t.images)}});
    return out;
}

int Session::digestSize() const
{
    int size = 0;
    for (int i = messages.size() - 1; i >= 0; --i) {
        const Message &m = messages.at(i);
        if (m.role == QLatin1String("summary"))
            break;
        size += int(m.digest.size());
    }
    return size;
}

QJsonObject Session::toJson() const
{
    QJsonArray msgs;
    for (const Message &m : messages)
        msgs.append(m.toJson());
    return {{QStringLiteral("version"), 1},
            {QStringLiteral("kind"), QStringLiteral("agent")},
            {QStringLiteral("id"), id},
            {QStringLiteral("title"), title},
            {QStringLiteral("model"), model},
            {QStringLiteral("created"), created.toString(Qt::ISODate)},
            {QStringLiteral("updated"), updated.toString(Qt::ISODate)},
            {QStringLiteral("messages"), msgs},
            {QStringLiteral("toolGroups"), QJsonArray::fromStringList(toolGroups)},
            {QStringLiteral("mode"), mode}};
}

Session Session::fromJson(const QJsonObject &o)
{
    Session s;
    s.id = o.value(QStringLiteral("id")).toString();
    s.title = o.value(QStringLiteral("title")).toString();
    s.model = o.value(QStringLiteral("model")).toString();
    s.created = QDateTime::fromString(o.value(QStringLiteral("created")).toString(), Qt::ISODate);
    s.updated = QDateTime::fromString(o.value(QStringLiteral("updated")).toString(), Qt::ISODate);
    for (const QJsonValue &v : o.value(QStringLiteral("messages")).toArray())
        s.messages.append(Message::fromJson(v.toObject()));
    for (const QJsonValue &v : o.value(QStringLiteral("toolGroups")).toArray()) // "jvm_debug" was the debugger's group before it debugged native code
        s.toolGroups.append(v.toString() == QLatin1String("jvm_debug") ? QStringLiteral("debug") : v.toString());
    s.mode = o.value(QStringLiteral("mode")).toString();
    return s;
}

QString Store::folder() const
{
    return m_dir + QStringLiteral("/agent-chats");
}

QString Store::pathOf(const QString &id) const
{
    QString safe = id;
    safe.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")));
    return folder() + QLatin1Char('/') + safe + QStringLiteral(".json");
}

QVector<Store::Info> Store::list() const
{
    QVector<Info> out;
    if (!valid())
        return out;
    const QDir dir(folder());
    for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        QFile f(dir.filePath(name));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (o.isEmpty())
            continue;
        out.append({o.value(QStringLiteral("id")).toString(), o.value(QStringLiteral("title")).toString(),
                    QDateTime::fromString(o.value(QStringLiteral("updated")).toString(), Qt::ISODate)});
    }
    std::sort(out.begin(), out.end(), [](const Info &a, const Info &b) { return a.updated > b.updated; });
    return out;
}

bool Store::load(const QString &id, Session *out) const
{
    QFile f(pathOf(id));
    if (!valid() || !f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.isEmpty())
        return false;
    *out = Session::fromJson(o);
    return !out->id.isEmpty();
}

bool Store::save(const Session &session) const
{
    if (!valid())
        return false;
    QDir().mkpath(folder());
    QSaveFile f(pathOf(session.id));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(session.toJson()).toJson(QJsonDocument::Indented));
    return f.commit();
}

QString Store::journalPath(const QString &id) const
{
    QString safe = id;
    safe.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")));
    return folder() + QLatin1Char('/') + safe + QStringLiteral(".journal");
}

bool Store::remove(const QString &id) const
{
    QFile::remove(journalPath(id));
    return valid() && QFile::remove(pathOf(id));
}

QStringList planSteps(const QString &markdown)
{
    static const QRegularExpression numbered(QStringLiteral("^ {0,3}\\d{1,2}[.)]\\s+(\\S.*)$"));
    static const QRegularExpression checklist(QStringLiteral("^ {0,3}[-*+]\\s+\\[[ xX]\\]\\s+(\\S.*)$"));
    QStringList byNumber, byBox;
    bool inCode = false;
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.trimmed().startsWith(QLatin1String("```"))) {
            inCode = !inCode;
            continue;
        }
        if (inCode)
            continue;
        auto clean = [](QString t) {
            t.remove(QStringLiteral("**"));
            t = t.trimmed();
            return t.size() > 200 ? t.left(200) + QStringLiteral("…") : t;
        };
        QRegularExpressionMatch m = numbered.match(line);
        if (m.hasMatch())
            byNumber << clean(m.captured(1));
        else if ((m = checklist.match(line)).hasMatch())
            byBox << clean(m.captured(1));
    }
    QStringList steps = byNumber.size() >= 2 ? byNumber : byBox;
    return steps.mid(0, 20);
}

} // namespace agent
