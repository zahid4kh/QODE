#include "jvm/GradleDeps.h"

#include "filesystem/FileManager.h"
#include "platform/Platform.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QVector>

#include <functional>

namespace GradleDeps {

namespace {

// Brace / paren depth of every position, and whether it is code, inside a string or inside a comment.
struct Scan {
    enum Kind : char { Code, String, Comment };
    QVector<int> depth, paren;
    QVector<char> kind;
};

Scan scan(const QString &s)
{
    Scan sc;
    const int n = int(s.size());
    sc.depth.resize(n + 1);
    sc.paren.resize(n + 1);
    sc.kind.resize(n + 1);
    enum { InCode, InLine, InBlock, InStr, InRaw } st = InCode;
    QChar quote;
    int d = 0, p = 0;
    for (int i = 0; i < n; ++i) {
        sc.depth[i] = d;
        sc.paren[i] = p;
        const QChar c = s.at(i);
        const QChar next = i + 1 < n ? s.at(i + 1) : QChar();
        switch (st) {
        case InCode:
            if (c == QLatin1Char('/') && next == QLatin1Char('/')) {
                st = InLine;
                sc.kind[i] = Scan::Comment;
            } else if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
                st = InBlock;
                sc.kind[i] = Scan::Comment;
            } else if (c == QLatin1Char('"') && s.mid(i, 3) == QLatin1String("\"\"\"")) {
                st = InRaw;
                sc.kind[i] = Scan::String;
                sc.kind[i + 1] = Scan::String;
                sc.kind[i + 2] = Scan::String;
                sc.depth[i + 1] = sc.depth[i + 2] = d;
                sc.paren[i + 1] = sc.paren[i + 2] = p;
                i += 2;
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                st = InStr;
                quote = c;
                sc.kind[i] = Scan::String;
            } else {
                sc.kind[i] = Scan::Code;
                if (c == QLatin1Char('{'))
                    ++d;
                else if (c == QLatin1Char('}'))
                    --d;
                else if (c == QLatin1Char('('))
                    ++p;
                else if (c == QLatin1Char(')'))
                    --p;
            }
            break;
        case InLine:
            sc.kind[i] = c == QLatin1Char('\n') ? Scan::Code : Scan::Comment;
            if (c == QLatin1Char('\n'))
                st = InCode;
            break;
        case InBlock:
            sc.kind[i] = Scan::Comment;
            if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
                sc.kind[i + 1] = Scan::Comment;
                sc.depth[i + 1] = d;
                sc.paren[i + 1] = p;
                ++i;
                st = InCode;
            }
            break;
        case InStr:
            sc.kind[i] = Scan::String;
            if (c == QLatin1Char('\\') && i + 1 < n) {
                sc.kind[i + 1] = Scan::String;
                sc.depth[i + 1] = d;
                sc.paren[i + 1] = p;
                ++i;
            } else if (c == quote || c == QLatin1Char('\n')) {
                st = InCode;
            }
            break;
        case InRaw:
            sc.kind[i] = Scan::String;
            if (s.mid(i, 3) == QLatin1String("\"\"\"")) {
                sc.kind[i + 1] = sc.kind[i + 2] = Scan::String;
                sc.depth[i + 1] = sc.depth[i + 2] = d;
                sc.paren[i + 1] = sc.paren[i + 2] = p;
                i += 2;
                st = InCode;
            }
            break;
        }
    }
    sc.depth[n] = d;
    sc.paren[n] = p;
    sc.kind[n] = Scan::Code;
    return sc;
}

struct Statement {
    int start = 0, end = 0; // whole lines, end after the newline
    QString text;           // code only (comments dropped), trimmed
    int line = 0;
};

QList<Statement> statements(const QString &s, const Scan &sc, int open, int close)
{
    QList<Statement> out;
    if (open < 0 || close <= open)
        return out;
    const int inner = sc.depth[open] + 1;
    const int baseParen = sc.paren[open];
    int i = open + 1;
    while (i < close) {
        int j = i;
        while (j < close && (s.at(j) == QLatin1Char(' ') || s.at(j) == QLatin1Char('\t') || s.at(j) == QLatin1Char('\r')))
            ++j;
        if (j >= close)
            break;
        if (s.at(j) == QLatin1Char('\n') || s.at(j) == QLatin1Char(';')) {
            i = j + 1;
            continue;
        }
        if (sc.kind[j] == Scan::Comment) {
            while (j < close && !(s.at(j) == QLatin1Char('\n') && sc.kind[j] == Scan::Code))
                ++j;
            i = j + 1;
            continue;
        }
        int k = j;
        while (k < close && !((s.at(k) == QLatin1Char('\n') || (s.at(k) == QLatin1Char(';') && sc.kind[k] == Scan::Code))
                              && sc.depth[k] == inner && sc.paren[k] == baseParen))
            ++k;
        Statement st;
        const int lineStart = s.lastIndexOf(QLatin1Char('\n'), j - 1) + 1;
        const bool ownLine = lineStart > open;
        st.start = ownLine ? lineStart : j;
        // End: after the newline, unless the block's '}' is on the same line (then just the statement).
        if (k < close && s.at(k) == QLatin1Char('\n'))
            st.end = k + 1;
        else if (k < close) // ';'
            st.end = k + 1;
        else {
            int e = k;
            while (e > j && s.at(e - 1).isSpace())
                --e;
            st.end = e;
        }
        QString code;
        for (int x = j; x < k; ++x)
            if (sc.kind[x] != Scan::Comment)
                code += s.at(x);
        st.text = code.trimmed();
        st.line = int(QStringView(s).left(j).count(QLatin1Char('\n'))) + 1;
        if (!st.text.isEmpty())
            out << st;
        i = (k < close) ? k + 1 : close;
    }
    return out;
}

// The text inside the parenthesis that opens at `open` (which must be '(').
QString insideParens(const QString &t, int open, int *closeOut = nullptr)
{
    int depth = 0;
    QChar quote;
    for (int i = open; i < t.size(); ++i) {
        const QChar c = t.at(i);
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\''))
            quote = c;
        else if (c == QLatin1Char('('))
            ++depth;
        else if (c == QLatin1Char(')') && --depth == 0) {
            if (closeOut)
                *closeOut = i;
            return t.mid(open + 1, i - open - 1).trimmed();
        }
    }
    if (closeOut)
        *closeOut = -1;
    return t.mid(open + 1).trimmed();
}

const CatalogItem *findItem(const QList<CatalogItem> &items, const QString &section, const QString &accessor)
{
    for (const CatalogItem &c : items)
        if (c.section == section && accessorOf(c.key) == accessor)
            return &c;
    return nullptr;
}

