#include "WebRoutes.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <functional>
#include <utility>

namespace {

const int kMaxFiles = 6000;
const qint64 kMaxSource = 512 * 1024;

QString readText(const QString &path, qint64 limit = kMaxSource)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > limit)
        return {};
    return QString::fromUtf8(f.readAll());
}

QJsonObject readJson(const QString &path)
{
    return QJsonDocument::fromJson(readText(path, 4 * 1024 * 1024).toUtf8()).object();
}

QSet<QString> dependencies(const QString &dir)
{
    const QJsonObject pkg = readJson(dir + QStringLiteral("/package.json"));
    QSet<QString> out;
    for (const char *key : {"dependencies", "devDependencies"}) {
        const QJsonObject deps = pkg.value(QLatin1String(key)).toObject();
        for (auto it = deps.begin(); it != deps.end(); ++it)
            out.insert(it.key());
    }
    return out;
}

bool isDir(const QString &dir, const QString &rel)
{
    return QFileInfo(dir + QLatin1Char('/') + rel).isDir();
}

// Folders no router reads from: dependencies, build output, caches, hidden folders.
bool skippedDir(const QString &name)
{
    static const QSet<QString> names{QStringLiteral("node_modules"), QStringLiteral("dist"),     QStringLiteral("build"),
                                     QStringLiteral("out"),          QStringLiteral("coverage"), QStringLiteral("bower_components"),
                                     QStringLiteral("vendor"),       QStringLiteral("target")};
    return name.startsWith(QLatin1Char('.')) || names.contains(name);
}

// Every file below `root`, relative to it, sorted; at most kMaxFiles.
QStringList walk(const QString &root)
{
    QStringList out;
    std::function<void(const QString &, const QString &)> visit = [&](const QString &abs, const QString &rel) {
        const QFileInfoList entries = QDir(abs).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
        for (const QFileInfo &fi : entries) {
            if (out.size() >= kMaxFiles)
                return;
            const QString name = fi.fileName();
            const QString path = rel.isEmpty() ? name : rel + QLatin1Char('/') + name;
            if (fi.isDir()) {
                if (!skippedDir(name) && !fi.isSymLink())
                    visit(fi.absoluteFilePath(), path);
            } else if (!name.startsWith(QLatin1Char('.'))) {
                out << path;
            }
        }
    };
    if (QFileInfo(root).isDir())
        visit(root, QString());
    return out;
}

bool testFile(const QString &file)
{
    static const QRegularExpression re(QStringLiteral(R"((\.(test|spec|stories|d)\.[a-z]+$)|(^|/)__(tests|mocks)__/)"));
    return re.match(file).hasMatch();
}

int lineAt(const QString &text, int offset)
{
    return int(QStringView(text).left(offset).count(QLatin1Char('\n'))) + 1;
}

QString joinPath(const QStringList &segments)
{
    return QLatin1Char('/') + segments.join(QLatin1Char('/'));
}

QString joinUrl(const QString &parent, const QString &child)
{
    if (child.startsWith(QLatin1Char('/')))
        return child;
    QString p = parent;
    while (p.endsWith(QLatin1Char('/')))
        p.chop(1);
    if (child.isEmpty())
        return p.isEmpty() ? QStringLiteral("/") : p;
    return p + QLatin1Char('/') + child;
}

bool isGroup(const QString &seg)
{
    return seg.size() > 2 && seg.startsWith(QLatin1Char('(')) && seg.endsWith(QLatin1Char(')'));
}

bool hasDefaultExport(const QString &absFile)
{
    static const QRegularExpression re(QStringLiteral(R"(\bexport\s+default\b|\bexport\s*\{[^}]*\bas\s+default\b)"));
    return re.match(readText(absFile)).hasMatch();
}

// --- ordering ------------------------------------------------------------------------------------------------------

int segmentRank(const QString &s)
{
    if (s.startsWith(QLatin1String("[[...")))
        return 4;
    if (s.startsWith(QLatin1String("[...")))
        return 3;
    if (s.startsWith(QLatin1String("[[")))
        return 2;
    return s.contains(QLatin1Char('[')) ? 1 : 0;
}

bool pathLess(const QString &a, const QString &b)
{
    const QStringList x = a.split(QLatin1Char('/'), Qt::SkipEmptyParts), y = b.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (int i = 0; i < qMin(x.size(), y.size()); ++i) {
        const int rx = segmentRank(x.at(i)), ry = segmentRank(y.at(i));
        if (rx != ry)
            return rx < ry;
        const int c = x.at(i).compare(y.at(i), Qt::CaseInsensitive);
        if (c)
            return c < 0;
    }
    if (x.size() != y.size())
        return x.size() < y.size();
    return a < b;
}

// One route per kind and path, the first kept unless a later one is preferred; then sorted.
class Collector
{
public:
    void add(const WebRoute &r, bool preferred = false)
    {
        const QString key = QString::number(int(r.kind)) + r.path;
        const auto it = m_index.constFind(key);
        if (it == m_index.cend()) {
            m_index.insert(key, int(m_routes.size()));
            m_routes << r;
        } else if (preferred) {
            m_routes[*it] = r;
        }
    }
    QList<WebRoute> take()
    {
        std::stable_sort(m_routes.begin(), m_routes.end(), [](const WebRoute &a, const WebRoute &b) {
            if (a.kind != b.kind)
                return int(a.kind) < int(b.kind);
            return pathLess(a.path, b.path);
        });
        return m_routes;
    }

private:
    QList<WebRoute> m_routes;
    QHash<QString, int> m_index;
};

WebRoute makeRoute(const QStringList &segments, const QString &file, WebRoute::Kind kind, const QStringList &groups, int line = 0)
{
    WebRoute r;
    r.path = joinPath(segments);
    r.file = file;
    r.kind = kind;
    r.groups = groups;
    r.line = line;
    return r;
}

QString configValue(const QString &dir, const QStringList &files, const QRegularExpression &re)
{
    for (const QString &f : files) {
        const QRegularExpressionMatch m = re.match(readText(dir + QLatin1Char('/') + f));
        if (m.hasMatch())
            return m.captured(1);
    }
    return {};
}

QList<WebRoute> prefixed(QList<WebRoute> routes, QString base)
{
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    if (base.isEmpty() || base.contains(QLatin1Char('$')))
        return routes;
    if (!base.startsWith(QLatin1Char('/')))
        base.prepend(QLatin1Char('/'));
    for (WebRoute &r : routes)
        r.path = r.path == QLatin1String("/") ? base : base + r.path;
    return routes;
}

// --- Next.js -------------------------------------------------------------------------------------------------------

