#include "CommandRules.h"
#include "ai/AiEnv.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSet>

namespace agent {
namespace CommandRules {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("CommandRules", text);
}

// Redirections that write nowhere: 2>&1, >/dev/null, 2>$null, > NUL. Taken out before the checks, so they neither
// split the line at their & nor count as writing a file.
QString withoutHarmless(QString line)
{
    static const QRegularExpression toNull(QStringLiteral(R"(\s*(?:\d|&)?>\s*(?:/dev/null|\$null|NUL)(?=\s|$|[;&|]))"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression toStream(QStringLiteral(R"(\s*\d?>&\d)"));
    line.replace(toNull, QStringLiteral(" "));
    line.replace(toStream, QStringLiteral(" "));
    return line;
}

// The words of a part, quotes taken off ("a b" is one word).
QStringList words(const QString &part)
{
    QStringList out;
    QString cur;
    bool inWord = false;
    QChar quote;
    for (int i = 0; i < part.size(); ++i) {
        const QChar c = part.at(i);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
            else
                cur += c;
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            inWord = true;
        } else if (c.isSpace()) {
            if (inWord)
                out << cur;
            cur.clear();
            inWord = false;
        } else {
            cur += c;
            inWord = true;
        }
    }
    if (inWord)
        out << cur;
    return out;
}

// The command's name as a tool: "./gradlew" → "gradlew", "C:\x\mvnw.cmd" → "mvnw", "Python3" → "python3".
QString baseName(const QString &word)
{
    QString b = word.mid(qMax(word.lastIndexOf(QLatin1Char('/')), word.lastIndexOf(QLatin1Char('\\'))) + 1).toLower();
    for (const char *ext : {".exe", ".cmd", ".bat"})
        if (b.endsWith(QLatin1String(ext)))
            b.chop(int(qstrlen(ext)));
    return b;
}

bool hasShellSymbol(const QString &word)
{
    static const QRegularExpression symbols(QStringLiteral(R"([(){}<>|;&$`!])"));
    return word.contains(symbols);
}

// Parts that do nothing a grant would need to cover (changing folder, printing).
bool neutral(const QStringList &w)
{
    static const QSet<QString> names{QStringLiteral("cd"),       QStringLiteral("pushd"), QStringLiteral("popd"), QStringLiteral("set-location"),
                                     QStringLiteral("sl"),       QStringLiteral("echo"),  QStringLiteral("pwd"),  QStringLiteral("true"),
                                     QStringLiteral("write-host")};
    return !w.isEmpty() && names.contains(baseName(w.first()));
}

} // namespace

QStringList parts(const QString &line)
{
    QStringList out;
    QString cur;
    QChar quote;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\') && quote == QLatin1Char('"') && i + 1 < line.size()) {
                cur += c;
                cur += line.at(++i);
                continue;
            }
            if (c == quote)
                quote = QChar();
            cur += c;
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            cur += c;
        } else if (c == QLatin1Char('&') || c == QLatin1Char('|') || c == QLatin1Char(';') || c == QLatin1Char('\n') || c == QLatin1Char('\r')) {
            if (!cur.trimmed().isEmpty())
                out << cur.trimmed();
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.trimmed().isEmpty())
        out << cur.trimmed();
    return out;
}