// A dependency's notation (the argument of implementation(...)) into the entry.
void parseNotation(QString arg, Entry &e, const QList<CatalogItem> &catalog)
{
    arg = arg.trimmed();
    static const QRegularExpression platformRe(QStringLiteral(R"(^(platform|enforcedPlatform)\s*\()"));
    if (const QRegularExpressionMatch m = platformRe.match(arg); m.hasMatch()) {
        e.kind = Entry::Platform;
        arg = insideParens(arg, int(m.capturedEnd()) - 1);
    }
    if (arg.endsWith(QLatin1String(".get()")))
        arg.chop(6);
    static const QRegularExpression projectRe(QStringLiteral(R"(^project\s*[\('"])"));
    static const QRegularExpression filesRe(QStringLiteral(R"(^(files|fileTree)\s*\()"));
    static const QRegularExpression bundleRe(QStringLiteral(R"(^libs\.bundles\.([\w.]+)$)"));
    static const QRegularExpression libRe(QStringLiteral(R"(^libs\.([\w.]+)$)"));
    static const QRegularExpression coordRe(QStringLiteral(R"re(^["']([^:"'\s]+):([^:"'\s]+)(?::([^"'@\s]+))?(?:@\w+)?["']$)re"));
    static const QRegularExpression kotlinRe(QStringLiteral(R"re(^kotlin\s*\(\s*"([\w.\-]+)"\s*(?:,\s*"([^"]+)")?\s*\)$)re"));
    static const QRegularExpression namedRe(QStringLiteral(R"re(group\s*[=:]\s*["']([^"']+)["']\s*,\s*name\s*[=:]\s*["']([^"']+)["'](?:\s*,\s*version\s*[=:]\s*["']([^"']+)["'])?)re"));
    if (projectRe.match(arg).hasMatch()) {
        e.kind = Entry::Project;
        static const QRegularExpression path(QStringLiteral(R"re(["']([^"']+)["'])re"));
        e.group = path.match(arg).captured(1);
        return;
    }
    if (filesRe.match(arg).hasMatch()) {
        e.kind = Entry::Files;
        return;
    }
    if (const QRegularExpressionMatch m = bundleRe.match(arg); m.hasMatch()) {
        e.kind = Entry::Bundle;
        if (const CatalogItem *c = findItem(catalog, QStringLiteral("bundles"), m.captured(1)))
            e.alias = c->key;
        e.group = QStringLiteral("libs.bundles.") + m.captured(1);
        return;
    }
    if (const QRegularExpressionMatch m = libRe.match(arg); m.hasMatch()) {
        if (const CatalogItem *c = findItem(catalog, QStringLiteral("libraries"), m.captured(1))) {
            e.alias = c->key;
            e.group = c->group;
            e.artifact = c->artifact;
            e.version = c->version;
            e.versionRef = c->versionRef;
        } else {
            e.group = arg; // an alias the catalog does not have (or another catalog)
        }
        return;
    }
    if (const QRegularExpressionMatch m = coordRe.match(arg); m.hasMatch()) {
        e.group = m.captured(1);
        e.artifact = m.captured(2);
        e.version = m.captured(3);
        return;
    }
    if (const QRegularExpressionMatch m = kotlinRe.match(arg); m.hasMatch()) {
        e.group = QStringLiteral("org.jetbrains.kotlin");
        e.artifact = QStringLiteral("kotlin-") + m.captured(1);
        e.version = m.captured(2);
        return;
    }
    if (const QRegularExpressionMatch m = namedRe.match(arg); m.hasMatch()) {
        e.group = m.captured(1);
        e.artifact = m.captured(2);
        e.version = m.captured(3);
        return;
    }
    e.kind = Entry::Files; // something else (a variable, a function call): listed, removable, not looked up
}

void parsePlugin(const QString &t, Entry &e, const QList<CatalogItem> &catalog)
{
    e.kind = Entry::Plugin;
    static const QRegularExpression applyFalse(QStringLiteral(R"(\bapply\s*\(?\s*false\s*\)?\s*$)"));
    e.applyFalse = applyFalse.match(t).hasMatch();
    static const QRegularExpression aliasRe(QStringLiteral(R"(^alias\s*\(?\s*libs\.plugins\.([\w.]+))"));
    static const QRegularExpression idRe(QStringLiteral(R"re(^id\s*\(?\s*["']([\w.\-]+)["']\s*\)?(?:\s*version\s*\(?\s*["']([^"']+)["'])?)re"));
    static const QRegularExpression kotlinRe(QStringLiteral(R"re(^kotlin\s*\(\s*["']([\w.\-]+)["']\s*\)(?:\s*version\s*\(?\s*["']([^"']+)["'])?)re"));
    static const QRegularExpression coreRe(QStringLiteral(R"(^`?([\w\-]+)`?$)"));
    if (const QRegularExpressionMatch m = aliasRe.match(t); m.hasMatch()) {
        if (const CatalogItem *c = findItem(catalog, QStringLiteral("plugins"), m.captured(1))) {
            e.alias = c->key;
            e.group = c->id;
            e.version = c->version;
            e.versionRef = c->versionRef;
        } else {
            e.group = QStringLiteral("libs.plugins.") + m.captured(1);
        }
    } else if (const QRegularExpressionMatch m = idRe.match(t); m.hasMatch()) {
        e.group = m.captured(1);
        e.version = m.captured(2);
    } else if (const QRegularExpressionMatch m = kotlinRe.match(t); m.hasMatch()) {
        e.group = DependencyRecipes::kotlinPluginId(m.captured(1));
        e.version = m.captured(2);
    } else if (const QRegularExpressionMatch m = coreRe.match(t); m.hasMatch()) {
        e.group = m.captured(1); // java, application, `java-library`, `kotlin-dsl`
    } else {
        e.group = t;
    }
}

QString camelCase(const QString &s)
{
    const QStringList parts = s.split(QRegularExpression(QStringLiteral("[-_.]")), Qt::SkipEmptyParts);
    QString out;
    for (int i = 0; i < parts.size(); ++i) {
        QString p = parts.at(i);
        if (i == 0) {
            // Leading capitals in lower case, the last one kept when a lower-case letter follows (MPAndroidChart → mpAndroidChart).
            int caps = 0;
            while (caps < p.size() && p.at(caps).isUpper())
                ++caps;
            const int lower = (caps > 1 && caps < p.size()) ? caps - 1 : caps;
            for (int c = 0; c < lower; ++c)
                p[c] = p.at(c).toLower();
            if (lower == 0)
                p[0] = p.at(0).toLower();
        }
        else
            p[0] = p.at(0).toUpper();
        out += p;
    }
    return out;
}

QString normalizeAlias(QString a)
{
    a.replace(QLatin1Char('.'), QLatin1Char('-')).replace(QLatin1Char('_'), QLatin1Char('-'));
    return a.toLower();
}

bool mainConfiguration(const QString &c)
{
    static const QSet<QString> main{QStringLiteral("implementation"), QStringLiteral("api"), QStringLiteral("compileOnly"),
                                    QStringLiteral("runtimeOnly"), QStringLiteral("ksp"), QStringLiteral("kapt"),
                                    QStringLiteral("annotationProcessor"), QStringLiteral("coreLibraryDesugaring"),
                                    QStringLiteral("developmentOnly")};
    return main.contains(c);
}

QString configurationOf(const QString &statement)
{
    static const QRegularExpression re(QStringLiteral(R"(^(\w+))"));
    return re.match(statement).captured(1);
}

QString indentOf(const QString &s, int lineStart)
{
    int i = lineStart;
    while (i < s.size() && (s.at(i) == QLatin1Char(' ') || s.at(i) == QLatin1Char('\t')))
        ++i;
    return s.mid(lineStart, i - lineStart);
}

QString unitIndent(const QString &s)
{
    static const QRegularExpression re(QStringLiteral(R"(\n(\t| {2,8})\S)"));
    const QRegularExpressionMatch m = re.match(s);
    return m.hasMatch() ? m.captured(1) : QStringLiteral("    ");
}