const QStringList kPageExts{QStringLiteral("tsx"), QStringLiteral("ts"), QStringLiteral("jsx"), QStringLiteral("js"), QStringLiteral("mdx"),
                            QStringLiteral("md")};

QList<WebRoute> nextAppRouter(const QString &dir, const QString &rel)
{
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        if (testFile(file))
            continue;
        const QStringList parts = file.split(QLatin1Char('/'));
        const QFileInfo fi(parts.last());
        const QString base = fi.completeBaseName(), ext = fi.suffix();
        QStringList segments, groups;
        bool skip = false;
        for (int i = 0; i < parts.size() - 1 && !skip; ++i) {
            const QString &p = parts.at(i);
            if (p.startsWith(QLatin1Char('_')) || p.startsWith(QLatin1Char('@')) || p.startsWith(QLatin1String("(.")))
                skip = true; // a private folder, a parallel route's slot, an intercepting route
            else if (isGroup(p))
                groups << p;
            else
                segments << p;
        }
        if (skip)
            continue;
        const QString where = rel + QLatin1Char('/') + file;
        if (base == QLatin1String("page") && kPageExts.contains(ext)) {
            c.add(makeRoute(segments, where, WebRoute::Kind::Page, groups));
        } else if (base == QLatin1String("route") && QStringList{QStringLiteral("ts"), QStringLiteral("js")}.contains(ext)) {
            const bool fileLike = !segments.isEmpty() && segments.last().contains(QLatin1Char('.')) && !segments.last().contains(QLatin1Char('['));
            c.add(makeRoute(segments, where, fileLike ? WebRoute::Kind::File : WebRoute::Kind::Api, groups));
        } else {
            // Metadata files Next.js serves under their URL name.
            static const QHash<QString, QString> meta{{QStringLiteral("sitemap"), QStringLiteral("sitemap.xml")},
                                                      {QStringLiteral("robots"), QStringLiteral("robots.txt")},
                                                      {QStringLiteral("manifest"), QStringLiteral("manifest.webmanifest")}};
            static const QStringList metaExts{QStringLiteral("ts"),  QStringLiteral("js"),   QStringLiteral("xml"),
                                              QStringLiteral("txt"), QStringLiteral("json"), QStringLiteral("webmanifest")};
            if (meta.contains(base) && metaExts.contains(ext))
                c.add(makeRoute(segments + QStringList{meta.value(base)}, where, WebRoute::Kind::File, groups));
        }
    }
    return c.take();
}

QList<WebRoute> nextPagesRouter(const QString &dir, const QString &rel)
{
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        if (testFile(file))
            continue;
        QStringList parts = file.split(QLatin1Char('/'));
        const QFileInfo fi(parts.last());
        if (!kPageExts.contains(fi.suffix()))
            continue;
        parts.last() = fi.completeBaseName();
        if (std::any_of(parts.cbegin(), parts.cend(), [](const QString &p) { return p.startsWith(QLatin1Char('_')); }))
            continue; // _app, _document, _error, _middleware
        if (parts.last() == QLatin1String("index"))
            parts.removeLast();
        const bool api = !parts.isEmpty() && parts.first() == QLatin1String("api");
        c.add(makeRoute(parts, rel + QLatin1Char('/') + file, api ? WebRoute::Kind::Api : WebRoute::Kind::Page, {}));
    }
    return c.take();
}

QList<WebRouteSet> nextJs(const QString &dir)
{
    // Next.js reads app/ and pages/ from the root when either is there, else from src/.
    const QString prefix = isDir(dir, QStringLiteral("app")) || isDir(dir, QStringLiteral("pages")) ? QString()
                           : isDir(dir, QStringLiteral("src/app")) || isDir(dir, QStringLiteral("src/pages")) ? QStringLiteral("src/")
                                                                                                              : QString();
    static const QRegularExpression basePathRe(QStringLiteral(R"(\bbasePath\s*:\s*['"`]([^'"`]*)['"`])"));
    const QString basePath = configValue(dir, {QStringLiteral("next.config.ts"), QStringLiteral("next.config.mjs"), QStringLiteral("next.config.js"),
                                               QStringLiteral("next.config.cjs"), QStringLiteral("next.config.mts")},
                                         basePathRe);
    QList<WebRouteSet> sets;
    if (isDir(dir, prefix + QStringLiteral("app")))
        sets.append({QStringLiteral("Next.js App Router"), prefix + QStringLiteral("app"), false,
                     prefixed(nextAppRouter(dir, prefix + QStringLiteral("app")), basePath)});
    if (isDir(dir, prefix + QStringLiteral("pages")))
        sets.append({QStringLiteral("Next.js Pages Router"), prefix + QStringLiteral("pages"), false,
                     prefixed(nextPagesRouter(dir, prefix + QStringLiteral("pages")), basePath)});
    if (sets.isEmpty())
        sets.append({QStringLiteral("Next.js App Router"), QStringLiteral("app"), false, {}});
    return sets;
}

// --- SvelteKit -----------------------------------------------------------------------------------------------------

WebRouteSet svelteKit(const QString &dir)
{
    static const QRegularExpression routesRe(QStringLiteral(R"(\broutes\s*:\s*['"`]([^'"`]+)['"`])"));
    QString rel = configValue(dir, {QStringLiteral("svelte.config.js"), QStringLiteral("svelte.config.ts"), QStringLiteral("svelte.config.mjs")}, routesRe);
    if (rel.startsWith(QLatin1String("./")))
        rel = rel.mid(2);
    if (rel.isEmpty() || !isDir(dir, rel))
        rel = QStringLiteral("src/routes");
    static const QRegularExpression matcher(QStringLiteral(R"(=[A-Za-z_]\w*(?=\]))")); // [id=integer] → [id]
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        const QStringList parts = file.split(QLatin1Char('/'));
        const QString &name = parts.last();
        WebRoute::Kind kind;
        bool preferred = false;
        if (name.startsWith(QLatin1String("+page."))) {
            kind = WebRoute::Kind::Page;
            preferred = name == QLatin1String("+page.svelte");
        } else if (name.startsWith(QLatin1String("+server."))) {
            kind = WebRoute::Kind::Api;
        } else {
            continue;
        }
        QStringList segments, groups;
        for (int i = 0; i < parts.size() - 1; ++i) {
            if (isGroup(parts.at(i)))
                groups << parts.at(i);
            else
                segments << QString(parts.at(i)).remove(matcher);
        }
        if (kind == WebRoute::Kind::Api && !segments.isEmpty() && segments.last().contains(QLatin1Char('.')) && !segments.last().contains(QLatin1Char('[')))
            kind = WebRoute::Kind::File; // sitemap.xml/+server.ts
        c.add(makeRoute(segments, rel + QLatin1Char('/') + file, kind, groups), preferred);
    }
    return {QStringLiteral("SvelteKit"), rel, false, c.take()};
}

// --- Nuxt ----------------------------------------------------------------------------------------------------------

WebRouteSet nuxt(const QString &dir)
{
    // Nuxt 4 keeps the app in app/ (srcDir); Nuxt 3 at the root.
    const QString rel = isDir(dir, QStringLiteral("app/pages")) ? QStringLiteral("app/pages") : QStringLiteral("pages");
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        if (testFile(file))
            continue;
        QStringList parts = file.split(QLatin1Char('/'));
        const QFileInfo fi(parts.last());
        if (!QStringList{QStringLiteral("vue"), QStringLiteral("tsx"), QStringLiteral("jsx")}.contains(fi.suffix()))
            continue;
        parts.last() = fi.completeBaseName();
        QStringList segments, groups;
        for (int i = 0; i < parts.size(); ++i) {
            const QString &p = parts.at(i);
            if (isGroup(p))
                groups << p;
            else if (!(i == parts.size() - 1 && p == QLatin1String("index")))
                segments << p;
        }
        c.add(makeRoute(segments, rel + QLatin1Char('/') + file, WebRoute::Kind::Page, groups));
    }
    // server/api/hello.get.ts → GET /api/hello; server/routes/feed.xml.ts → /feed.xml
    static const QRegularExpression method(QStringLiteral(R"(\.(get|post|put|patch|delete|head|options)$)"));
    for (const auto &[sub, prefix] : {std::pair<QString, QString>{QStringLiteral("server/api"), QStringLiteral("api")},
                                      std::pair<QString, QString>{QStringLiteral("server/routes"), QString()}}) {
        for (const QString &file : walk(dir + QLatin1Char('/') + sub)) {
            QStringList parts = file.split(QLatin1Char('/'));
            const QFileInfo fi(parts.last());
            if (!QStringList{QStringLiteral("ts"), QStringLiteral("js"), QStringLiteral("mjs")}.contains(fi.suffix()) || testFile(file))
                continue;
            parts.last() = fi.completeBaseName().remove(method);
            if (parts.last() == QLatin1String("index"))
                parts.removeLast();
            if (!prefix.isEmpty())
                parts.prepend(prefix);
            const bool fileLike = !parts.isEmpty() && parts.last().contains(QLatin1Char('.'));
            c.add(makeRoute(parts, sub + QLatin1Char('/') + file, fileLike ? WebRoute::Kind::File : WebRoute::Kind::Api, {}));
        }
    }
    return {QStringLiteral("Nuxt"), rel, false, c.take()};
}