QString prefix(const QString &part)
{
    const QStringList w = words(part);
    if (w.isEmpty())
        return {};
    const QString &first = w.first();
    if (first.contains(QLatin1Char('=')) || first.startsWith(QLatin1Char('-')) || hasShellSymbol(first))
        return {};
    // Tools whose second word says what they do.
    static const QSet<QString> withSub{
        QStringLiteral("npm"),    QStringLiteral("pnpm"),   QStringLiteral("yarn"),    QStringLiteral("bun"),    QStringLiteral("npx"),
        QStringLiteral("pnpx"),   QStringLiteral("bunx"),   QStringLiteral("cargo"),   QStringLiteral("go"),     QStringLiteral("git"),
        QStringLiteral("gradle"), QStringLiteral("gradlew"), QStringLiteral("mvn"),    QStringLiteral("mvnw"),   QStringLiteral("dotnet"),
        QStringLiteral("make"),   QStringLiteral("cmake"),  QStringLiteral("docker"),  QStringLiteral("podman"), QStringLiteral("kubectl"),
        QStringLiteral("pip"),    QStringLiteral("pip3"),   QStringLiteral("uv"),      QStringLiteral("poetry"), QStringLiteral("flutter"),
        QStringLiteral("dart"),   QStringLiteral("swift"),  QStringLiteral("deno"),    QStringLiteral("composer"), QStringLiteral("bundle"),
        QStringLiteral("rake"),   QStringLiteral("adb"),    QStringLiteral("gh"),      QStringLiteral("conda"),  QStringLiteral("rustup")};
    static const QSet<QString> runners{QStringLiteral("run"), QStringLiteral("exec"), QStringLiteral("x"), QStringLiteral("dlx")};
    const QString base = baseName(first);
    // Shells and wrappers run whatever follows them: a grant for "sh" or "xargs" would cover every command.
    static const QSet<QString> wrappers{
        QStringLiteral("sh"),    QStringLiteral("bash"),    QStringLiteral("zsh"),   QStringLiteral("dash"),  QStringLiteral("fish"),
        QStringLiteral("pwsh"),  QStringLiteral("powershell"), QStringLiteral("cmd"), QStringLiteral("sudo"), QStringLiteral("su"),
        QStringLiteral("doas"),  QStringLiteral("env"),     QStringLiteral("xargs"), QStringLiteral("nohup"), QStringLiteral("time"),
        QStringLiteral("timeout"), QStringLiteral("nice"),  QStringLiteral("watch"), QStringLiteral("start"), QStringLiteral("start-process"),
        QStringLiteral("invoke-command"), QStringLiteral("call")};
    if (wrappers.contains(base))
        return {};
    QStringList out{first};
    auto usable = [](const QString &word) { return !word.isEmpty() && !word.startsWith(QLatin1Char('-')) && !hasShellSymbol(word); };
    if ((base == QLatin1String("python") || base == QLatin1String("python3") || base == QLatin1String("py")) && w.size() > 2
        && w.at(1) == QLatin1String("-m") && usable(w.at(2))) {
        out << w.at(1) << w.at(2); // python -m pytest
    } else if (withSub.contains(base) && w.size() > 1 && usable(w.at(1))) {
        out << w.at(1);
        if (runners.contains(w.at(1)) && w.size() > 2 && usable(w.at(2)))
            out << w.at(2); // npm run build, uv run pytest
    }
    return out.join(QLatin1Char(' '));
}

bool matches(const QString &part, const QString &prefix)
{
    const QStringList p = prefix.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QStringList w = words(part);
    if (p.isEmpty() || w.size() < p.size())
        return false;
    for (int i = 0; i < p.size(); ++i)
        if (w.at(i) != p.at(i))
            return false;
    return true;
}

QString notGrantable(const QString &line)
{
    const QString l = withoutHarmless(line);
    if (l.contains(QLatin1String("$(")) || l.contains(QLatin1Char('`')))
        return tr("it runs a command inside the command ($( ) or backticks)");
    if (l.contains(QLatin1Char('>')) || l.contains(QLatin1Char('<')))
        return tr("it redirects into or out of a file");
    static const QSet<QString> evaluators{QStringLiteral("eval"), QStringLiteral("source"), QStringLiteral("."), QStringLiteral("exec"),
                                          QStringLiteral("iex"), QStringLiteral("invoke-expression")};
    static const QRegularExpression envFile(QStringLiteral(R"((^|[\\/])\.env\b)"), QRegularExpression::CaseInsensitiveOption);
    for (const QString &part : parts(l)) {
        const QStringList w = words(part);
        if (!w.isEmpty() && evaluators.contains(baseName(w.first())))
            return tr("it runs code from a string or a file (eval, source)");
        for (const QString &word : w)
            if (AiEnv::isSensitive(word) || envFile.match(word).hasMatch())
                return tr("it names a file that can hold secrets (%1)").arg(word);
    }
    return {};
}

Verdict check(const QString &line, const QStringList &allow, const QStringList &ask)
{
    Verdict v;
    v.why = notGrantable(line);
    if (!v.why.isEmpty())
        return v;
    const QStringList ps = parts(withoutHarmless(line));
    if (ps.isEmpty())
        return v;
    bool all = true;
    for (const QString &part : ps) {
        const QString pre = prefix(part);
        if (pre.isEmpty()) {
            v.offer.clear();
            v.why = tr("a part of it cannot be granted (%1)").arg(part.left(60));
            return v;
        }
        for (const QString &a : ask)
            if (matches(part, a)) {
                v.offer.clear();
                v.why = tr("“%1” is on the Always ask list").arg(a);
                return v;
            }
        if (neutral(words(part)))
            continue;
        if (std::any_of(allow.cbegin(), allow.cend(), [&part](const QString &a) { return matches(part, a); }))
            continue;
        all = false;
        if (!v.offer.contains(pre))
            v.offer << pre;
    }
    v.allowed = all;
    return v;
}

QStringList suggested()
{
    return {QStringLiteral("git status"), QStringLiteral("git diff"), QStringLiteral("git log"), QStringLiteral("ls"),
            QStringLiteral("cat"),        QStringLiteral("rg"),       QStringLiteral("grep")};
}

} // namespace CommandRules
} // namespace agent
