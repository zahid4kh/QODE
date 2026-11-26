#include "android/Retrace.h"

#include <QDateTime>
#include <algorithm>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QRegularExpression>

std::shared_ptr<const Retrace> Retrace::load(const QString &path)
{
    struct Cached {
        qint64 size = -1;
        QDateTime modified;
        std::shared_ptr<const Retrace> retrace;
    };
    static QHash<QString, Cached> cache;
    static QMutex lock;
    const QFileInfo fi(path);
    if (!fi.isFile())
        return nullptr;
    QMutexLocker guard(&lock);
    Cached &c = cache[path];
    if (c.retrace && c.size == fi.size() && c.modified == fi.lastModified())
        return c.retrace;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return nullptr;
    auto r = std::make_shared<Retrace>();
    r->m_path = path;
    QString last; // the obfuscated name of the class read last (a pointer into the hash would not survive a rehash)
    static const QByteArray source("# {\"id\":\"sourceFile\",\"fileName\":\"");
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (line.isEmpty())
            continue;
        const char first = line.at(0);
        if (first == ' ' || first == '\t')
            continue;
        if (first == '#') {
            if (last.isEmpty() && line.startsWith("# pg_map_id:"))
                r->m_mapId = QString::fromUtf8(line.mid(12).trimmed());
            if (!last.isEmpty() && line.startsWith(source)) {
                ClassInfo &ci = r->m_byObf[last];
                const int end = line.indexOf('"', source.size());
                if (ci.sourceFile.isEmpty() && end > 0) {
                    ci.sourceFile = QString::fromUtf8(line.mid(source.size(), end - source.size()));
                    r->m_sourceByName.insert(ci.original, ci.sourceFile);
                    const int dot = int(ci.sourceFile.lastIndexOf(QLatin1Char('.')));
                    if (dot > 0)
                        r->m_extByPackage.insert(ci.original.section(QLatin1Char('.'), 0, -2), ci.sourceFile.mid(dot));
                }
            }
            continue;
        }
        // "original -> obfuscated:"
        const int arrow = line.indexOf(" -> ");
        if (arrow <= 0)
            continue;
        QByteArray obf = line.mid(arrow + 4).trimmed();
        if (obf.endsWith(':'))
            obf.chop(1);
        ClassInfo ci;
        ci.original = QString::fromUtf8(line.left(arrow));
        ci.offset = f.pos();
        last = QString::fromUtf8(obf);
        r->m_byObf.insert(last, ci);
    }
    c.size = fi.size();
    c.modified = fi.lastModified();
    c.retrace = r;
    return r;
}

QList<Retrace::Member> Retrace::members(const ClassInfo &c) const
{
    QList<Member> out;
    QFile f(m_path);
    if (!f.open(QIODevice::ReadOnly) || !f.seek(c.offset))
        return out;
    // "    [s:e:]ret name(args)[:os[:oe]] -> obf"; fields ("    int age -> a") have no parentheses.
    static const QRegularExpression re(
        QStringLiteral(R"(^\s+(?:(\d+):(\d+):)?\S+\s+([^\s(]+)\([^)]*\)(?::(\d+)(?::(\d+))?)?\s+->\s+(\S+)\s*$)"));
    while (!f.atEnd()) {
        const QByteArray raw = f.readLine();
        if (raw.isEmpty())
            continue;
        if (raw.at(0) != ' ' && raw.at(0) != '\t' && raw.at(0) != '#')
            break; // the next class
        if (raw.at(0) == '#' || !raw.contains('('))
            continue;
        const auto m = re.match(QString::fromUtf8(raw));
        if (!m.hasMatch())
            continue;
        Member mem;
        if (m.capturedLength(1)) {
            mem.obfStart = m.captured(1).toInt();
            mem.obfEnd = m.captured(2).toInt();
        }
        mem.name = m.captured(3);
        mem.origStart = m.captured(4).toInt();
        mem.origEnd = m.capturedLength(5) ? m.captured(5).toInt() : mem.origStart;
        mem.obfName = m.captured(6);
        out << mem;
    }
    return out;
}