// --- Astro ---------------------------------------------------------------------------------------------------------

WebRouteSet astro(const QString &dir)
{
    const QString rel = QStringLiteral("src/pages");
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        QStringList parts = file.split(QLatin1Char('/'));
        if (std::any_of(parts.cbegin(), parts.cend(), [](const QString &p) { return p.startsWith(QLatin1Char('_')); }) || testFile(file))
            continue;
        const QFileInfo fi(parts.last());
        const QString ext = fi.suffix();
        WebRoute::Kind kind;
        if (QStringList{QStringLiteral("astro"), QStringLiteral("md"), QStringLiteral("mdx"), QStringLiteral("html"), QStringLiteral("markdoc")}.contains(ext))
            kind = WebRoute::Kind::Page;
        else if (QStringList{QStringLiteral("ts"), QStringLiteral("js")}.contains(ext))
            kind = fi.completeBaseName().contains(QLatin1Char('.')) ? WebRoute::Kind::File : WebRoute::Kind::Api; // rss.xml.ts
        else
            continue;
        parts.last() = fi.completeBaseName();
        if (parts.last() == QLatin1String("index"))
            parts.removeLast();
        for (QString &p : parts)
            if (p.startsWith(QLatin1String("[...")) && p.endsWith(QLatin1Char(']')))
                p = QLatin1Char('[') + p + QLatin1Char(']'); // Astro's rest parameter also matches nothing
        c.add(makeRoute(parts, rel + QLatin1Char('/') + file, kind, {}));
    }
    static const QRegularExpression baseRe(QStringLiteral(R"(\bbase\s*:\s*['"`]([^'"`]+)['"`])"));
    const QString base = configValue(dir, {QStringLiteral("astro.config.mjs"), QStringLiteral("astro.config.ts"), QStringLiteral("astro.config.js"),
                                           QStringLiteral("astro.config.mts")},
                                     baseRe);
    return {QStringLiteral("Astro"), rel, false, prefixed(c.take(), base)};
}

// --- paths written in code (React Router, Vue Router, Angular, TanStack) ----------------------------------------------

// ":id" → "[id]", ":id?" → "[[id]]", "*" → "[...splat]", Vue's ":pathMatch(.*)*" → "[[...pathMatch]]",
// TanStack's "$id" / "{-$lang}" / "$" → "[id]" / "[[lang]]" / "[...splat]". Empty when it is a catch-all for
// unknown URLs ("*", "**", "/:pathMatch(.*)*") rather than a page.
QString fromCodePath(const QString &raw)
{
    static const QRegularExpression colonFull(QStringLiteral(R"(^:(\w+)(\([^)]*\))?([?*+])?$)"));
    static const QRegularExpression colonPart(QStringLiteral(R"(:(\w+)(\([^)]*\))?\??)"));
    static const QRegularExpression braceOptional(QStringLiteral(R"(\{-\$(\w+)\})"));
    static const QRegularExpression brace(QStringLiteral(R"(\{\$(\w+)\})"));
    QString path = raw.trimmed();
    if (path.endsWith(QLatin1String("/*")) && path.size() > 2)
        path.chop(2); // React Router: "docs/*" holds the descendant routes of docs
    QStringList out;
    bool catchAll = false;
    const QStringList segments = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (QString s : segments) {
        if (s == QLatin1String("*") || s == QLatin1String("**") || s == QLatin1String("$")) {
            out << QStringLiteral("[...splat]");
            catchAll = true;
            continue;
        }
        const QRegularExpressionMatch m = colonFull.match(s);
        if (m.hasMatch()) {
            const QString mod = m.captured(3);
            if (mod == QLatin1String("*")) {
                out << QStringLiteral("[[...%1]]").arg(m.captured(1));
                catchAll = true;
            } else if (mod == QLatin1String("+")) {
                out << QStringLiteral("[...%1]").arg(m.captured(1));
                catchAll = true;
            } else {
                out << (mod == QLatin1String("?") ? QStringLiteral("[[%1]]") : QStringLiteral("[%1]")).arg(m.captured(1));
            }
            continue;
        }
        if (s.startsWith(QLatin1Char('$')) && s.size() > 1 && !s.contains(QLatin1Char('{'))) {
            out << QLatin1Char('[') + s.mid(1) + QLatin1Char(']');
            continue;
        }
        s.replace(braceOptional, QStringLiteral("[[\\1]]")).replace(brace, QStringLiteral("[\\1]")).replace(colonPart, QStringLiteral("[\\1]"));
        if (s.endsWith(QLatin1Char('?')))
            s.chop(1); // an optional static segment: shown with it
        out << s;
    }
    if (catchAll && out.size() == 1)
        return {}; // the app's 404
    return joinPath(out);
}

