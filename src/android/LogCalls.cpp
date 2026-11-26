#include "android/LogCalls.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QThread>

#include <memory>

namespace {
bool isIdentStart(QChar c) { return c.isLetter() || c == QLatin1Char('_'); }
bool isIdent(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }

int skipString(const QString &s, int i);

// s[i] == '{': the index after its matching '}' (strings inside skipped).
int skipBraces(const QString &s, int i)
{
    int depth = 0;
    for (; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('"')) {
            i = skipString(s, i) - 1;
        } else if (c == QLatin1Char('{')) {
            ++depth;
        } else if (c == QLatin1Char('}')) {
            if (--depth == 0)
                return i + 1;
        }
    }
    return int(s.size());
}

bool rawAt(const QString &s, int i) { return QStringView(s).mid(i, 3) == QLatin1String("\"\"\""); }

// s[i] == '"': the index after the string literal (Kotlin raw strings and ${…} templates included).
int skipString(const QString &s, int i)
{
    if (rawAt(s, i)) {
        int e = int(s.indexOf(QLatin1String("\"\"\""), i + 3));
        if (e < 0)
            return int(s.size());
        e += 3;
        while (e < s.size() && s.at(e) == QLatin1Char('"'))
            ++e;
        return e;
    }
    for (++i; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\'))
            ++i;
        else if (c == QLatin1Char('"'))
            return i + 1;
        else if (c == QLatin1Char('\n'))
            return i; // not closed
        else if (c == QLatin1Char('$') && i + 1 < s.size() && s.at(i + 1) == QLatin1Char('{'))
            i = skipBraces(s, i + 1) - 1;
    }
    return int(s.size());
}

// s[open] == '(': the top-level arguments up to the matching ')', trimmed; empty when it is not closed nearby.
QStringList splitArgs(const QString &s, int open, int *close = nullptr)
{
    QStringList args;
    int depth = 0, start = open + 1;
    const int limit = qMin(int(s.size()), open + 4000);
    for (int i = open + 1; i < limit; ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('"')) {
            i = skipString(s, i) - 1;
        } else if (c == QLatin1Char('\'')) {
            const int j = int(s.indexOf(QLatin1Char('\''), i + (i + 1 < s.size() && s.at(i + 1) == QLatin1Char('\\') ? 3 : 2)));
            if (j < 0)
                return {};
            i = j;
        } else if (c == QLatin1Char('/') && i + 1 < s.size() && s.at(i + 1) == QLatin1Char('/')) {
            const int e = int(s.indexOf(QLatin1Char('\n'), i));
            if (e < 0)
                return {};
            i = e;
        } else if (c == QLatin1Char('/') && i + 1 < s.size() && s.at(i + 1) == QLatin1Char('*')) {
            const int e = int(s.indexOf(QLatin1String("*/"), i + 2));
            if (e < 0)
                return {};
            i = e + 1;
        } else if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) {
            ++depth;
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
            if (depth == 0) {
                if (c != QLatin1Char(')'))
                    return {};
                args << s.mid(start, i - start).trimmed();
                if (close)
                    *close = i;
                return args;
            }
            --depth;
        } else if (c == QLatin1Char(',') && depth == 0) {
            args << s.mid(start, i - start).trimmed();
            start = i + 1;
        }
    }
    return {};
}

// A Kotlin named argument ("msg = …") without its name.
QString withoutName(const QString &arg)
{
    static const QRegularExpression re(QStringLiteral(R"re(^\w+\s*=(?!=)\s*)re"));
    const QRegularExpressionMatch m = re.match(arg);
    return m.hasMatch() ? arg.mid(m.capturedLength()) : arg;
}

struct Seg {
    bool text;
    QString s;
};

void addText(QList<Seg> &out, const QString &t)
{
    if (t.isEmpty())
        return;
    if (!out.isEmpty() && out.last().text)
        out.last().s += t;
    else
        out << Seg{true, t};
}

void addHole(QList<Seg> &out)
{
    if (out.isEmpty() || out.last().text)
        out << Seg{false, QString()};
}