QString Retrace::sourceOf(const QString &cls) const
{
    const QString outer = cls.section(QLatin1Char('$'), 0, 0);
    QString s = m_sourceByName.value(cls);
    if (s.isEmpty())
        s = m_sourceByName.value(outer);
    if (s.isEmpty()) // a class R8 removed (inlined everywhere): its package's files tell Kotlin from Java
        s = outer.section(QLatin1Char('.'), -1) + m_extByPackage.value(outer.section(QLatin1Char('.'), 0, -2), QStringLiteral(".java"));
    return s;
}

QStringList Retrace::decodeFrame(const QString &indent, const QString &cls, const QString &method, int line) const
{
    const auto it = m_byObf.constFind(cls);
    if (it == m_byObf.constEnd())
        return {};
    const QList<Member> all = members(it.value());
    QList<Member> named;
    for (const Member &m : all)
        if (m.obfName == method)
            named << m;
    QList<Member> hit;
    if (line >= 0)
        for (const Member &m : std::as_const(named))
            if (m.obfStart >= 0 && m.obfStart <= line && line <= m.obfEnd)
                hit << m;
    if (hit.isEmpty())
        for (const Member &m : std::as_const(named))
            if (m.obfStart < 0) {
                hit << m;
                break;
            }
    if (hit.isEmpty() && !named.isEmpty())
        hit << named.first();
    QStringList out;
    if (hit.isEmpty()) {
        out << indent + QStringLiteral("%1.%2(%3%4)").arg(it->original, method, sourceOf(it->original),
                                                              line >= 0 ? QStringLiteral(":") + QString::number(line) : QString());
        return out;
    }
    for (const Member &m : std::as_const(hit)) {
        QString frameClass = it->original, name = m.name;
        const int dot = int(name.lastIndexOf(QLatin1Char('.')));
        if (dot > 0) {
            frameClass = name.left(dot);
            name = name.mid(dot + 1);
        }
        int orig = 0;
        if (m.origStart > 0) {
            orig = m.origStart;
            if (line >= 0 && m.obfStart >= 0 && m.origEnd > m.origStart)
                orig = m.origStart + (line - m.obfStart);
        }
        out << indent + QStringLiteral("%1.%2(%3%4)").arg(frameClass, name, sourceOf(frameClass),
                                                              orig > 0 ? QStringLiteral(":") + QString::number(orig) : QString());
    }
    return out;
}

QString Retrace::mapIdOf(const QString &trace)
{
    static const QRegularExpression re(QStringLiteral(R"(r8-map-id-([0-9a-f]+))"));
    const auto m = re.match(trace);
    return m.hasMatch() ? m.captured(1) : QString();
}