// The text with comments blanked out (newlines kept), so offsets and lines stay right and "//" in a URL survives.
QString withoutComments(const QString &text)
{
    QString out = text;
    const int n = int(text.size());
    for (int i = 0; i < n; ++i) {
        const QChar ch = text.at(i);
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char('`')) {
            for (++i; i < n && text.at(i) != ch; ++i)
                if (text.at(i) == QLatin1Char('\\'))
                    ++i;
        } else if (ch == QLatin1Char('/') && i + 1 < n && text.at(i + 1) == QLatin1Char('/')) {
            for (; i < n && text.at(i) != QLatin1Char('\n'); ++i)
                out[i] = QLatin1Char(' ');
        } else if (ch == QLatin1Char('/') && i + 1 < n && text.at(i + 1) == QLatin1Char('*')) {
            for (; i < n && !(text.at(i) == QLatin1Char('*') && i + 1 < n && text.at(i + 1) == QLatin1Char('/')); ++i)
                if (text.at(i) != QLatin1Char('\n'))
                    out[i] = QLatin1Char(' ');
            if (i + 1 < n) {
                out[i] = QLatin1Char(' ');
                out[i + 1] = QLatin1Char(' ');
                ++i;
            }
        }
    }
    return out;
}

// The end of a string literal that starts at `i` (its quote), or -1.
int stringEnd(const QString &t, int i)
{
    const QChar q = t.at(i);
    for (int j = i + 1; j < t.size(); ++j) {
        if (t.at(j) == QLatin1Char('\\'))
            ++j;
        else if (t.at(j) == q)
            return j;
        else if (t.at(j) == QLatin1Char('\n') && q != QLatin1Char('`'))
            return -1;
    }
    return -1;
}

bool identChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
}

struct CodeRoute
{
    QString path; // already converted, full
    int line;
};

// <Route path="users" element={…}> … <Route path=":id" /> … </Route>: nested paths joined, index routes take their
// parent's path, a layout route (no path) passes its parent's on.
QList<CodeRoute> jsxRoutes(const QString &t)
{
    static const QRegularExpression tag(QStringLiteral(R"(<(/?)Route\b(?![.:\w]))"));
    static const QRegularExpression pathAttr(QStringLiteral(R"re((?:^|\s)path\s*=\s*(?:"([^"]*)"|'([^']*)'|\{\s*["'`]([^"'`]*)["'`]\s*\}))re"));
    static const QRegularExpression indexAttr(QStringLiteral(R"((?:^|\s)index(?:\s|/|>|$|=\s*\{\s*true))"));
    QList<CodeRoute> out;
    QStringList stack; // the raw full path of each open <Route>
    auto it = tag.globalMatch(t);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const int start = int(m.capturedStart());
        if (start > 0 && identChar(t.at(start - 1)))
            continue; // Array<Route>
        if (!m.captured(1).isEmpty()) {
            if (!stack.isEmpty())
                stack.removeLast();
            continue;
        }
        // The tag's end: the first > outside braces and strings.
        int depth = 0, end = -1;
        for (int i = int(m.capturedEnd()); i < t.size() && end < 0; ++i) {
            const QChar c = t.at(i);
            if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
                const int e = stringEnd(t, i);
                if (e < 0)
                    break;
                i = e;
            } else if (c == QLatin1Char('{')) {
                ++depth;
            } else if (c == QLatin1Char('}')) {
                --depth;
            } else if (c == QLatin1Char('>') && depth == 0) {
                end = i;
            }
        }
        if (end < 0)
            break;
        const QString attrs = t.mid(m.capturedEnd(), end - m.capturedEnd());
        const bool selfClosing = attrs.trimmed().endsWith(QLatin1Char('/'));
        const QString parent = stack.isEmpty() ? QString() : stack.last();
        QString full = parent;
        const QRegularExpressionMatch p = pathAttr.match(attrs);
        if (p.hasMatch()) {
            const QString raw = !p.captured(1).isNull() ? p.captured(1) : !p.captured(2).isNull() ? p.captured(2) : p.captured(3);
            full = joinUrl(parent, raw);
        }
        if (p.hasMatch() || indexAttr.match(attrs).hasMatch()) {
            const QString path = fromCodePath(full.isEmpty() ? QStringLiteral("/") : full);
            if (!path.isEmpty())
                out.append({path, lineAt(t, start)});
        }
        if (!selfClosing)
            stack << full;
    }
    return out;
}