// The literal at s[i] (a '"'): its text and template holes; returns the index after it.
int readLiteral(const QString &s, int i, QList<Seg> &out)
{
    const bool raw = rawAt(s, i);
    const int end = skipString(s, i);
    const int last = raw ? end - 3 : (end > i && s.at(end - 1) == QLatin1Char('"') ? end - 1 : end);
    QString text;
    for (int j = i + (raw ? 3 : 1); j < last; ++j) {
        const QChar c = s.at(j);
        if (c == QLatin1Char('\\') && !raw && j + 1 < last) {
            const QChar n = s.at(++j);
            switch (n.unicode()) {
            case 'n': text += QLatin1Char('\n'); break;
            case 't': text += QLatin1Char('\t'); break;
            case 'r': text += QLatin1Char('\r'); break;
            case 'b': text += QLatin1Char('\b'); break;
            case 'u':
                if (j + 4 < last) {
                    bool ok = false;
                    const ushort code = s.mid(j + 1, 4).toUShort(&ok, 16);
                    if (ok) {
                        text += QChar(code);
                        j += 4;
                        break;
                    }
                }
                text += n;
                break;
            default: text += n; break; // \" \' \\ \$
            }
        } else if (c == QLatin1Char('$') && j + 1 < last && (s.at(j + 1) == QLatin1Char('{') || isIdentStart(s.at(j + 1)))) {
            addText(out, std::exchange(text, QString()));
            addHole(out);
            if (s.at(j + 1) == QLatin1Char('{')) {
                j = skipBraces(s, j + 1) - 1;
            } else {
                ++j;
                while (j + 1 < last && isIdent(s.at(j + 1)))
                    ++j;
            }
        } else {
            text += c;
        }
    }
    addText(out, text);
    return end;
}

void segments(const QString &expr, QList<Seg> &out);

// printf-style specifiers in literal text become holes (String.format / "…".format).
void splitFormat(QList<Seg> &segs)
{
    static const QRegularExpression spec(QStringLiteral(R"re(%(?:\d+\$)?[-#+ 0,(]*\d*(?:\.\d+)?[a-zA-Z%])re"));
    QList<Seg> out;
    for (const Seg &g : std::as_const(segs)) {
        if (!g.text) {
            addHole(out);
            continue;
        }
        int pos = 0;
        QRegularExpressionMatchIterator it = spec.globalMatch(g.s);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            addText(out, g.s.mid(pos, m.capturedStart() - pos));
            if (m.captured() == QLatin1String("%%"))
                addText(out, QStringLiteral("%"));
            else
                addHole(out);
            pos = int(m.capturedEnd());
        }
        addText(out, g.s.mid(pos));
    }
    segs = out;
}