QString Retrace::decode(const QString &trace, bool *changed) const
{
    if (changed)
        *changed = false;
    const QString id = mapIdOf(trace);
    if (!id.isEmpty() && !m_mapId.isEmpty() && !id.startsWith(m_mapId) && !m_mapId.startsWith(id))
        return trace; // another build's trace
    static const QRegularExpression frame(QStringLiteral(R"(^(\s*at\s+)([\w$.]+)\.([\w$<>-]+)\(([^)]*)\)\s*$)"));
    static const QRegularExpression token(QStringLiteral(R"((?<![\w$.])([A-Za-z_$][\w$]*(?:\.[\w$]+)+)(?![\w$]))"));
    bool renamed = false;
    QStringList out;
    for (const QString &line : trace.split(QLatin1Char('\n'))) {
        const auto m = frame.match(line);
        if (m.hasMatch()) {
            const QString cls = m.captured(2);
            const auto it = m_byObf.constFind(cls);
            if (it == m_byObf.constEnd()) {
                out << line;
                continue;
            }
            if (it->original != cls)
                renamed = true;
            const QString where = m.captured(4);
            const int colon = int(where.lastIndexOf(QLatin1Char(':')));
            bool ok = false;
            const int ln = colon >= 0 ? where.mid(colon + 1).toInt(&ok) : -1;
            const QStringList frames = decodeFrame(m.captured(1), cls, m.captured(3), ok ? ln : -1);
            out << (frames.isEmpty() ? QStringList{line} : frames);
            continue;
        }
        // Exception lines: renamed class names in them. Qualified names anywhere; single names (AGP 9 repackages classes
        // to the top level: "r4", "qa") only where a class name is expected: the exception's class at the start of the
        // line ("Caused by: r4: …") and Gson's "Class name: qa".
        static const QRegularExpression single(QStringLiteral(R"(^(?:\s*Caused by:\s*)?([A-Za-z_$][\w$]*)(?=:|\s*$)|Class name:\s*([A-Za-z_$][\w$]*))"));
        QString l = line;
        QList<QPair<int, int>> spans;
        QStringList repl;
        auto consider = [&](int start, const QString &name) {
            const auto it = m_byObf.constFind(name);
            if (it != m_byObf.constEnd() && it->original != name) {
                spans << qMakePair(start, int(name.size()));
                repl << it->original;
                renamed = true;
            }
        };
        auto ti = token.globalMatch(line);
        while (ti.hasNext()) {
            const auto t = ti.next();
            consider(int(t.capturedStart(1)), t.captured(1));
        }
        auto si = single.globalMatch(line);
        while (si.hasNext()) {
            const auto t = si.next();
            const int g = t.capturedLength(1) ? 1 : 2;
            consider(int(t.capturedStart(g)), t.captured(g));
        }
        // Right to left, so the earlier offsets stay valid.
        QList<int> order;
        for (int i = 0; i < spans.size(); ++i)
            order << i;
        std::sort(order.begin(), order.end(), [&](int a, int b) { return spans.at(a).first > spans.at(b).first; });
        QList<QPair<int, int>> sortedSpans;
        QStringList sortedRepl;
        for (int i : order) {
            sortedSpans << spans.at(i);
            sortedRepl << repl.at(i);
        }
        spans = sortedSpans;
        repl = sortedRepl;
        for (int i = 0; i < spans.size(); ++i)
            l.replace(spans.at(i).first, spans.at(i).second, repl.at(i));
        out << l;
    }
    if (changed)
        *changed = renamed;
    return renamed ? out.join(QLatin1Char('\n')) : trace;
}

QString Retrace::suggestedRule(const QString &t)
{
    auto app = [](const QString &cls) {
        return !(cls.startsWith(QLatin1String("java.")) || cls.startsWith(QLatin1String("javax.")) || cls.startsWith(QLatin1String("android."))
                 || cls.startsWith(QLatin1String("kotlin.")) || cls.startsWith(QLatin1String("dalvik.")) || !cls.contains(QLatin1Char('.')));
    };
    static const QRegularExpression notFound(QStringLiteral(R"((?:ClassNotFoundException:\s*|Didn't find class ")([\w$.]+))"));
    static const QRegularExpression noMethod(QStringLiteral(R"(NoSuchMethodException:\s*([\w$.]+)\.([\w$<>]+)\s*\[)"));
    static const QRegularExpression noField(QStringLiteral(R"(NoSuchFieldException:\s*No field (\w+) .*?in class L([\w/$]+);)"));
    static const QRegularExpression gson(QStringLiteral(
        R"((?:Unable to invoke no-args constructor for (?:class )?|Abstract classes can't be instantiated!.*?(?:Class name:\s*|class |type ))([\w$.]+))"));
    if (const auto m = gson.match(t); m.hasMatch() && app(m.captured(1)))
        return QStringLiteral("-keep class %1 { <init>(...); <fields>; }").arg(m.captured(1));
    if (const auto m = notFound.match(t); m.hasMatch() && app(m.captured(1)))
        return QStringLiteral("-keep class %1 { <init>(...); }").arg(m.captured(1));
    if (const auto m = noMethod.match(t); m.hasMatch() && app(m.captured(1))) {
        if (m.captured(2) == QLatin1String("<init>"))
            return QStringLiteral("-keep class %1 { <init>(...); }").arg(m.captured(1));
        return QStringLiteral("-keepclassmembers class %1 { *** %2(...); }").arg(m.captured(1), m.captured(2));
    }
    if (const auto m = noField.match(t); m.hasMatch()) {
        const QString cls = m.captured(2).replace(QLatin1Char('/'), QLatin1Char('.'));
        if (app(cls))
            return QStringLiteral("-keepclassmembers class %1 { *** %2; }").arg(cls, m.captured(1));
    }
    return QString();
}