// Route objects: { path: "users", children: [{ path: ":id" }] } in React Router's data routers, Vue Router, Angular
// (relative paths, "" for the parent's) and TanStack's code routes. Redirects and the 404 catch-all are left out.
QList<CodeRoute> objectRoutes(const QString &t)
{
    struct Open
    {
        QChar ch;
        bool hasPath = false, redirect = false;
        QString full;
        int line = 0;
    };
    QList<CodeRoute> out;
    QList<Open> stack;
    const int n = int(t.size());
    for (int i = 0; i < n; ++i) {
        const QChar c = t.at(i);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
            const int e = stringEnd(t, i);
            if (e > 0)
                i = e;
        } else if (c == QLatin1Char('{') || c == QLatin1Char('[') || c == QLatin1Char('(')) {
            Open o;
            o.ch = c;
            stack.append(o);
        } else if (c == QLatin1Char('}') || c == QLatin1Char(']') || c == QLatin1Char(')')) {
            if (stack.isEmpty())
                continue;
            const Open o = stack.takeLast();
            if (o.ch == QLatin1Char('{') && o.hasPath && !o.redirect) {
                const QString path = fromCodePath(o.full);
                if (!path.isEmpty())
                    out.append({path, o.line});
            }
        } else if ((c.isLetter() || c == QLatin1Char('_')) && (i == 0 || !identChar(t.at(i - 1)))) {
            int j = i;
            while (j < n && identChar(t.at(j)))
                ++j;
            const QStringView word = QStringView(t).mid(i, j - i);
            int k = j;
            while (k < n && t.at(k).isSpace())
                ++k;
            const bool key = k < n && t.at(k) == QLatin1Char(':') && !(k + 1 < n && t.at(k + 1) == QLatin1Char(':'));
            if (key && !stack.isEmpty() && stack.last().ch == QLatin1Char('{')) {
                if (word == QLatin1String("redirectTo") || word == QLatin1String("redirect")) {
                    stack.last().redirect = true;
                } else if (word == QLatin1String("path")) {
                    int v = k + 1;
                    while (v < n && t.at(v).isSpace())
                        ++v;
                    if (v < n && (t.at(v) == QLatin1Char('"') || t.at(v) == QLatin1Char('\'') || t.at(v) == QLatin1Char('`'))) {
                        const int e = stringEnd(t, v);
                        if (e > 0) {
                            const QString raw = t.mid(v + 1, e - v - 1);
                            QString parent;
                            for (int s = int(stack.size()) - 2; s >= 0; --s)
                                if (stack.at(s).hasPath) {
                                    parent = stack.at(s).full;
                                    break;
                                }
                            Open &o = stack.last();
                            o.hasPath = !raw.contains(QLatin1String("${"));
                            o.full = joinUrl(parent.isEmpty() ? QStringLiteral("/") : parent, raw);
                            o.line = lineAt(t, i);
                            i = e;
                            continue;
                        }
                    }
                }
            }
            i = j - 1;
        }
    }
    return out;
}