void segments(const QString &expr, QList<Seg> &out)
{
    int i = 0;
    const int n = int(expr.size());
    while (i < n) {
        const QChar c = expr.at(i);
        if (c.isSpace() || c == QLatin1Char('+')) {
            ++i;
            continue;
        }
        if (c == QLatin1Char('"')) {
            QList<Seg> lit;
            i = readLiteral(expr, i, lit);
            // "Count %d".format(n)
            static const QRegularExpression fmt(QStringLiteral(R"re(^\s*\.format\s*\()re"));
            const QRegularExpressionMatch m = fmt.match(QStringView(expr).mid(i));
            if (m.hasMatch()) {
                splitFormat(lit);
                int close = -1;
                splitArgs(expr, i + int(m.capturedLength()) - 1, &close);
                i = close < 0 ? n : close + 1;
                addHole(lit);
            }
            for (const Seg &g : std::as_const(lit))
                g.text ? addText(out, g.s) : addHole(out);
            continue;
        }
        // String.format("…", …) / String.format(Locale.US, "…", …)
        static const QRegularExpression format(QStringLiteral(R"re(^(?:java\.lang\.)?String\.format\s*\()re"));
        const QRegularExpressionMatch fm = format.match(QStringView(expr).mid(i));
        if (fm.hasMatch()) {
            int close = -1;
            const QStringList args = splitArgs(expr, i + int(fm.capturedLength()) - 1, &close);
            const int pattern = !args.isEmpty() && args.first().startsWith(QLatin1Char('"')) ? 0 : 1;
            if (args.size() > pattern) {
                QList<Seg> lit;
                segments(args.at(pattern), lit);
                splitFormat(lit);
                for (const Seg &g : std::as_const(lit))
                    g.text ? addText(out, g.s) : addHole(out);
                if (args.size() > pattern + 1)
                    addHole(out);
            } else {
                addHole(out);
            }
            i = close < 0 ? n : close + 1;
            continue;
        }
        // Any other operand: up to the next top-level '+'.
        int depth = 0, j = i;
        for (; j < n; ++j) {
            const QChar d = expr.at(j);
            if (d == QLatin1Char('"'))
                j = skipString(expr, j) - 1;
            else if (d == QLatin1Char('(') || d == QLatin1Char('[') || d == QLatin1Char('{'))
                ++depth;
            else if (d == QLatin1Char(')') || d == QLatin1Char(']') || d == QLatin1Char('}'))
                --depth;
            else if (d == QLatin1Char('+') && depth <= 0)
                break;
        }
        addHole(out);
        i = j;
    }
}

int lineAt(const QString &text, int pos, int &lastPos, int &lastLine)
{
    if (pos < lastPos) {
        lastPos = 0;
        lastLine = 1;
    }
    lastLine += int(QStringView(text).mid(lastPos, pos - lastPos).count(QLatin1Char('\n')));
    lastPos = pos;
    return lastLine;
}

struct Decl {
    int pos;
    QString name, value;
};
} // namespace

LogCalls::LogCalls(QObject *parent)
    : QObject(parent)
{
}

LogCalls::~LogCalls() = default;

