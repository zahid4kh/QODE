#include "android/LogcatQuery.h"

#include <QHash>

namespace {

// Splits at spaces outside quotes; the quotes themselves are dropped (tag:"My Tag" → tag:My Tag).
QStringList tokens(const QString &text)
{
    QStringList out;
    QString cur;
    bool quoted = false, any = false;
    for (const QChar ch : text) {
        if (ch == QLatin1Char('"')) {
            quoted = !quoted;
            any = true;
        } else if (ch.isSpace() && !quoted) {
            if (any)
                out << cur;
            cur.clear();
            any = false;
        } else {
            cur += ch;
            any = true;
        }
    }
    if (any)
        out << cur;
    return out;
}

} // namespace

int LogcatQuery::levelOf(const QString &word)
{
    static const QHash<QString, int> names = {
        {QStringLiteral("v"), 0}, {QStringLiteral("verbose"), 0}, {QStringLiteral("d"), 1}, {QStringLiteral("debug"), 1},
        {QStringLiteral("i"), 2}, {QStringLiteral("info"), 2},    {QStringLiteral("w"), 3}, {QStringLiteral("warn"), 3},
        {QStringLiteral("warning"), 3}, {QStringLiteral("e"), 4}, {QStringLiteral("error"), 4}, {QStringLiteral("a"), 5},
        {QStringLiteral("assert"), 5}, {QStringLiteral("f"), 5},  {QStringLiteral("fatal"), 5},
    };
    return names.value(word.toLower(), -1);
}

LogcatQuery LogcatQuery::parse(const QString &text)
{
    static const QHash<QString, Key> keys = {
        {QStringLiteral("tag"), Key::Tag}, {QStringLiteral("message"), Key::Message}, {QStringLiteral("msg"), Key::Message},
        {QStringLiteral("package"), Key::Package}, {QStringLiteral("pid"), Key::Pid}, {QStringLiteral("tid"), Key::Tid},
        {QStringLiteral("is"), Key::Is}, {QStringLiteral("level"), Key::Text}, // level is handled on its own
    };
    static const QRegularExpression keyed(QStringLiteral(R"(^(-?)([a-z]+)([~=]?):(.*)$)"));
    LogcatQuery q;
    for (const QString &tok : tokens(text)) {
        Term t;
        const QRegularExpressionMatch m = keyed.match(tok);
        const QString name = m.hasMatch() ? m.captured(2) : QString();
        if (m.hasMatch() && keys.contains(name) && !m.captured(4).isEmpty()) {
            if (name == QLatin1String("level")) {
                const int l = levelOf(m.captured(4));
                if (l >= 0) {
                    q.m_minLevel = qMax(q.m_minLevel, l);
                    continue;
                }
                t.value = tok; // "level:loud": a plain word
            } else {
                t.key = keys.value(name);
                t.negate = !m.captured(1).isEmpty();
                t.op = m.captured(3) == QLatin1String("~") ? Op::Regex : m.captured(3) == QLatin1String("=") ? Op::Exact : Op::Contains;
                t.value = m.captured(4);
            }
        } else {
            t.value = tok;
        }
        if (t.key == Key::Package)
            q.m_hasPackage = true;
        if (t.op == Op::Regex) {
            t.re = QRegularExpression(t.value, QRegularExpression::CaseInsensitiveOption);
            if (!t.re.isValid()) {
                if (q.m_error.isEmpty())
                    q.m_error = QStringLiteral("%1: %2").arg(t.value, t.re.errorString());
                continue;
            }
        }
        q.m_terms << t;
    }
    return q;
}

bool LogcatQuery::test(const Term &t, const Logcat::Entry &e, const Context &c) const
{
    auto str = [&t](const QString &s) {
        switch (t.op) {
        case Op::Exact: return s.compare(t.value, Qt::CaseInsensitive) == 0;
        case Op::Regex: return t.re.match(s).hasMatch();
        case Op::Contains: break;
        }
        return s.contains(t.value, Qt::CaseInsensitive);
    };
    switch (t.key) {
    case Key::Text: return e.message.contains(t.value, Qt::CaseInsensitive) || e.tag.contains(t.value, Qt::CaseInsensitive);
    case Key::Tag: return str(e.tag);
    case Key::Message: return str(e.message);
    case Key::Package:
        if (t.value.compare(QLatin1String("mine"), Qt::CaseInsensitive) == 0)
            return c.app;
        return !c.process.isEmpty() && str(c.process);
    case Key::Pid: return str(QString::number(e.pid));
    case Key::Tid: return str(QString::number(e.tid));
    case Key::Is:
        if (t.value.compare(QLatin1String("crash"), Qt::CaseInsensitive) == 0)
            return c.crash;
        if (t.value.compare(QLatin1String("anr"), Qt::CaseInsensitive) == 0)
            return c.anr;
        if (t.value.compare(QLatin1String("stacktrace"), Qt::CaseInsensitive) == 0)
            return e.message.contains(QLatin1String("\n\tat ")) || e.message.contains(QLatin1String("\n    at "));
        return false;
    }
    return false;
}

bool LogcatQuery::matches(const Logcat::Entry &e, const Context &c) const
{
    if (m_minLevel >= 0 && e.level != QLatin1Char(' ')) {
        const int l = e.level == QLatin1Char('F') ? 5 : QStringLiteral("VDIWEA").indexOf(e.level);
        if (l < m_minLevel)
            return false;
    }
    // Positive terms of one key: any of them; different keys: all. Plain words and exclusions: each.
    QHash<int, bool> anyOf;
    for (const Term &t : m_terms) {
        const bool hit = test(t, e, c);
        if (t.negate) {
            if (hit)
                return false;
        } else if (t.key == Key::Text) {
            if (!hit)
                return false;
        } else {
            bool &slot = anyOf[int(t.key)];
            slot = slot || hit;
        }
    }
    for (auto it = anyOf.cbegin(); it != anyOf.cend(); ++it)
        if (!it.value())
            return false;
    return true;
}