WebRouteSet codeRoutes(const QString &dir)
{
    static const QRegularExpression marker(QStringLiteral(
        R"(['"](react-router(-dom)?|vue-router|@angular/router|@solidjs/router|wouter|wouter-preact|preact-router|preact-iso|@tanstack/(react|vue|solid)-router|@reach/router)['"])"));
    static const QStringList exts{QStringLiteral("ts"), QStringLiteral("tsx"), QStringLiteral("js"), QStringLiteral("jsx"), QStringLiteral("mjs")};
    const QString rel = isDir(dir, QStringLiteral("src")) ? QStringLiteral("src") : QString();
    const QString root = rel.isEmpty() ? dir : dir + QLatin1Char('/') + rel;
    Collector c;
    QStringList files;
    for (const QString &file : walk(root)) {
        if (!exts.contains(QFileInfo(file).suffix()) || testFile(file) || file.contains(QLatin1String(".config.")))
            continue;
        const QString text = readText(root + QLatin1Char('/') + file);
        const QString lower = QFileInfo(file).completeBaseName().toLower();
        // Vue apps often keep the route array in router/routes.js without importing vue-router there.
        const bool routerFile = lower.contains(QLatin1String("route")) || file.toLower().contains(QLatin1String("router/"));
        const bool usesRouter = marker.match(text).hasMatch();
        if (!usesRouter && !routerFile)
            continue;
        const QString clean = withoutComments(text);
        QList<CodeRoute> found = jsxRoutes(clean);
        found += objectRoutes(clean);
        const QString where = rel.isEmpty() ? file : rel + QLatin1Char('/') + file;
        for (const CodeRoute &r : std::as_const(found)) {
            WebRoute w;
            w.path = r.path;
            w.file = where;
            w.line = r.line;
            c.add(w);
        }
        if (!found.isEmpty())
            files << where;
    }
    QString where = files.mid(0, 3).join(QStringLiteral(", "));
    if (files.size() > 3)
        where += QStringLiteral(" +%1").arg(files.size() - 3);
    return {QString(), where, true, c.take()};
}

// --- Remix / React Router framework mode ----------------------------------------------------------------------------

// "concerts.$city_.mine" etc. from the flat routes folder: "." separates segments ("[.]" escapes it), "_index" is the
// index, a leading "_" a pathless layout, a trailing "_" leaves the parent's layout, "$id" a param, "($lang)" an
// optional one, "$" the splat.
bool flatSegments(const QString &name, QStringList *segments, QStringList *groups)
{
    QStringList parts;
    QString cur;
    int depth = 0;
    for (const QChar ch : name) {
        if (ch == QLatin1Char('['))
            ++depth;
        else if (ch == QLatin1Char(']'))
            depth = qMax(0, depth - 1);
        if ((ch == QLatin1Char('.') || ch == QLatin1Char('/')) && depth == 0) {
            parts << cur;
            cur.clear();
        } else {
            cur += ch;
        }
    }
    parts << cur;
    for (int i = 0; i < parts.size(); ++i) {
        QString p = parts.at(i);
        if (p == QLatin1String("_index") || (p == QLatin1String("index") && i == parts.size() - 1) || p.isEmpty())
            continue;
        if (p.startsWith(QLatin1Char('_'))) {
            *groups << p;
            continue;
        }
        if (p.endsWith(QLatin1Char('_')))
            p.chop(1);
        if (p == QLatin1String("$"))
            p = QStringLiteral("[...splat]");
        else if (p.startsWith(QLatin1String("($")) && p.endsWith(QLatin1Char(')')))
            p = QStringLiteral("[[%1]]").arg(p.mid(2, p.size() - 3));
        else if (p.startsWith(QLatin1Char('$')))
            p = QLatin1Char('[') + p.mid(1) + QLatin1Char(']');
        else if (isGroup(p))
            p = p.mid(1, p.size() - 2); // an optional static segment
        else
            p.remove(QLatin1Char('[')).remove(QLatin1Char(']')); // escapes: "sitemap[.]xml"
        *segments << p;
    }
    return !(segments->size() == 1 && segments->first() == QLatin1String("[...splat]")); // the root splat is the 404
}

void flatRoutes(const QString &dir, const QString &rel, const QString &parent, Collector &c)
{
    static const QStringList exts{QStringLiteral("tsx"), QStringLiteral("ts"), QStringLiteral("jsx"), QStringLiteral("js"), QStringLiteral("mdx"),
                                  QStringLiteral("md")};
    const QString abs = dir + QLatin1Char('/') + rel;
    for (const QString &file : walk(abs)) {
        if (testFile(file))
            continue;
        const QFileInfo fi(file);
        if (!exts.contains(fi.suffix()))
            continue;
        QString name;
        const QStringList parts = file.split(QLatin1Char('/'));
        if (parts.size() == 1)
            name = fi.completeBaseName(); // routes/concerts.$city.tsx
        else if (parts.size() == 2 && (fi.completeBaseName() == QLatin1String("route") || fi.completeBaseName() == QLatin1String("index")))
            name = parts.first(); // routes/concerts.$city/route.tsx
        else
            continue; // a module next to a folder route's route.tsx
        QStringList segments, groups;
        if (!flatSegments(name, &segments, &groups))
            continue;
        const QString where = rel + QLatin1Char('/') + file;
        WebRoute::Kind kind = hasDefaultExport(abs + QLatin1Char('/') + file) ? WebRoute::Kind::Page : WebRoute::Kind::Api;
        if (kind == WebRoute::Kind::Api && !segments.isEmpty() && segments.last().contains(QLatin1Char('.')))
            kind = WebRoute::Kind::File;
        WebRoute r = makeRoute(segments, where, kind, groups);
        r.path = joinUrl(parent, r.path.mid(1));
        c.add(r);
    }
}

struct Token
{
    enum Type { Ident, String, Punct } type;
    QString text;
    int offset;
};

QList<Token> tokenize(const QString &t)
{
    QList<Token> out;
    for (int i = 0; i < t.size(); ++i) {
        const QChar c = t.at(i);
        if (c.isSpace())
            continue;
        if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
            const int e = stringEnd(t, i);
            if (e < 0)
                break;
            out.append({Token::String, t.mid(i + 1, e - i - 1), i});
            i = e;
        } else if (identChar(c)) {
            int j = i;
            while (j < t.size() && identChar(t.at(j)))
                ++j;
            out.append({Token::Ident, t.mid(i, j - i), i});
            i = j - 1;
        } else {
            out.append({Token::Punct, QString(c), i});
        }
    }
    return out;
}

// The index of the token closing the bracket at `open`.
int closing(const QList<Token> &tk, int open)
{
    int depth = 0;
    for (int i = open; i < tk.size(); ++i) {
        if (tk.at(i).type != Token::Punct)
            continue;
        const QChar c = tk.at(i).text.at(0);
        if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{'))
            ++depth;
        else if ((c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) && --depth == 0)
            return i;
    }
    return int(tk.size()) - 1;
}

// app/routes.ts: route("path", "file", [children]), index("file"), layout("file", [children]), prefix("p", [children])
// and ...flatRoutes(), with the helpers' own nesting.
void routeConfig(const QString &dir, const QString &configRel, const QString &text, const QList<Token> &tk, int from, int to,
                 const QString &parent, const QStringList &groups, Collector &c)
{
    for (int i = from; i < to; ++i) {
        if (tk.at(i).type != Token::Ident || i + 1 >= to || tk.at(i + 1).text != QLatin1String("("))
            continue;
        const QString fn = tk.at(i).text;
        static const QSet<QString> helpers{QStringLiteral("route"), QStringLiteral("index"), QStringLiteral("layout"), QStringLiteral("prefix"),
                                           QStringLiteral("flatRoutes")};
        if (!helpers.contains(fn))
            continue;
        const int close = closing(tk, i + 1);
        // Split the arguments at top-level commas.
        QList<QPair<int, int>> args;
        int argStart = i + 2;
        for (int j = i + 2; j <= close; ++j) {
            if (tk.at(j).type == Token::Punct && QStringLiteral("([{").contains(tk.at(j).text.at(0))) {
                j = closing(tk, j);
                continue;
            }
            if (j == close || (tk.at(j).type == Token::Punct && tk.at(j).text == QLatin1String(","))) {
                if (j > argStart)
                    args.append({argStart, j});
                argStart = j + 1;
            }
        }
        auto str = [&](int a) { return a < args.size() && tk.at(args.at(a).first).type == Token::String ? tk.at(args.at(a).first).text : QString(); };
        auto children = [&](int a, const QString &path, const QStringList &g) {
            for (int k = a; k < args.size(); ++k)
                if (tk.at(args.at(k).first).text == QLatin1String("["))
                    routeConfig(dir, configRel, text, tk, args.at(k).first + 1, args.at(k).second, path, g, c);
        };
        const QString appDir = QFileInfo(configRel).path();
        auto add = [&](const QString &path, const QString &file) {
            const QString full = fromCodePath(path);
            if (full.isEmpty())
                return;
            WebRoute r;
            r.path = full;
            r.file = file.isEmpty() ? configRel : QDir::cleanPath(appDir + QLatin1Char('/') + file);
            r.groups = groups;
            if (file.isEmpty()) // no module named: point at the config line instead
                r.line = lineAt(text, tk.at(i).offset);
            else if (QFileInfo::exists(dir + QLatin1Char('/') + r.file) && !hasDefaultExport(dir + QLatin1Char('/') + r.file))
                r.kind = WebRoute::Kind::Api; // a resource route
            c.add(r);
        };
        if (fn == QLatin1String("route")) {
            const QString path = joinUrl(parent, str(0));
            add(path, str(1));
            children(2, path, groups);
        } else if (fn == QLatin1String("index")) {
            add(parent.isEmpty() ? QStringLiteral("/") : parent, str(0));
        } else if (fn == QLatin1String("layout")) {
            children(1, parent, groups + QStringList{QFileInfo(str(0)).completeBaseName()});
        } else if (fn == QLatin1String("prefix")) {
            children(1, joinUrl(parent, str(0)), groups);
        } else { // flatRoutes({ rootDirectory: "pages" })
            QString root = QStringLiteral("routes");
            for (int j = i + 2; j < close; ++j)
                if (tk.at(j).text == QLatin1String("rootDirectory") && j + 2 < close && tk.at(j + 2).type == Token::String)
                    root = tk.at(j + 2).text;
            flatRoutes(dir, QDir::cleanPath(appDir + QLatin1Char('/') + root), parent, c);
        }
        i = close;
    }
}

WebRouteSet remix(const QString &dir, bool reactRouter)
{
    const QString name = reactRouter ? QStringLiteral("React Router") : QStringLiteral("Remix");
    for (const char *f : {"app/routes.ts", "app/routes.tsx", "app/routes.js", "app/routes.mts"}) {
        const QString rel = QLatin1String(f);
        const QString text = readText(dir + QLatin1Char('/') + rel);
        if (text.isEmpty())
            continue;
        const QString clean = withoutComments(text);
        Collector c;
        const QList<Token> tk = tokenize(clean);
        routeConfig(dir, rel, clean, tk, 0, int(tk.size()), QString(), {}, c);
        return {name, rel, false, c.take()};
    }
    Collector c;
    flatRoutes(dir, QStringLiteral("app/routes"), QString(), c);
    return {name, QStringLiteral("app/routes"), false, c.take()};
}

// --- TanStack Router / Start -----------------------------------------------------------------------------------------

// The route ids in createFileRoute("/posts/$postId")( … ) calls: a "_layout" segment or "(group)" is pathless, a
// trailing "_" un-nests, a trailing "/" is the index.
WebRouteSet tanstack(const QString &dir)
{
    static const QRegularExpression call(QStringLiteral(R"(\bcreate(Lazy|Server|API)?FileRoute\s*\(\s*['"`]([^'"`]*)['"`])"));
    static const QStringList exts{QStringLiteral("ts"), QStringLiteral("tsx"), QStringLiteral("js"), QStringLiteral("jsx")};
    QString rel;
    for (const char *r : {"src/routes", "app/routes", "src/app/routes", "routes"})
        if (isDir(dir, QLatin1String(r))) {
            rel = QLatin1String(r);
            break;
        }
    Collector c;
    if (!rel.isEmpty()) {
        for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
            if (!exts.contains(QFileInfo(file).suffix()) || file.contains(QLatin1String("routeTree.gen")))
                continue;
            const QString text = readText(dir + QLatin1Char('/') + rel + QLatin1Char('/') + file);
            const QRegularExpressionMatch m = call.match(text);
            if (!m.hasMatch())
                continue;
            QStringList segments, groups;
            for (QString s : m.captured(2).split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
                if (s.startsWith(QLatin1Char('_')) || isGroup(s)) {
                    groups << s;
                    continue;
                }
                if (s.endsWith(QLatin1Char('_')))
                    s.chop(1);
                segments << s;
            }
            const QString converted = fromCodePath(joinPath(segments));
            if (converted.isEmpty())
                continue;
            WebRoute r;
            r.path = converted;
            r.file = rel + QLatin1Char('/') + file;
            r.groups = groups;
            r.line = lineAt(text, int(m.capturedStart()));
            const bool serverOnly = !m.captured(1).isEmpty() && m.captured(1) != QLatin1String("Lazy");
            if (serverOnly || (text.contains(QLatin1String("handlers")) && !text.contains(QLatin1String("component"))))
                r.kind = WebRoute::Kind::Api;
            c.add(r, m.captured(1).isEmpty());
        }
    }
    return {QStringLiteral("TanStack Router"), rel, false, c.take()};
}

// --- SolidStart, Qwik City, Gatsby ------------------------------------------------------------------------------------

bool serverHandlerOnly(const QString &absFile)
{
    static const QRegularExpression handler(QStringLiteral(R"(\bexport\s+(async\s+)?(function|const)\s+(GET|POST|PUT|PATCH|DELETE|onGet|onPost|onRequest)\b)"));
    const QString text = readText(absFile);
    return handler.match(text).hasMatch() && !QRegularExpression(QStringLiteral(R"(\bexport\s+default\b)")).match(text).hasMatch();
}

WebRouteSet solidStart(const QString &dir)
{
    const QString rel = QStringLiteral("src/routes");
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        QStringList parts = file.split(QLatin1Char('/'));
        const QFileInfo fi(parts.last());
        if (!kPageExts.contains(fi.suffix()) || testFile(file))
            continue;
        parts.last() = fi.completeBaseName();
        QStringList segments, groups;
        for (int i = 0; i < parts.size(); ++i) {
            const QString &p = parts.at(i);
            if (isGroup(p))
                groups << p; // a group folder, or "(home).tsx" naming an index
            else if (!(i == parts.size() - 1 && p == QLatin1String("index")))
                segments << p;
        }
        const QString where = rel + QLatin1Char('/') + file;
        c.add(makeRoute(segments, where, serverHandlerOnly(dir + QLatin1Char('/') + where) ? WebRoute::Kind::Api : WebRoute::Kind::Page, groups));
    }
    return {QStringLiteral("SolidStart"), rel, false, c.take()};
}

WebRouteSet qwikCity(const QString &dir)
{
    const QString rel = QStringLiteral("src/routes");
    Collector c;
    for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
        const QStringList parts = file.split(QLatin1Char('/'));
        const QFileInfo fi(parts.last());
        if (fi.completeBaseName() != QLatin1String("index") || !kPageExts.contains(fi.suffix()))
            continue;
        QStringList segments, groups;
        for (int i = 0; i < parts.size() - 1; ++i)
            (isGroup(parts.at(i)) ? groups : segments) << parts.at(i);
        const QString where = rel + QLatin1Char('/') + file;
        c.add(makeRoute(segments, where, serverHandlerOnly(dir + QLatin1Char('/') + where) ? WebRoute::Kind::Api : WebRoute::Kind::Page, groups));
    }
    return {QStringLiteral("Qwik City"), rel, false, c.take()};
}