LogCalls::FileCalls LogCalls::scan(const QString &path, const QString &text)
{
    FileCalls out;
    if (!text.contains(QLatin1String("Log.")))
        return out;

    // Classes and objects, for javaClass.simpleName / this::class.java.simpleName.
    static const QRegularExpression classRe(QStringLiteral(R"re(\b(?:class|object|interface|enum)\s+([A-Za-z_]\w*))re"));
    QList<Decl> classes;
    for (QRegularExpressionMatchIterator it = classRe.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        classes << Decl{int(m.capturedStart()), m.captured(1), QString()};
    }
    auto enclosingClass = [&](int pos) {
        QString name = QFileInfo(path).completeBaseName();
        for (const Decl &d : std::as_const(classes)) {
            if (d.pos > pos)
                break;
            name = d.name;
        }
        return name;
    };
    // String constants and class-name tags.
    static const QRegularExpression constRe(QStringLiteral(
        R"re(\b(?:val|var|String)\s+([A-Za-z_]\w*)\s*(?::\s*String\??\s*)?=\s*(?:"((?:[^"\\$\n]|\\.)*)"(?!\s*[+.])|([A-Z]\w*)(?:::class(?:\.java)?\.simpleName|\.class\.getSimpleName\(\))|(?:this\.)?(javaClass\.simpleName|getClass\(\)\.getSimpleName\(\)|this::class(?:\.java)?\.simpleName)))re"));
    QList<Decl> consts;
    for (QRegularExpressionMatchIterator it = constRe.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        QString value;
        if (m.capturedStart(2) >= 0) {
            QList<Seg> lit;
            readLiteral(text, int(m.capturedStart(2)) - 1, lit);
            value = lit.isEmpty() ? QString() : lit.first().s;
        } else if (m.capturedStart(3) >= 0) {
            value = m.captured(3);
        } else {
            value = enclosingClass(int(m.capturedStart()));
        }
        consts << Decl{int(m.capturedStart()), m.captured(1), value};
        if (!out.consts.contains(m.captured(1)))
            out.consts.insert(m.captured(1), value);
    }
    auto nearestConst = [&](const QString &name, int pos, bool *found) {
        // The class's own declaration wins (each class of a file with its TAG), else the last one before the call (a
        // top-level constant), else the first after it.
        const QString cls = enclosingClass(pos);
        const Decl *same = nullptr, *before = nullptr, *after = nullptr;
        for (const Decl &d : std::as_const(consts)) {
            if (d.name != name)
                continue;
            if (!same && enclosingClass(d.pos) == cls)
                same = &d;
            if (d.pos < pos)
                before = &d;
            else if (!after)
                after = &d;
        }
        const Decl *best = same ? same : before ? before : after;
        *found = best;
        return best ? best->value : QString();
    };

    static const QRegularExpression callRe(QStringLiteral(R"re(\b(?:android\.util\.)?Log\.(?:v|d|i|w|e|wtf)\s*\()re"));
    int lastPos = 0, lastLine = 1;
    for (QRegularExpressionMatchIterator it = callRe.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const int start = int(m.capturedStart());
        if (start > 0 && text.at(start - 1) == QLatin1Char('.') && !m.captured().startsWith(QLatin1String("android")))
            continue; // foo.Log.d: not android.util.Log
        const int lineStart = int(text.lastIndexOf(QLatin1Char('\n'), start)) + 1;
        if (QStringView(text).mid(lineStart, start - lineStart).contains(QLatin1String("//")))
            continue;
        const QStringList args = splitArgs(text, int(m.capturedEnd()) - 1);
        if (args.size() < 2)
            continue;
        Call call;
        call.path = path;
        call.line = lineAt(text, start, lastPos, lastLine);

        const QString tagExpr = withoutName(args.at(0));
        QList<Seg> tagSegs;
        if (tagExpr.startsWith(QLatin1Char('"'))) {
            segments(tagExpr, tagSegs);
            if (tagSegs.size() != 1 || !tagSegs.first().text)
                continue;
            call.tag = tagSegs.first().s;
        } else {
            static const QRegularExpression classTag(QStringLiteral(R"re(^([A-Z]\w*)(?:::class(?:\.java)?\.simpleName|\.class\.getSimpleName\(\))$)re"));
            static const QRegularExpression selfTag(QStringLiteral(R"re(^(?:this\.)?(?:javaClass\.simpleName|getClass\(\)\.getSimpleName\(\)|this::class(?:\.java)?\.simpleName)$)re"));
            static const QRegularExpression ref(QStringLiteral(R"re(^(?:([A-Za-z_]\w*)\.)*([A-Za-z_]\w*)$)re"));
            const QString e = QString(tagExpr).remove(QRegularExpression(QStringLiteral(R"re(\s+)re")));
            QRegularExpressionMatch tm;
            if ((tm = classTag.match(e)).hasMatch()) {
                call.tag = tm.captured(1);
            } else if (selfTag.match(e).hasMatch()) {
                call.tag = enclosingClass(start);
            } else if ((tm = ref.match(e)).hasMatch()) {
                const QString name = tm.captured(2);
                const QString qualifier = e.section(QLatin1Char('.'), -2, -2);
                bool found = false;
                const QString value = nearestConst(name, start, &found);
                // MainActivity.TAG in another class's file: that class's own file decides.
                if (found && (qualifier.isEmpty() || qualifier == QLatin1String("Companion") || qualifier == enclosingClass(start)))
                    call.tag = value;
                else
                    call.tagRef = qualifier.isEmpty() || qualifier == QLatin1String("Companion") ? name : qualifier + QLatin1Char('.') + name;
            } else {
                continue; // a computed tag
            }
        }

        QList<Seg> segs;
        segments(withoutName(args.at(1)), segs);
        for (const Seg &g : std::as_const(segs))
            if (g.text)
                call.parts << g.s;
        call.startsWithText = !segs.isEmpty() && segs.first().text;
        call.endsWithText = !segs.isEmpty() && segs.last().text;
        out.calls << call;
    }
    return out;
}

void LogCalls::rebuild(const QStringList &files)
{
    QStringList sources;
    for (const QString &f : files)
        if (f.endsWith(QLatin1String(".kt")) || f.endsWith(QLatin1String(".java")))
            sources << f;
    const int gen = ++m_generation;
    auto result = std::make_shared<QHash<QString, FileCalls>>();
    QThread *thread = QThread::create([result, sources] {
        for (const QString &path : sources) {
            QFile f(path);
            if (f.size() > 2 * 1024 * 1024 || !f.open(QIODevice::ReadOnly))
                continue;
            const QString text = QString::fromUtf8(f.readAll());
            FileCalls fc = scan(path, text);
            if (!fc.calls.isEmpty() || !fc.consts.isEmpty())
                result->insert(path, fc);
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, result, gen] {
        if (gen != m_generation)
            return;
        m_files = *result;
        reindex();
    });
    thread->start(QThread::LowPriority);
}

void LogCalls::updateFile(const QString &path, const QString &text)
{
    if (!path.endsWith(QLatin1String(".kt")) && !path.endsWith(QLatin1String(".java")))
        return;
    FileCalls fc = scan(path, text);
    if (fc.calls.isEmpty() && fc.consts.isEmpty()) {
        if (m_files.remove(path) == 0)
            return;
    } else {
        m_files.insert(path, fc);
    }
    reindex();
}

void LogCalls::clear()
{
    ++m_generation;
    m_files.clear();
    m_byTag.clear();
}

void LogCalls::reindex()
{
    // Constants by name across the project (a tag declared in another file), and by "Class.NAME".
    QHash<QString, QStringList> byName;
    QHash<QString, QString> byQualified;
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
        const QString base = QFileInfo(it.key()).completeBaseName();
        for (auto c = it->consts.cbegin(); c != it->consts.cend(); ++c) {
            QStringList &values = byName[c.key()];
            if (!values.contains(c.value()))
                values << c.value();
            byQualified.insert(base + QLatin1Char('.') + c.key(), c.value());
        }
    }
    m_byTag.clear();
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it)
        for (Call c : it->calls) {
            if (c.tag.isEmpty()) {
                if (c.tagRef.contains(QLatin1Char('.')))
                    c.tag = byQualified.value(c.tagRef);
                if (c.tag.isEmpty()) {
                    const QStringList values = byName.value(c.tagRef.section(QLatin1Char('.'), -1));
                    if (values.size() == 1)
                        c.tag = values.first();
                }
                if (c.tag.isEmpty())
                    continue;
            }
            m_byTag[c.tag] << c;
        }
    emit updated();
}

bool LogCalls::find(const QString &tag, const QString &message, QString *path, int *line) const
{
    const auto it = m_byTag.constFind(tag);
    if (it == m_byTag.constEnd())
        return false;
    // The call whose literal text matches the most of the message, in order.
    auto score = [&message](const Call &c) {
        int pos = 0, total = 1;
        for (int i = 0; i < c.parts.size(); ++i) {
            const QString &p = c.parts.at(i);
            const int at = int(message.indexOf(p, pos));
            if (at < 0 || (i == 0 && c.startsWithText && at != 0))
                return -1;
            pos = at + int(p.size());
            total += int(p.size());
        }
        // A message ends where its text ends (Log.e with a throwable adds the stack trace on the next line).
        if (c.endsWithText && pos != message.size() && message.at(pos) != QLatin1Char('\n'))
            return -1;
        return total;
    };
    const Call *best = nullptr;
    int bestScore = -1, ties = 0;
    for (const Call &c : *it) {
        const int s = score(c);
        if (s > bestScore) {
            best = &c;
            bestScore = s;
            ties = 1;
        } else if (s == bestScore && s >= 0) {
            ++ties;
        }
    }
    // Several calls with no text to tell them apart (Log.d(TAG, value)): no guess.
    if (!best || (bestScore <= 1 && ties > 1))
        return false;
    *path = best->path;
    *line = best->line;
    return true;
}