// Where a new top-level block goes: after a leading buildscript { } block and import lines, else at the start.
int topInsertPoint(const QString &t)
{
    int at = 0;
    static const QRegularExpression imports(QStringLiteral(R"(^import\s+[^\n]*\n)"), QRegularExpression::MultilineOption);
    for (QRegularExpressionMatchIterator it = imports.globalMatch(t); it.hasNext();)
        at = int(it.next().capturedEnd());
    const QPair<int, int> bs = findBlock(t, QStringLiteral("buildscript"));
    if (bs.second >= 0) {
        at = qMax(at, bs.second + 1);
        if (at < t.size() && t.at(at) == QLatin1Char('\n'))
            ++at;
    }
    return at;
}

QString insertBlockAt(QString &t, int at, const QString &block)
{
    QString text = block + QLatin1Char('\n');
    if (at > 0 && (at < 2 || t.mid(at - 2, 2) != QLatin1String("\n\n")))
        text.prepend(QLatin1Char('\n'));
    if (at < t.size() && t.at(at) != QLatin1Char('\n'))
        text += QLatin1Char('\n');
    t.insert(at, text);
    return t;
}

QString catalogSectionHeader(const QString &section)
{
    return QLatin1Char('[') + section + QLatin1Char(']');
}

// Inserts `line` at the end of a catalog section (created when missing: [versions] first, the others in order).
void addCatalogLine(QString &cat, const QString &section, const QString &line)
{
    static const QStringList order{QStringLiteral("versions"), QStringLiteral("libraries"), QStringLiteral("bundles"), QStringLiteral("plugins")};
    const QRegularExpression header(QStringLiteral("^\\[%1\\][ \\t]*$").arg(section), QRegularExpression::MultilineOption);
    const QRegularExpressionMatch hm = header.match(cat);
    if (hm.hasMatch()) {
        static const QRegularExpression nextSection(QStringLiteral(R"(^\[)"), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch nm = nextSection.match(cat, hm.capturedEnd());
        int at = nm.hasMatch() ? int(nm.capturedStart()) : int(cat.size());
        while (at > hm.capturedEnd() && cat.at(at - 1).isSpace())
            --at; // before the blank lines that end the section
        cat.insert(at, QLatin1Char('\n') + line);
        return;
    }
    // A new section: before the first section that comes after it in the usual order, else at the end.
    const int mine = int(order.indexOf(section));
    for (int i = mine + 1; i < order.size(); ++i) {
        const QRegularExpression later(QStringLiteral("^\\[%1\\]").arg(order.at(i)), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch lm = later.match(cat);
        if (lm.hasMatch()) {
            cat.insert(lm.capturedStart(), catalogSectionHeader(section) + QLatin1Char('\n') + line + QStringLiteral("\n\n"));
            return;
        }
    }
    if (!cat.isEmpty() && !cat.endsWith(QLatin1Char('\n')))
        cat += QLatin1Char('\n');
    if (!cat.isEmpty() && !cat.endsWith(QLatin1String("\n\n")))
        cat += QLatin1Char('\n');
    cat += catalogSectionHeader(section) + QLatin1Char('\n') + line + QLatin1Char('\n');
}

QString relativeTo(const QString &root, const QString &file)
{
    return QDir(root).relativeFilePath(file);
}

bool kts(const QString &file)
{
    return file.endsWith(QLatin1String(".kts"));
}

} // namespace

QPair<int, int> findBlock(const QString &text, const QString &name, int from, int to, int depth)
{
    if (to < 0)
        to = int(text.size());
    const Scan sc = scan(text);
    const QRegularExpression re(QStringLiteral("(?<![\\w.])%1\\s*\\{").arg(QRegularExpression::escape(name)));
    for (QRegularExpressionMatchIterator it = re.globalMatch(text, from); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const int at = int(m.capturedStart());
        if (at >= to)
            break;
        if (sc.kind[at] != Scan::Code || sc.depth[at] != depth)
            continue;
        const int open = int(m.capturedEnd()) - 1;
        for (int j = open + 1; j < text.size(); ++j)
            if (text.at(j) == QLatin1Char('}') && sc.kind[j] == Scan::Code && sc.depth[j] == depth + 1)
                return {open, j};
        return {-1, -1};
    }
    return {-1, -1};
}

void appendToBlock(QString &text, int open, int close, const QString &line)
{
    const Scan sc = scan(text);
    const QList<Statement> sts = statements(text, sc, open, close);
    const int closeLine = text.lastIndexOf(QLatin1Char('\n'), close - 1) + 1;
    const QString closeIndent = indentOf(text, closeLine);
    QString indent;
    if (!sts.isEmpty() && sts.first().start > open && text.at(sts.first().start - 1) == QLatin1Char('\n'))
        indent = indentOf(text, sts.first().start);
    else
        indent = closeIndent + unitIndent(text);
    QStringList lines = line.split(QLatin1Char('\n'));
    for (QString &l : lines)
        l = l.isEmpty() ? l : indent + l;
    const QString body = lines.join(QLatin1Char('\n'));
    const bool closeOnOwnLine = closeLine > open && QStringView(text).mid(closeLine, close - closeLine).trimmed().isEmpty();
    if (closeOnOwnLine) {
        text.insert(closeLine, body + QLatin1Char('\n'));
    } else {
        // `plugins { }` or `{ a }` on one line: open it up.
        int at = close;
        while (at > open + 1 && text.at(at - 1).isSpace())
            --at;
        text.replace(at, close - at, QLatin1Char('\n') + body + QLatin1Char('\n') + closeIndent);
    }
}

QString catalogPath(const QString &root)
{
    const QString p = root + QStringLiteral("/gradle/libs.versions.toml");
    return QFileInfo::exists(p) ? p : QString();
}

QString accessorOf(const QString &alias)
{
    QString a = alias;
    a.replace(QLatin1Char('-'), QLatin1Char('.')).replace(QLatin1Char('_'), QLatin1Char('.'));
    return a;
}

QList<CatalogItem> parseCatalog(const QString &text)
{
    QList<CatalogItem> out;
    QString section;
    static const QRegularExpression headerRe(QStringLiteral(R"(^\s*\[([\w\-]+)\]\s*(#.*)?$)"));
    static const QRegularExpression keyRe(QStringLiteral(R"(^\s*([\w.\-]+)\s*=\s*(.*)$)"));
    static const QRegularExpression stringRe(QStringLiteral(R"re(^"([^"]*)")re"));
    static const QRegularExpression moduleRe(QStringLiteral(R"re(\bmodule\s*=\s*"([^":]+):([^"]+)")re"));
    static const QRegularExpression groupRe(QStringLiteral(R"re(\bgroup\s*=\s*"([^"]+)")re"));
    static const QRegularExpression nameRe(QStringLiteral(R"re(\bname\s*=\s*"([^"]+)")re"));
    static const QRegularExpression idRe(QStringLiteral(R"re(\bid\s*=\s*"([^"]+)")re"));
    static const QRegularExpression versionRe(QStringLiteral(R"re(\bversion\s*=\s*"([^"]+)")re"));
    static const QRegularExpression refRe(QStringLiteral(R"re(version\.ref\s*=\s*"([^"]+)"|version\s*=\s*\{[^}]*\bref\s*=\s*"([^"]+)")re"));
    static const QRegularExpression strictRe(QStringLiteral(R"re(\b(?:strictly|require|prefer)\s*=\s*"([^"]+)")re"));
    int offset = 0;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int li = 0; li < lines.size(); ++li) {
        const QString &line = lines.at(li);
        const int start = offset;
        offset += int(line.size()) + 1;
        const QString t = line.trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1Char('#')))
            continue;
        if (const QRegularExpressionMatch h = headerRe.match(line); h.hasMatch()) {
            section = h.captured(1);
            continue;
        }
        const QRegularExpressionMatch m = keyRe.match(line);
        if (!m.hasMatch() || section.isEmpty())
            continue;
        CatalogItem c;
        c.section = section;
        c.key = m.captured(1);
        c.start = start;
        QString value = m.captured(2);
        int endLine = li;
        // A value spread over several lines ([bundles] arrays, inline tables): up to the closing bracket.
        const QChar open = value.trimmed().isEmpty() ? QChar() : value.trimmed().at(0);
        if (open == QLatin1Char('[') || open == QLatin1Char('{')) {
            const QChar closeCh = open == QLatin1Char('[') ? QLatin1Char(']') : QLatin1Char('}');
            while (!value.contains(closeCh) && endLine + 1 < lines.size()) {
                ++endLine;
                value += QLatin1Char('\n') + lines.at(endLine);
                offset += int(lines.at(endLine).size()) + 1;
            }
            li = endLine;
        }
        c.end = qMin(offset, int(text.size()));
        if (section == QLatin1String("versions")) {
            if (const QRegularExpressionMatch s = stringRe.match(value.trimmed()); s.hasMatch())
                c.version = s.captured(1);
            else if (const QRegularExpressionMatch s = strictRe.match(value); s.hasMatch())
                c.version = s.captured(1);
        } else if (section == QLatin1String("libraries")) {
            if (const QRegularExpressionMatch s = stringRe.match(value.trimmed()); s.hasMatch()) {
                const QStringList parts = s.captured(1).split(QLatin1Char(':'));
                c.group = parts.value(0);
                c.artifact = parts.value(1);
                c.version = parts.value(2);
            } else {
                if (const QRegularExpressionMatch mm = moduleRe.match(value); mm.hasMatch()) {
                    c.group = mm.captured(1);
                    c.artifact = mm.captured(2);
                } else {
                    c.group = groupRe.match(value).captured(1);
                    c.artifact = nameRe.match(value).captured(1);
                }
                if (const QRegularExpressionMatch r = refRe.match(value); r.hasMatch())
                    c.versionRef = r.captured(1).isEmpty() ? r.captured(2) : r.captured(1);
                else if (const QRegularExpressionMatch v = versionRe.match(value); v.hasMatch())
                    c.version = v.captured(1);
                else if (const QRegularExpressionMatch v = strictRe.match(value); v.hasMatch())
                    c.version = v.captured(1);
            }
        } else if (section == QLatin1String("plugins")) {
            if (const QRegularExpressionMatch s = stringRe.match(value.trimmed()); s.hasMatch()) {
                c.id = s.captured(1).section(QLatin1Char(':'), 0, 0);
                c.version = s.captured(1).section(QLatin1Char(':'), 1);
            } else {
                c.id = idRe.match(value).captured(1);
                if (const QRegularExpressionMatch r = refRe.match(value); r.hasMatch())
                    c.versionRef = r.captured(1).isEmpty() ? r.captured(2) : r.captured(1);
                else if (const QRegularExpressionMatch v = versionRe.match(value); v.hasMatch())
                    c.version = v.captured(1);
            }
        } else if (section == QLatin1String("bundles")) {
            c.id = value; // the array text
        }
        out << c;
    }
    QHash<QString, QString> versions;
    for (const CatalogItem &c : std::as_const(out))
        if (c.section == QLatin1String("versions"))
            versions.insert(c.key, c.version);
    for (CatalogItem &c : out)
        if (!c.versionRef.isEmpty())
            c.version = versions.value(c.versionRef);
    return out;
}

QStringList buildScripts(const QString &root)
{
    QStringList out;
    if (root.isEmpty())
        return out;
    static const QSet<QString> skip{QStringLiteral("build"), QStringLiteral(".gradle"), QStringLiteral(".git"), QStringLiteral("node_modules"),
                                    QStringLiteral(".idea"), QStringLiteral(".kotlin"), QStringLiteral("src"), QStringLiteral("gradle"),
                                    QStringLiteral("target"), QStringLiteral("buildSrc"), QStringLiteral(".cxx")};
    std::function<void(const QString &, int)> walk = [&](const QString &dir, int depth) {
        for (const char *name : {"build.gradle.kts", "build.gradle"})
            if (QFileInfo::exists(dir + QLatin1Char('/') + QLatin1String(name))) {
                out << dir + QLatin1Char('/') + QLatin1String(name);
                break;
            }
        if (depth >= 3)
            return;
        for (const QString &d : QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            if (!skip.contains(d) && !d.startsWith(QLatin1Char('.')))
                walk(dir + QLatin1Char('/') + d, depth + 1);
    };
    walk(root, 0);
    return out;
}

QString settingsFile(const QString &root)
{
    for (const char *name : {"settings.gradle.kts", "settings.gradle"})
        if (QFileInfo::exists(root + QLatin1Char('/') + QLatin1String(name)))
            return root + QLatin1Char('/') + QLatin1String(name);
    return {};
}

QString rootBuildFile(const QString &root)
{
    for (const char *name : {"build.gradle.kts", "build.gradle"})
        if (QFileInfo::exists(root + QLatin1Char('/') + QLatin1String(name)))
            return root + QLatin1Char('/') + QLatin1String(name);
    return {};
}

QList<Entry> entries(const QString &buildFile, const QString &text, const QString &catalogText)
{
    QList<Entry> out;
    const QList<CatalogItem> catalog = parseCatalog(catalogText);
    const Scan sc = scan(text);
    const QPair<int, int> plugins = findBlock(text, QStringLiteral("plugins"));
    for (const Statement &st : statements(text, sc, plugins.first, plugins.second)) {
        Entry e;
        e.notation = st.text.simplified();
        e.file = buildFile;
        e.start = st.start;
        e.end = st.end;
        e.line = st.line;
        parsePlugin(st.text, e, catalog);
        out << e;
    }
    // The module's dependencies { } is the last top-level one (buildscript's is nested).
    QPair<int, int> deps{-1, -1};
    for (int from = 0;;) {
        const QPair<int, int> b = findBlock(text, QStringLiteral("dependencies"), from);
        if (b.first < 0)
            break;
        deps = b;
        from = b.second + 1;
    }
    for (const Statement &st : statements(text, sc, deps.first, deps.second)) {
        static const QRegularExpression head(QStringLiteral(R"(^([A-Za-z_]\w*)\s*(.*)$)"), QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpressionMatch m = head.match(st.text);
        if (!m.hasMatch())
            continue;
        Entry e;
        e.configuration = m.captured(1);
        e.notation = st.text.simplified();
        e.file = buildFile;
        e.start = st.start;
        e.end = st.end;
        e.line = st.line;
        const QString rest = m.captured(2).trimmed();
        if (rest.startsWith(QLatin1Char('{')) || e.configuration == QLatin1String("constraints"))
            continue;
        QString arg;
        if (rest.startsWith(QLatin1Char('('))) {
            arg = insideParens(rest, 0);
        } else {
            arg = rest;
            // Groovy: `implementation 'g:a:v', { exclude … }` / `implementation('g:a:v') { … }` handled above.
            const int comma = arg.indexOf(QLatin1String(", {"));
            if (comma > 0)
                arg = arg.left(comma);
        }
        parseNotation(arg, e, catalog);
        out << e;
    }
    return out;
}

bool applies(const QList<Entry> &list, const QString &pluginId)
{
    for (const Entry &e : list)
        if (e.kind == Entry::Plugin && !e.applyFalse && e.group == pluginId)
            return true;
    return false;
}

// --- Session ------------------------------------------------------------------------------------------------------------

Session::Session(const QString &root)
    : m_root(root)
    , m_catalog(catalogPath(root))
{
}

QString Session::text(const QString &path)
{
    if (path.isEmpty())
        return {};
    const QString key = Platform::pathKey(path);
    auto it = m_texts.constFind(key);
    if (it != m_texts.constEnd())
        return *it;
    QString t;
    FileManager::readText(path, &t);
    m_texts.insert(key, t);
    m_original.insert(key, t);
    m_order << path;
    return t;
}

void Session::setText(const QString &path, const QString &text)
{
    const QString key = Platform::pathKey(path);
    if (!m_texts.contains(key)) {
        QString t;
        if (QFileInfo::exists(path))
            FileManager::readText(path, &t);
        m_original.insert(key, QFileInfo::exists(path) ? t : QStringLiteral("\x01new"));
        m_order << path;
    }
    m_texts.insert(key, text);
}

QList<QPair<QString, QString>> Session::changes() const
{
    QList<QPair<QString, QString>> out;
    for (const QString &path : m_order) {
        const QString key = Platform::pathKey(path);
        if (m_texts.value(key) != m_original.value(key))
            out << qMakePair(path, m_texts.value(key));
    }
    return out;
}

QString Session::catalogText()
{
    return m_catalog.isEmpty() ? QString() : text(m_catalog);
}

void Session::setCatalogText(const QString &t)
{
    if (!m_catalog.isEmpty())
        setText(m_catalog, t);
}

QList<Entry> Session::entries(const QString &buildFile)
{
    return GradleDeps::entries(buildFile, text(buildFile), catalogText());
}

bool Session::useCatalogByDefault(const QString &buildFile)
{
    if (m_catalog.isEmpty())
        return false;
    bool coords = false;
    for (const Entry &e : entries(buildFile)) {
        if (!e.alias.isEmpty() || e.notation.contains(QLatin1String("libs.")))
            return true;
        if (e.kind == Entry::Library && !e.group.isEmpty())
            coords = true;
    }
    return !coords;
}

QPair<QString, QString> Session::kotlinVersion()
{
    const QList<CatalogItem> cat = parseCatalog(catalogText());
    for (const CatalogItem &c : cat)
        if (c.section == QLatin1String("plugins") && c.id.startsWith(QLatin1String("org.jetbrains.kotlin.")) && !c.version.isEmpty())
            return {c.version, c.versionRef};
    for (const CatalogItem &c : cat)
        if (c.section == QLatin1String("versions") && c.key.compare(QLatin1String("kotlin"), Qt::CaseInsensitive) == 0)
            return {c.version, c.key};
    static const QRegularExpression inline_(QStringLiteral(
        R"re((?:kotlin\s*\(\s*["'][\w.\-]+["']\s*\)|id\s*\(?\s*["']org\.jetbrains\.kotlin\.[\w.\-]+["']\s*\)?)\s*version\s*\(?\s*["']([^"']+)["'])re"));
    for (const QString &f : buildScripts(m_root))
        if (const QRegularExpressionMatch m = inline_.match(text(f)); m.hasMatch())
            return {m.captured(1), QString()};
    return {};
}

QString Session::uniqueAlias(const QString &wanted, const QString &section)
{
    QSet<QString> taken;
    for (const CatalogItem &c : parseCatalog(catalogText()))
        if (c.section == section)
            taken.insert(accessorOf(c.key).toLower());
    QString a = wanted;
    for (int n = 2; taken.contains(accessorOf(a).toLower()); ++n)
        a = wanted + QLatin1Char('-') + QString::number(n);
    return a;
}

QString Session::versionKeyFor(const QString &group, const QString &artifact, const QString &version, const QString &preferred)
{
    Q_UNUSED(artifact)
    for (auto it = m_groupKeys.constBegin(); it != m_groupKeys.constEnd(); ++it) {
        const QString g = it.key().section(QLatin1Char('\n'), 0, 0), v = it.key().section(QLatin1Char('\n'), 1);
        if (v == version && (g == group || group.startsWith(g + QLatin1Char('.')) || g.startsWith(group + QLatin1Char('.'))))
            return it.value();
    }
    QString cat = catalogText();
    const QList<CatalogItem> items = parseCatalog(cat);
    // A library of the same group at the same version already has a key: share it (Room's runtime and compiler).
    for (const CatalogItem &c : items)
        if (c.section == QLatin1String("libraries") && !c.versionRef.isEmpty() && c.version == version
            && (c.group == group || group.startsWith(c.group + QLatin1Char('.'))))
            return m_groupKeys[group + QLatin1Char('\n') + version] = c.versionRef;
    QHash<QString, QString> keys;
    for (const CatalogItem &c : items)
        if (c.section == QLatin1String("versions"))
            keys.insert(c.key, c.version);
    QString key = preferred;
    if (keys.contains(key) && keys.value(key) != version)
        key = preferred + QStringLiteral("Version");
    for (int n = 2; keys.contains(key) && keys.value(key) != version; ++n)
        key = preferred + QString::number(n);
    if (!keys.contains(key)) {
        addCatalogLine(cat, QStringLiteral("versions"), QStringLiteral("%1 = \"%2\"").arg(key, version));
        setCatalogText(cat);
    }
    m_groupKeys.insert(group + QLatin1Char('\n') + version, key);
    return key;
}

bool Session::addLibrary(const QString &buildFile, const QString &group, const QString &artifact, const QString &version,
                         const QString &configurationIn, bool useCatalog, bool platform, QString *error)
{
    const QString configuration = configurationIn.isEmpty() ? QStringLiteral("implementation") : configurationIn;
    const QString coordinate = group + QLatin1Char(':') + artifact;
    for (const Entry &e : entries(buildFile))
        if ((e.kind == Entry::Library || e.kind == Entry::Platform) && e.group == group && e.artifact == artifact
            && e.configuration == configuration) {
            if (error)
                *error = QObject::tr("%1 is already declared in %2, line %3: %4")
                             .arg(coordinate, relativeTo(m_root, buildFile)).arg(e.line).arg(e.notation);
            return false;
        }
    const bool k = kts(buildFile);
    QString notation;
    if (useCatalog && !m_catalog.isEmpty()) {
        const QList<CatalogItem> items = parseCatalog(catalogText());
        QString alias;
        for (const CatalogItem &c : items)
            if (c.section == QLatin1String("libraries") && c.group == group && c.artifact == artifact) {
                alias = c.key;
                if (!version.isEmpty() && !c.version.isEmpty() && c.version != version)
                    notes << QObject::tr("The version catalog already has %1 at %2: kept it (Updates changes versions).").arg(coordinate, c.version);
                break;
            }
        if (alias.isEmpty()) {
            int refs = 0, inline_ = 0, groupStyle = 0, moduleStyle = 0;
            for (const CatalogItem &c : items) {
                if (c.section != QLatin1String("libraries"))
                    continue;
                const QString line = catalogText().mid(c.start, c.end - c.start);
                refs += c.versionRef.isEmpty() ? 0 : 1;
                inline_ += (c.versionRef.isEmpty() && !c.version.isEmpty()) ? 1 : 0;
                groupStyle += line.contains(QLatin1String("group")) ? 1 : 0;
                moduleStyle += line.contains(QLatin1String("module")) ? 1 : 0;
            }
            QString wanted = group.startsWith(QLatin1String("androidx.")) && !artifact.startsWith(QLatin1String("androidx"))
                                 ? QStringLiteral("androidx-") + artifact
                                 : artifact;
            wanted = normalizeAlias(wanted);
            // Taken by another library: prefix the last part of the group (okhttp3-logging-interceptor).
            bool clash = false;
            for (const CatalogItem &c : items)
                clash = clash || (c.section == QLatin1String("libraries") && accessorOf(c.key).toLower() == accessorOf(wanted));
            if (clash)
                wanted = normalizeAlias(group.section(QLatin1Char('.'), -1) + QLatin1Char('-') + artifact);
            alias = uniqueAlias(wanted, QStringLiteral("libraries"));
            QString versionPart;
            if (!version.isEmpty()) {
                if (refs >= inline_)
                    versionPart = QStringLiteral(", version.ref = \"%1\"").arg(versionKeyFor(group, artifact, version, camelCase(artifact)));
                else
                    versionPart = QStringLiteral(", version = \"%1\"").arg(version);
            }
            const QString line = groupStyle >= moduleStyle
                                     ? QStringLiteral("%1 = { group = \"%2\", name = \"%3\"%4 }").arg(alias, group, artifact, versionPart)
                                     : QStringLiteral("%1 = { module = \"%2\"%3 }").arg(alias, coordinate, versionPart);
            QString cat = catalogText();
            addCatalogLine(cat, QStringLiteral("libraries"), line);
            setCatalogText(cat);
            summary << QObject::tr("%1 in the version catalog").arg(line);
        }
        notation = QStringLiteral("libs.") + accessorOf(alias);
    } else {
        const QChar q = k ? QLatin1Char('"') : QLatin1Char('\'');
        notation = q + coordinate + (version.isEmpty() ? QString() : QLatin1Char(':') + version) + q;
    }
    if (platform)
        notation = QStringLiteral("platform(%1)").arg(notation);
    const QString line = k ? QStringLiteral("%1(%2)").arg(configuration, notation) : QStringLiteral("%1 %2").arg(configuration, notation);

    QString t = text(buildFile);
    QPair<int, int> deps{-1, -1};
    for (int from = 0;;) {
        const QPair<int, int> b = findBlock(t, QStringLiteral("dependencies"), from);
        if (b.first < 0)
            break;
        deps = b;
        from = b.second + 1;
    }
    if (deps.first < 0) {
        if (!t.isEmpty() && !t.endsWith(QLatin1Char('\n')))
            t += QLatin1Char('\n');
        t += QStringLiteral("\ndependencies {\n    %1\n}\n").arg(line);
    } else {
        const QList<Statement> sts = statements(t, scan(t), deps.first, deps.second);
        int after = -1, mainAfter = -1, firstOther = -1;
        for (const Statement &st : sts) {
            const QString c = configurationOf(st.text);
            if (c == configuration)
                after = st.end;
            if (mainConfiguration(c))
                mainAfter = st.end;
            else if (firstOther < 0)
                firstOther = st.start;
        }
        int at = after;
        if (at < 0 && mainConfiguration(configuration))
            at = mainAfter >= 0 ? mainAfter : firstOther;
        if (at >= 0 && at > deps.first && t.at(at - 1) == QLatin1Char('\n')) {
            const QString indent = sts.isEmpty() ? QStringLiteral("    ") : indentOf(t, sts.first().start);
            t.insert(at, indent + line + QLatin1Char('\n'));
        } else {
            appendToBlock(t, deps.first, deps.second, line);
        }
    }
    setText(buildFile, t);
    summary << QObject::tr("%1 in %2").arg(line, relativeTo(m_root, buildFile));
    return true;
}

bool Session::addPlugin(const QString &buildFile, const DependencyRecipes::Plugin &p, const QString &versionIn, bool useCatalog, QString *error)
{
    const QList<Entry> moduleEntries = entries(buildFile);
    if (applies(moduleEntries, p.id)) {
        if (error)
            *error = QObject::tr("%1 already applies %2.").arg(relativeTo(m_root, buildFile), p.id);
        return false;
    }
    const QString rootBuild = rootBuildFile(m_root);
    const bool isRoot = rootBuild.isEmpty() || Platform::samePath(rootBuild, buildFile);
    QString version = versionIn, versionKey;
    if (p.versionFrom == QLatin1String("kotlin")) {
        const QPair<QString, QString> kv = kotlinVersion();
        if (!kv.first.isEmpty()) {
            version = kv.first;
            versionKey = kv.second;
        }
    }
    // Declared already by the root build (apply false) or another way the module sees it.
    bool rootHas = false;
    QString rootStyleAlias;
    if (!isRoot)
        for (const Entry &e : entries(rootBuild))
            if (e.kind == Entry::Plugin && e.group == p.id) {
                rootHas = true;
                rootStyleAlias = e.alias;
            }
    const bool useCat = useCatalog && !m_catalog.isEmpty();
    QString moduleLine, rootLine;
    const bool k = kts(buildFile);
    if (useCat) {
        QString alias;
        for (const CatalogItem &c : parseCatalog(catalogText()))
            if (c.section == QLatin1String("plugins") && c.id == p.id)
                alias = c.key;
        if (alias.isEmpty()) {
            if (version.isEmpty() && versionKey.isEmpty()) {
                if (error)
                    *error = QObject::tr("No version of %1 is known: pick one.").arg(p.id);
                return false;
            }
            alias = uniqueAlias(p.alias.isEmpty() ? DependencyRecipes::pluginAlias(p.id) : p.alias, QStringLiteral("plugins"));
            int refs = 0, inline_ = 0;
            for (const CatalogItem &c : parseCatalog(catalogText()))
                if (c.section == QLatin1String("libraries") || c.section == QLatin1String("plugins")) {
                    refs += c.versionRef.isEmpty() ? 0 : 1;
                    inline_ += (c.versionRef.isEmpty() && !c.version.isEmpty()) ? 1 : 0;
                }
            QString versionPart;
            if (!versionKey.isEmpty())
                versionPart = QStringLiteral("version.ref = \"%1\"").arg(versionKey);
            else if (refs >= inline_)
                versionPart = QStringLiteral("version.ref = \"%1\"").arg(versionKeyFor(p.id, QString(), version, camelCase(alias)));
            else
                versionPart = QStringLiteral("version = \"%1\"").arg(version);
            const QString line = QStringLiteral("%1 = { id = \"%2\", %3 }").arg(alias, p.id, versionPart);
            QString cat = catalogText();
            addCatalogLine(cat, QStringLiteral("plugins"), line);
            setCatalogText(cat);
            summary << QObject::tr("%1 in the version catalog").arg(line);
        }
        moduleLine = QStringLiteral("alias(libs.plugins.%1)").arg(accessorOf(alias));
        rootLine = moduleLine + QStringLiteral(" apply false");
        if (rootHas && rootStyleAlias.isEmpty())
            moduleLine = k ? QStringLiteral("id(\"%1\")").arg(p.id) : QStringLiteral("id '%1'").arg(p.id); // root uses id(...) version
    } else {
        if (version.isEmpty() && !rootHas) {
            if (error)
                *error = QObject::tr("No version of %1 is known: pick one.").arg(p.id);
            return false;
        }
        auto idLine = [&p](bool kotlinDsl) {
            return kotlinDsl ? QStringLiteral("id(\"%1\")").arg(p.id) : QStringLiteral("id '%1'").arg(p.id);
        };
        auto withVersion = [&](bool kotlinDsl) {
            return idLine(kotlinDsl) + (kotlinDsl ? QStringLiteral(" version \"%1\"").arg(version) : QStringLiteral(" version '%1'").arg(version));
        };
        rootLine = withVersion(rootBuild.isEmpty() ? k : kts(rootBuild)) + QStringLiteral(" apply false");
        moduleLine = (isRoot && !rootHas) ? withVersion(k) : idLine(k);
    }
    // The root build declares the plugin once (apply false) so every module loads it in the same class loader (Hilt
    // needs AGP's, Kotlin's plugins one another's).
    if (!isRoot && !rootHas) {
        QString rt = text(rootBuild);
        QPair<int, int> rp = findBlock(rt, QStringLiteral("plugins"));
        if (rp.first < 0) {
            insertBlockAt(rt, topInsertPoint(rt), QStringLiteral("plugins {\n    %1\n}").arg(rootLine));
        } else {
            appendToBlock(rt, rp.first, rp.second, rootLine);
        }
        setText(rootBuild, rt);
        summary << QObject::tr("%1 in %2").arg(rootLine, relativeTo(m_root, rootBuild));
    }
    QString t = text(buildFile);
    QPair<int, int> mp = findBlock(t, QStringLiteral("plugins"));
    if (mp.first < 0)
        insertBlockAt(t, topInsertPoint(t), QStringLiteral("plugins {\n    %1\n}").arg(moduleLine));
    else
        appendToBlock(t, mp.first, mp.second, moduleLine);
    if (!p.configBlock.isEmpty() && findBlock(t, p.configBlock).first < 0) {
        if (!t.endsWith(QLatin1Char('\n')))
            t += QLatin1Char('\n');
        t += QLatin1Char('\n') + (k ? p.configText : p.configGroovy) + QLatin1Char('\n');
    }
    setText(buildFile, t);
    summary << QObject::tr("%1 in %2").arg(moduleLine, relativeTo(m_root, buildFile));
    ensureRepository(buildFile, p.repo, true);
    if (!p.note.isEmpty())
        notes << p.note;
    return true;
}

void Session::ensureRepository(const QString &buildFile, Repo repo, bool plugins)
{
    if (repo == Repo::Unknown)
        return;
    auto present = [repo](const QString &block) {
        switch (repo) {
        case Repo::Google: return block.contains(QRegularExpression(QStringLiteral(R"(\bgoogle\s*(\(\s*\)|\{))")));
        case Repo::MavenCentral: return block.contains(QLatin1String("mavenCentral"));
        case Repo::JitPack: return block.contains(QLatin1String("jitpack.io"));
        case Repo::PluginPortal: return block.contains(QLatin1String("gradlePluginPortal"));
        case Repo::Unknown: break;
        }
        return true;
    };
    auto lineFor = [repo](bool k) {
        switch (repo) {
        case Repo::Google: return QStringLiteral("google()");
        case Repo::MavenCentral: return QStringLiteral("mavenCentral()");
        case Repo::JitPack: return k ? QStringLiteral("maven(\"https://jitpack.io\")") : QStringLiteral("maven { url 'https://jitpack.io' }");
        case Repo::PluginPortal: return QStringLiteral("gradlePluginPortal()");
        case Repo::Unknown: break;
        }
        return QString();
    };
    const QString settings = settingsFile(m_root);
    if (plugins) {
        if (settings.isEmpty()) {
            if (repo == Repo::PluginPortal)
                return; // the default
            // No settings file: one with pluginManagement only (Gradle then still names the project after its folder).
            const QString path = m_root + (kts(buildFile) ? QStringLiteral("/settings.gradle.kts") : QStringLiteral("/settings.gradle"));
            setText(path, QStringLiteral("pluginManagement {\n    repositories {\n        %1\n        mavenCentral()\n        gradlePluginPortal()\n    }\n}\n")
                              .arg(lineFor(kts(path))));
            summary << QObject::tr("%1 for plugins in %2").arg(lineFor(kts(path)), relativeTo(m_root, path));
            return;
        }
        QString st = text(settings);
        const QPair<int, int> pm = findBlock(st, QStringLiteral("pluginManagement"));
        if (pm.first < 0) {
            if (repo == Repo::PluginPortal)
                return;
            // pluginManagement must come first in a settings file.
            QString lines = lineFor(kts(settings));
            if (repo != Repo::MavenCentral)
                lines += QStringLiteral("\n        mavenCentral()");
            st.insert(0, QStringLiteral("pluginManagement {\n    repositories {\n        %1\n        gradlePluginPortal()\n    }\n}\n\n").arg(lines));
            setText(settings, st);
            summary << QObject::tr("%1 for plugins in %2").arg(lineFor(kts(settings)), relativeTo(m_root, settings));
            return;
        }
        const QPair<int, int> rb = findBlock(st, QStringLiteral("repositories"), pm.first, pm.second, 1);
        if (rb.first < 0) {
            if (repo == Repo::PluginPortal)
                return;
            appendToBlock(st, pm.first, pm.second,
                          QStringLiteral("repositories {\n    %1\n    mavenCentral()\n    gradlePluginPortal()\n}").arg(lineFor(kts(settings))));
        } else if (!present(st.mid(rb.first, rb.second - rb.first))) {
            appendToBlock(st, rb.first, rb.second, lineFor(kts(settings)));
        } else {
            return;
        }
        setText(settings, st);
        summary << QObject::tr("%1 for plugins in %2").arg(lineFor(kts(settings)), relativeTo(m_root, settings));
        return;
    }
    // Libraries: settings' dependencyResolutionManagement, else the root's allprojects { }, else the module's own block.
    if (!settings.isEmpty()) {
        QString st = text(settings);
        const QPair<int, int> drm = findBlock(st, QStringLiteral("dependencyResolutionManagement"));
        const QPair<int, int> rb = drm.first < 0 ? qMakePair(-1, -1) : findBlock(st, QStringLiteral("repositories"), drm.first, drm.second, 1);
        if (rb.first >= 0) {
            if (present(st.mid(rb.first, rb.second - rb.first)))
                return;
            appendToBlock(st, rb.first, rb.second, lineFor(kts(settings)));
            setText(settings, st);
            summary << QObject::tr("%1 in %2").arg(lineFor(kts(settings)), relativeTo(m_root, settings));
            return;
        }
    }
    const QString rootBuild = rootBuildFile(m_root);
    if (!rootBuild.isEmpty()) {
        QString rt = text(rootBuild);
        const QPair<int, int> ap = findBlock(rt, QStringLiteral("allprojects"));
        const QPair<int, int> rb = ap.first < 0 ? qMakePair(-1, -1) : findBlock(rt, QStringLiteral("repositories"), ap.first, ap.second, 1);
        if (rb.first >= 0) {
            if (present(rt.mid(rb.first, rb.second - rb.first)))
                return;
            appendToBlock(rt, rb.first, rb.second, lineFor(kts(rootBuild)));
            setText(rootBuild, rt);
            summary << QObject::tr("%1 in %2").arg(lineFor(kts(rootBuild)), relativeTo(m_root, rootBuild));
            return;
        }
    }
    QString t = text(buildFile);
    const QPair<int, int> rb = findBlock(t, QStringLiteral("repositories"));
    if (rb.first >= 0) {
        if (present(t.mid(rb.first, rb.second - rb.first)))
            return;
        appendToBlock(t, rb.first, rb.second, lineFor(kts(buildFile)));
    } else {
        // A module without repositories that gets one: Maven Central stays available, as before.
        QString lines = lineFor(kts(buildFile));
        if (repo != Repo::MavenCentral)
            lines = QStringLiteral("mavenCentral()\n    ") + lines;
        int at = int(t.size());
        QPair<int, int> deps = findBlock(t, QStringLiteral("dependencies"));
        if (deps.first >= 0)
            at = t.lastIndexOf(QLatin1Char('\n'), deps.first) + 1;
        t.insert(at, QStringLiteral("repositories {\n    %1\n}\n\n").arg(lines));
    }
    setText(buildFile, t);
    summary << QObject::tr("%1 in %2").arg(lineFor(kts(buildFile)), relativeTo(m_root, buildFile));
}

void Session::enableDesugaring(const QString &buildFile)
{
    QString t = text(buildFile);
    const QPair<int, int> android = findBlock(t, QStringLiteral("android"));
    if (android.first < 0)
        return;
    const bool k = kts(buildFile);
    const QString line = k ? QStringLiteral("isCoreLibraryDesugaringEnabled = true") : QStringLiteral("coreLibraryDesugaringEnabled true");
    const QPair<int, int> co = findBlock(t, QStringLiteral("compileOptions"), android.first, android.second, 1);
    if (co.first >= 0) {
        if (t.mid(co.first, co.second - co.first).contains(QLatin1String("oreLibraryDesugaringEnabled")))
            return;
        appendToBlock(t, co.first, co.second, line);
    } else {
        appendToBlock(t, android.first, android.second, QStringLiteral("compileOptions {\n    %1\n}").arg(line));
    }
    setText(buildFile, t);
    summary << QObject::tr("%1 in %2").arg(line, relativeTo(m_root, buildFile));
}

bool Session::referenced(const QString &accessorPrefix, const QString &accessor, const QString &skipFile, int skipStart, int skipEnd)
{
    const QRegularExpression re(QStringLiteral("\\b%1(?![\\w]|\\.[A-Za-z_])").arg(QRegularExpression::escape(accessorPrefix + accessor)));
    QStringList files = buildScripts(m_root);
    if (const QString s = settingsFile(m_root); !s.isEmpty())
        files << s;
    for (const QString &f : std::as_const(files)) {
        const QString t = text(f);
        for (QRegularExpressionMatchIterator it = re.globalMatch(t); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            if (Platform::samePath(f, skipFile) && m.capturedStart() >= skipStart && m.capturedStart() < skipEnd)
                continue;
            const int ls = t.lastIndexOf(QLatin1Char('\n'), int(m.capturedStart())) + 1;
            if (QStringView(t).mid(ls, m.capturedStart() - ls).trimmed().startsWith(QLatin1String("//")))
                continue;
            return true;
        }
    }
    return false;
}

void Session::dropCatalogItem(const QString &section, const QString &key)
{
    QString cat = catalogText();
    for (const CatalogItem &c : parseCatalog(cat))
        if (c.section == section && c.key == key) {
            cat.remove(c.start, c.end - c.start);
            setCatalogText(cat);
            summary << QObject::tr("%1 from the version catalog [%2]").arg(key, section);
            return;
        }
}

void Session::dropVersionIfUnused(const QString &key)
{
    if (key.isEmpty())
        return;
    for (const CatalogItem &c : parseCatalog(catalogText()))
        if (c.versionRef == key)
            return;
    if (referenced(QStringLiteral("libs.versions."), accessorOf(key), QString(), 0, 0))
        return;
    dropCatalogItem(QStringLiteral("versions"), key);
}

bool Session::remove(const Entry &e, QString *error)
{
    QString t = text(e.file);
    if (e.start < 0 || e.end > t.size() || e.end <= e.start || QStringView(t).mid(e.start, e.end - e.start).trimmed().isEmpty()) {
        if (error)
            *error = QObject::tr("%1 changed: read it again.").arg(relativeTo(m_root, e.file));
        return false;
    }
    t.remove(e.start, e.end - e.start);
    setText(e.file, t);
    summary << QObject::tr("removed %1 from %2").arg(e.notation, relativeTo(m_root, e.file));

    if (e.kind == Entry::Plugin) {
        if (e.applyFalse)
            return true;
        // Applied by another module still?
        const QString rootBuild = rootBuildFile(m_root);
        for (const QString &f : buildScripts(m_root))
            for (const Entry &o : entries(f))
                if (o.kind == Entry::Plugin && !o.applyFalse && o.group == e.group)
                    return true;
        if (!rootBuild.isEmpty() && !Platform::samePath(rootBuild, e.file)) {
            for (const Entry &o : entries(rootBuild))
                if (o.kind == Entry::Plugin && o.applyFalse && o.group == e.group) {
                    QString rt = text(rootBuild);
                    rt.remove(o.start, o.end - o.start);
                    setText(rootBuild, rt);
                    summary << QObject::tr("removed %1 from %2").arg(o.notation, relativeTo(m_root, rootBuild));
                    break;
                }
        }
        const DependencyRecipes::Plugin known = DependencyRecipes::plugin(e.group);
        if (!known.configBlock.isEmpty()) {
            QString mt = text(e.file);
            const QPair<int, int> b = findBlock(mt, known.configBlock);
            if (b.first >= 0) {
                int start = mt.lastIndexOf(QLatin1Char('\n'), b.first) + 1;
                int end = b.second + 1;
                if (end < mt.size() && mt.at(end) == QLatin1Char('\n'))
                    ++end;
                if (start >= 2 && mt.mid(start - 2, 2) == QLatin1String("\n\n"))
                    --start; // the blank line before it
                mt.remove(start, end - start);
                setText(e.file, mt);
                summary << QObject::tr("removed the %1 { } block").arg(known.configBlock);
            }
        }
        if (!e.alias.isEmpty() && !referenced(QStringLiteral("libs.plugins."), accessorOf(e.alias), QString(), 0, 0)) {
            dropCatalogItem(QStringLiteral("plugins"), e.alias);
            dropVersionIfUnused(e.versionRef);
        }
        return true;
    }
    if (e.alias.isEmpty())
        return true;
    if (e.kind == Entry::Bundle) {
        if (!referenced(QStringLiteral("libs.bundles."), accessorOf(e.alias), QString(), 0, 0))
            notes << QObject::tr("The bundle %1 stays in the version catalog.").arg(e.alias);
        return true;
    }
    if (referenced(QStringLiteral("libs."), accessorOf(e.alias), QString(), 0, 0))
        return true;
    // Listed in a bundle: the catalog entry stays.
    for (const CatalogItem &c : parseCatalog(catalogText()))
        if (c.section == QLatin1String("bundles") && c.id.contains(QLatin1Char('"') + e.alias + QLatin1Char('"')))
            return true;
    dropCatalogItem(QStringLiteral("libraries"), e.alias);
    dropVersionIfUnused(e.versionRef);
    return true;
}

} // namespace GradleDeps