WebRouteSet gatsby(const QString &dir)
{
    static const QRegularExpression collection(QStringLiteral(R"(\{[^}]*?\.?(\w+)\})")); // {Product.slug} → [slug]
    Collector c;
    for (const auto &[rel, api] : {std::pair<QString, bool>{QStringLiteral("src/pages"), false}, std::pair<QString, bool>{QStringLiteral("src/api"), true}}) {
        for (const QString &file : walk(dir + QLatin1Char('/') + rel)) {
            QStringList parts = file.split(QLatin1Char('/'));
            const QFileInfo fi(parts.last());
            if (!QStringList{QStringLiteral("js"), QStringLiteral("jsx"), QStringLiteral("ts"), QStringLiteral("tsx")}.contains(fi.suffix()) || testFile(file))
                continue;
            parts.last() = fi.completeBaseName();
            if (std::any_of(parts.cbegin(), parts.cend(), [](const QString &p) { return p.startsWith(QLatin1Char('_')); }))
                continue;
            if (parts.last() == QLatin1String("index"))
                parts.removeLast();
            for (QString &p : parts)
                p.replace(collection, QStringLiteral("[\\1]"));
            if (api)
                parts.prepend(QStringLiteral("api"));
            c.add(makeRoute(parts, rel + QLatin1Char('/') + file, api ? WebRoute::Kind::Api : WebRoute::Kind::Page, {}));
        }
    }
    return {QStringLiteral("Gatsby"), QStringLiteral("src/pages"), false, c.take()};
}

// --- plain HTML ------------------------------------------------------------------------------------------------------

WebRouteSet htmlFiles(const QString &dir)
{
    Collector c;
    for (const QString &file : walk(dir)) {
        if (!file.endsWith(QLatin1String(".html")) && !file.endsWith(QLatin1String(".htm")))
            continue;
        QString url = file.startsWith(QLatin1String("public/")) ? file.mid(7) : file; // Vite serves public/ at the root
        if (QFileInfo(url).fileName() == QLatin1String("index.html"))
            url.chop(10);
        WebRoute r;
        r.path = QLatin1Char('/') + url;
        r.file = file;
        c.add(r);
    }
    return {QStringLiteral("HTML files"), QString(), false, c.take()};
}

} // namespace

namespace WebRoutes {

QList<WebRouteSet> scan(const QString &dir)
{
    const QSet<QString> deps = dependencies(dir);
    auto has = [&deps](const char *name) { return deps.contains(QLatin1String(name)); };
    QList<WebRouteSet> sets;
    if (has("next"))
        sets = nextJs(dir);
    else if (has("nuxt"))
        sets << nuxt(dir);
    else if (has("@sveltejs/kit"))
        sets << svelteKit(dir);
    else if (has("astro"))
        sets << astro(dir);
    else if (has("@react-router/dev") || has("@remix-run/dev"))
        sets << remix(dir, has("@react-router/dev"));
    else if (has("@solidjs/start"))
        sets << solidStart(dir);
    else if (has("@builder.io/qwik-city"))
        sets << qwikCity(dir);
    else if (has("gatsby"))
        sets << gatsby(dir);
    else if (has("@tanstack/react-router") || has("@tanstack/solid-router") || has("@tanstack/vue-router") || has("@tanstack/react-start")
             || has("@tanstack/solid-start")) {
        const WebRouteSet t = tanstack(dir);
        if (!t.routes.isEmpty())
            sets << t; // otherwise routes made with createRoute in code
    }
    if (!sets.isEmpty())
        return sets;

    // A single-page app: routes declared in code.
    WebRouteSet code = codeRoutes(dir);
    static const QList<QPair<const char *, const char *>> routers{
        {"react-router-dom", "React Router"}, {"react-router", "React Router"},   {"vue-router", "Vue Router"},
        {"@angular/router", "Angular Router"}, {"@solidjs/router", "Solid Router"}, {"wouter", "wouter"},
        {"wouter-preact", "wouter"},          {"preact-iso", "preact-iso"},       {"preact-router", "Preact Router"},
        {"@tanstack/react-router", "TanStack Router"}, {"@tanstack/vue-router", "TanStack Router"}, {"@tanstack/solid-router", "TanStack Router"}};
    for (const auto &[dep, name] : routers)
        if (has(dep)) {
            code.source = QLatin1String(name) + QStringLiteral(" (in code)");
            break;
        }
    if (code.source.isEmpty() && !code.routes.isEmpty())
        code.source = QStringLiteral("Routes in code");
    if (!code.source.isEmpty())
        return {code};

    const WebRouteSet html = htmlFiles(dir);
    if (!html.routes.isEmpty())
        return {html};
    return {};
}

// "[id]", "[[id]]", "[...rest]", "[[...rest]]" anywhere in a segment.
static const QRegularExpression &paramToken()
{
    static const QRegularExpression re(QStringLiteral(R"(\[\[\.\.\.([^\[\]]+)\]\]|\[\[([^\[\]]+)\]\]|\[\.\.\.([^\[\]]+)\]|\[([^\[\]]+)\])"));
    return re;
}

static Param paramOf(const QRegularExpressionMatch &m)
{
    Param p;
    if (!m.captured(1).isNull())
        p = {m.captured(1), true, true};
    else if (!m.captured(2).isNull())
        p = {m.captured(2), true, false};
    else if (!m.captured(3).isNull())
        p = {m.captured(3), false, true};
    else
        p = {m.captured(4), false, false};
    return p;
}

QRegularExpression regex(const QString &path)
{
    QString re;
    for (const QString &seg : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        const QRegularExpressionMatch whole = paramToken().match(seg);
        if (whole.hasMatch() && whole.capturedLength() == seg.size()) {
            const Param p = paramOf(whole);
            const QString body = p.rest ? QStringLiteral("/.+") : QStringLiteral("/[^/]+");
            re += p.optional ? QStringLiteral("(?:") + body + QStringLiteral(")?") : body;
            continue;
        }
        QString part;
        int last = 0;
        auto it = paramToken().globalMatch(seg);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            part += QRegularExpression::escape(seg.mid(last, m.capturedStart() - last));
            part += paramOf(m).rest ? QStringLiteral(".+") : QStringLiteral("[^/]+");
            last = int(m.capturedEnd());
        }
        part += QRegularExpression::escape(seg.mid(last));
        re += QLatin1Char('/') + part;
    }
    return QRegularExpression(QLatin1Char('^') + re + QStringLiteral("/?$"), QRegularExpression::CaseInsensitiveOption);
}

QList<Param> params(const QString &path)
{
    QList<Param> out;
    auto it = paramToken().globalMatch(path);
    while (it.hasNext())
        out << paramOf(it.next());
    return out;
}

QString fill(const QString &path, const QHash<QString, QString> &values)
{
    QStringList out;
    for (const QString &seg : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        QString part;
        int last = 0;
        bool dropped = false;
        auto it = paramToken().globalMatch(seg);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const Param p = paramOf(m);
            part += seg.mid(last, m.capturedStart() - last);
            last = int(m.capturedEnd());
            QString value = values.value(p.name).trimmed();
            while (value.startsWith(QLatin1Char('/')))
                value.remove(0, 1);
            while (value.endsWith(QLatin1Char('/')))
                value.chop(1);
            if (value.isEmpty()) {
                if (!p.optional)
                    return {};
                dropped = m.capturedLength() == seg.size();
                continue;
            }
            QStringList pieces;
            for (const QString &piece : p.rest ? value.split(QLatin1Char('/'), Qt::SkipEmptyParts) : QStringList{value})
                pieces << QString::fromUtf8(QUrl::toPercentEncoding(piece));
            part += pieces.join(QLatin1Char('/'));
        }
        part += seg.mid(last);
        if (!dropped)
            out << part;
    }
    QString url = QLatin1Char('/') + out.join(QLatin1Char('/'));
    if (path.endsWith(QLatin1Char('/')) && !url.endsWith(QLatin1Char('/')))
        url += QLatin1Char('/');
    return url;
}

const WebRoute *match(const QList<WebRouteSet> &sets, const QString &urlPath, const WebRouteSet **set)
{
    QString path = urlPath.isEmpty() ? QStringLiteral("/") : urlPath;
    if (path.size() > 1 && path.endsWith(QLatin1Char('/')))
        path.chop(1);
    for (int pass = 0; pass < 2; ++pass)
        for (const WebRouteSet &s : sets)
            for (const WebRoute &r : s.routes)
                if (pass == 0 ? r.path.compare(path, Qt::CaseInsensitive) == 0
                              : r.path.contains(QLatin1Char('[')) && regex(r.path).match(path).hasMatch()) {
                    if (set)
                        *set = &s;
                    return &r;
                }
    return nullptr;
}

QString blankComments(const QString &text)
{
    return withoutComments(text);
}

} // namespace WebRoutes
