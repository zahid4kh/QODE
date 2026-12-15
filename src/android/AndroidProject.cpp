#include "android/AndroidProject.h"

#include "editor/TextEncoding.h"
#include "platform/Platform.h"
#include "project/VersionCatalog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

namespace {

QString readRaw(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return TextEncoding::decode(f.read(1024 * 1024)).text;
}

// The text with its comments blanked (newlines and offsets kept). Strings are left as they are: "…", """…""" and
// '…' (Groovy strings, Kotlin chars), so a "//" in a URL or a '/*' in a string is not taken for a comment.
QString stripComments(const QString &text)
{
    QString out = text;
    const int n = out.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = out.at(i);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            if (out.mid(i, 3) == QString(3, c)) { // """raw""" / '''groovy'''
                const int end = out.indexOf(QString(3, c), i + 3);
                i = end < 0 ? n : end + 2;
                continue;
            }
            for (++i; i < n && out.at(i) != c && out.at(i) != QLatin1Char('\n'); ++i)
                if (out.at(i) == QLatin1Char('\\'))
                    ++i;
            continue;
        }
        if (c != QLatin1Char('/') || i + 1 >= n)
            continue;
        if (out.at(i + 1) == QLatin1Char('/')) {
            while (i < n && out.at(i) != QLatin1Char('\n'))
                out[i++] = QLatin1Char(' ');
        } else if (out.at(i + 1) == QLatin1Char('*')) {
            const int end = out.indexOf(QStringLiteral("*/"), i + 2);
            const int stop = end < 0 ? n : end + 2;
            for (; i < stop; ++i)
                if (out.at(i) != QLatin1Char('\n'))
                    out[i] = QLatin1Char(' ');
            --i;
        }
    }
    return out;
}

int lineAt(const QString &text, qsizetype pos)
{
    return int(QStringView(text).left(pos).count(QLatin1Char('\n'))) + 1;
}

// Index of the bracket that closes the one at `open` ('(' / '{' / '['), skipping strings; -1 when unbalanced.
qsizetype matching(const QString &t, qsizetype open)
{
    const QChar o = t.at(open);
    const QChar c = o == QLatin1Char('(') ? QLatin1Char(')') : o == QLatin1Char('{') ? QLatin1Char('}') : QLatin1Char(']');
    int depth = 0;
    for (qsizetype i = open; i < t.size(); ++i) {
        const QChar ch = t.at(i);
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            for (++i; i < t.size() && t.at(i) != ch && t.at(i) != QLatin1Char('\n'); ++i)
                if (t.at(i) == QLatin1Char('\\'))
                    ++i;
        } else if (ch == o) {
            ++depth;
        } else if (ch == c && --depth == 0) {
            return i;
        }
    }
    return -1;
}

// The expression at the start of `s`, up to a bracket it did not open (`minSdk 19 }`, `version = release(26) }`).
QString cutExpr(const QString &s)
{
    int depth = 0;
    QChar quote;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
        } else if (c == QLatin1Char('(') || c == QLatin1Char('{') || c == QLatin1Char('[')) {
            ++depth;
        } else if (c == QLatin1Char(')') || c == QLatin1Char('}') || c == QLatin1Char(']')) {
            if (--depth < 0)
                return s.left(i).trimmed();
        }
    }
    return s.trimmed();
}

// "(x)" -> "x", repeatedly, when the outer parentheses belong together.
QString unwrap(QString s)
{
    s = s.trimmed();
    while (s.startsWith(QLatin1Char('(')) && matching(s, 0) == s.size() - 1)
        s = s.mid(1, s.size() - 2).trimmed();
    return s;
}

QRegularExpression rx(const QString &pattern)
{
    return QRegularExpression(pattern, QRegularExpression::MultilineOption);
}

struct Stamp {
    QDateTime modified;
    qint64 size = -1;
    bool operator==(const Stamp &o) const { return modified == o.modified && size == o.size; }
};

Stamp stampOf(const QString &path)
{
    const QFileInfo fi(path);
    return fi.exists() ? Stamp{fi.lastModified(), fi.size()} : Stamp{};
}

struct CacheEntry {
    QHash<QString, Stamp> stamps;
    AndroidProject project;
};

QHash<QString, CacheEntry> &cache()
{
    static QHash<QString, CacheEntry> c;
    return c;
}

AndroidProject::Kind classify(const QString &id, bool *ok)
{
    *ok = true;
    if (id == QLatin1String("com.android.application"))
        return AndroidProject::Kind::Application;
    if (id == QLatin1String("com.android.library"))
        return AndroidProject::Kind::Library;
    if (id == QLatin1String("com.android.test"))
        return AndroidProject::Kind::Test;
    if (id == QLatin1String("com.android.dynamic-feature"))
        return AndroidProject::Kind::DynamicFeature;
    if (id == QLatin1String("com.android.kotlin.multiplatform.library"))
        return AndroidProject::Kind::KmpLibrary;
    // Convention plugins (build-logic): "nowinandroid.android.application.compose", "android-library", the accessor
    // "android.application" when there is no catalog.
    static const QRegularExpression conv(QStringLiteral(R"((?:^|[.\-])android[.\-](application|library|test|dynamic[.\-]feature|kmp[.\-]library)(?:[.\-]|$))"));
    const auto m = conv.match(id);
    if (m.hasMatch()) {
        const QString k = m.captured(1);
        if (k == QLatin1String("application"))
            return AndroidProject::Kind::Application;
        if (k == QLatin1String("library"))
            return AndroidProject::Kind::Library;
        if (k == QLatin1String("test"))
            return AndroidProject::Kind::Test;
        if (k.startsWith(QLatin1String("dynamic")))
            return AndroidProject::Kind::DynamicFeature;
        return AndroidProject::Kind::KmpLibrary;
    }
    *ok = false;
    return AndroidProject::Kind::Application;
}

QString capitalized(const QString &s)
{
    return s.isEmpty() ? s : s.left(1).toUpper() + s.mid(1);
}

// One named entry of a domain object block (buildTypes { … } / productFlavors { … }): Kotlin getByName("x") / create /
// register / maybeCreate / named, or `x { … }` (Groovy, and debug / release in Kotlin). `body` is the entry's own
// { … } with its offset in the file; empty for a call without a block.
struct Entry {
    QString name;
    qsizetype pos = 0;      // offset of the name in the file
    qsizetype bodyFrom = 0; // offset of its '{' (0 / 0: no body)
    qsizetype bodyTo = 0;   // offset of its '}'
};

QList<Entry> blockEntries(const QString &t, qsizetype open)
{
    QList<Entry> out;
    const qsizetype close = matching(t, open);
    if (close < 0)
        return out;
    static const QRegularExpression call(QStringLiteral(R"re((?:getByName|create|register|maybeCreate|named)\s*\(\s*["']([\w\-]+)["']\s*\)(?:\s*\.configure)?\s*(\{)?)re"));
    static const QRegularExpression ident(QStringLiteral(R"(([A-Za-z_]\w*)\s*\{)"));
    static const QSet<QString> notNames = {QStringLiteral("all"), QStringLiteral("configureEach"), QStringLiteral("each"), QStringLiteral("forEach"),
                                           QStringLiteral("whenObjectAdded"), QStringLiteral("matching"), QStringLiteral("withType"),
                                           QStringLiteral("if"), QStringLiteral("else"), QStringLiteral("for"), QStringLiteral("when"),
                                           QStringLiteral("apply"), QStringLiteral("also"), QStringLiteral("run"), QStringLiteral("let"),
                                           QStringLiteral("with"), QStringLiteral("try"), QStringLiteral("catch"), QStringLiteral("finally")};
    int depth = 0;
    for (qsizetype i = open + 1; i < close; ++i) {
        const QChar c = t.at(i);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            for (++i; i < close && t.at(i) != c && t.at(i) != QLatin1Char('\n'); ++i)
                if (t.at(i) == QLatin1Char('\\'))
                    ++i;
            continue;
        }
        if (c == QLatin1Char('(') || c == QLatin1Char('{') || c == QLatin1Char('[')) {
            ++depth;
            continue;
        }
        if (c == QLatin1Char(')') || c == QLatin1Char('}') || c == QLatin1Char(']')) {
            --depth;
            continue;
        }
        if (depth != 0 || !c.isLetter() || (i > 0 && (t.at(i - 1).isLetterOrNumber() || t.at(i - 1) == QLatin1Char('_') || t.at(i - 1) == QLatin1Char('.'))))
            continue;
        Entry e;
        qsizetype brace = -1, end = -1;
        const auto mc = call.match(t, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
        if (mc.hasMatch()) {
            e.name = mc.captured(1);
            e.pos = mc.capturedStart(1);
            brace = mc.capturedStart(2);
            end = mc.capturedEnd();
        } else {
            const auto mi = ident.match(t, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (!mi.hasMatch() || notNames.contains(mi.captured(1))) {
                while (i + 1 < close && (t.at(i + 1).isLetterOrNumber() || t.at(i + 1) == QLatin1Char('_')))
                    ++i; // the rest of this word
                continue;
            }
            e.name = mi.captured(1);
            e.pos = i;
            brace = mi.capturedEnd() - 1;
            end = mi.capturedEnd();
        }
        if (brace >= 0) {
            const qsizetype bodyEnd = matching(t, brace);
            if (bodyEnd < 0 || bodyEnd > close)
                break;
            e.bodyFrom = brace;
            e.bodyTo = bodyEnd;
            end = bodyEnd + 1;
        }
        out << e;
        i = end - 1;
    }
    return out;
}

// Offsets of the '{' of every `name {` block in the text.
QList<qsizetype> blocksNamed(const QString &t, const QString &name)
{
    QList<qsizetype> out;
    if (!t.contains(name))
        return out;
    const QRegularExpression re(QStringLiteral(R"((?<![\w.])%1\s*\{)").arg(name));
    for (auto it = re.globalMatch(t); it.hasNext();)
        out << it.next().capturedEnd() - 1;
    return out;
}

// The variants of a module with the flavors and build type each is made of.
struct Combo {
    QString name, buildType;
    QStringList flavors; // dimension order
};

QList<Combo> combos(const AndroidProject::Module &m)
{
    QList<QStringList> groups;
    QStringList dims = m.dimensions;
    for (const AndroidProject::Flavor &f : m.flavors)
        if (!dims.contains(f.dimension))
            dims << f.dimension;
    for (const QString &d : std::as_const(dims)) {
        QStringList g;
        for (const AndroidProject::Flavor &f : m.flavors)
            if (f.dimension == d)
                g << f.name;
        if (!g.isEmpty())
            groups << g;
    }
    QList<QStringList> product{{}};
    for (const QStringList &g : std::as_const(groups)) {
        QList<QStringList> next;
        for (const QStringList &prefix : std::as_const(product))
            for (const QString &f : g)
                next << (QStringList(prefix) << f);
        product = next;
    }
    QList<Combo> out;
    for (const QStringList &fl : std::as_const(product))
        for (const AndroidProject::BuildType &bt : m.buildTypes) {
            Combo c;
            c.flavors = fl;
            c.buildType = bt.name;
            QStringList parts = fl;
            parts << bt.name;
            c.name = parts.first();
            for (int i = 1; i < parts.size(); ++i)
                c.name += capitalized(parts.at(i));
            out << c;
        }
    return out;
}

// A class name from the manifest, fully qualified: ".MainActivity" and "MainActivity" go below the namespace.
QString qualified(const QString &name, const QString &ns)
{
    if (ns.isEmpty())
        return name.startsWith(QLatin1Char('.')) ? name.mid(1) : name;
    if (name.startsWith(QLatin1Char('.')))
        return ns + name;
    if (!name.contains(QLatin1Char('.')))
        return ns + QLatin1Char('.') + name;
    return name;
}

int rank(AndroidProject::Kind k)
{
    switch (k) {
    case AndroidProject::Kind::Application: return 0;
    case AndroidProject::Kind::DynamicFeature: return 1;
    case AndroidProject::Kind::Test: return 2;
    case AndroidProject::Kind::Library: return 3;
    case AndroidProject::Kind::KmpLibrary: return 4;
    }
    return 5;
}

} // namespace

// Reads one build. Every file it opens is stamped, so detect() knows when the cached answer is stale.
class AndroidProjectReader
{
public:
    explicit AndroidProjectReader(const QString &root) : m_root(QDir::cleanPath(root)) {}

    AndroidProject read();
    QHash<QString, Stamp> stamps() const { return m_stamps; }

private:
    QString text(const QString &path); // comments stripped (raw for .properties / .toml); "" when missing
    QString buildFile(const QString &dir);
    QString catalog(const QString &name);
    QString settingsFile();

    struct PluginRef {
        QString id; // the plugin id (the catalog's, for an alias)
        JvmTools::Found where;
        JvmTools::Found version; // `version "…"` on the same reference, or the catalog's
    };
    QList<PluginRef> plugins(const QString &file, bool includeApplyFalse);

    JvmTools::Found resolve(const QString &expr, const QString &file, int line, int depth = 0);
    JvmTools::Found lookupName(const QString &name, int depth);
    JvmTools::Found field(const QString &file, const QStringList &names, const QString &blockName = QString(),
                          int *extension = nullptr);
    JvmTools::Found assignment(const QString &file, qsizetype from, qsizetype to, const QStringList &names);
    void readModule(AndroidProject::Module &m);
    void readVariants(AndroidProject::Module &m);
    void readManifest(AndroidProject::Module &m);
    JvmTools::Found findAgp(const QStringList &moduleFiles);

    QString m_root;
    QHash<QString, Stamp> m_stamps;
    QHash<QString, QString> m_texts;
    QStringList m_conventionFiles; // root build + buildSrc / build-logic / included builds: sources and build files
    QStringList m_definitionFiles;  // where `val x = 35` / ext { x = 35 } may be: root + settings + convention files
};

QString AndroidProjectReader::text(const QString &path)
{
    if (path.isEmpty())
        return {};
    auto it = m_texts.constFind(path);
    if (it != m_texts.constEnd())
        return *it;
    m_stamps.insert(path, stampOf(path));
    const QString raw = readRaw(path);
    const bool plain = path.endsWith(QLatin1String(".properties")) || path.endsWith(QLatin1String(".toml"));
    const QString t = plain ? raw : stripComments(raw);
    m_texts.insert(path, t);
    return t;
}

QString AndroidProjectReader::buildFile(const QString &dir)
{
    for (const char *name : {"build.gradle.kts", "build.gradle"}) {
        const QString p = dir + QLatin1Char('/') + QLatin1String(name);
        m_stamps.insert(p, stampOf(p)); // a build file that appears later invalidates the cache
        if (QFileInfo::exists(p))
            return p;
    }
    return {};
}

QString AndroidProjectReader::settingsFile()
{
    for (const char *name : {"settings.gradle.kts", "settings.gradle"}) {
        const QString p = m_root + QLatin1Char('/') + QLatin1String(name);
        m_stamps.insert(p, stampOf(p));
        if (QFileInfo::exists(p))
            return p;
    }
    return {};
}

QString AndroidProjectReader::catalog(const QString &name)
{
    const QString file = VersionCatalog::fileFor(m_root, name);
    if (!file.isEmpty())
        m_stamps.insert(file, stampOf(file));
    return file;
}

QList<AndroidProjectReader::PluginRef> AndroidProjectReader::plugins(const QString &file, bool includeApplyFalse)
{
    QList<PluginRef> out;
    const QString t = text(file);
    if (t.isEmpty())
        return out;
    auto applyFalse = [&t](qsizetype from) {
        const qsizetype eol = t.indexOf(QLatin1Char('\n'), from);
        static const QRegularExpression re(QStringLiteral(R"(\bapply\s*\(?\s*false)"));
        return re.match(t.mid(from, eol < 0 ? -1 : eol - from)).hasMatch();
    };
    auto versionAfter = [&](qsizetype from) -> JvmTools::Found {
        const qsizetype eol = t.indexOf(QLatin1Char('\n'), from);
        const QString rest = t.mid(from, eol < 0 ? -1 : eol - from);
        static const QRegularExpression re(QStringLiteral(R"re(^\s*\)?\s*version\s*\(?\s*("[^"\n]*"|'[^'\n]*'|[\w.$]+(?:\(\))?))re"));
        const auto m = re.match(rest);
        if (!m.hasMatch())
            return {};
        return resolve(m.captured(1), file, lineAt(t, from + m.capturedStart(1)));
    };
    // id("x") / id 'x' / apply plugin: 'x' / apply(plugin = "x")
    static const QRegularExpression byId(QStringLiteral(R"re((?<![\w.])(?:id\s*\(?\s*|apply\s*\(?\s*plugin\s*[:=]\s*)["']([\w.\-]+)["']\s*\)?)re"));
    for (auto it = byId.globalMatch(t); it.hasNext();) {
        const auto m = it.next();
        if (!includeApplyFalse && applyFalse(m.capturedEnd()))
            continue;
        PluginRef r;
        r.id = m.captured(1);
        r.where = {r.id, file, lineAt(t, m.capturedStart(1))};
        r.version = versionAfter(m.capturedEnd());
        out << r;
    }
    // alias(libs.plugins.android.application) / id(libs.plugins.x.get().pluginId)
    static const QRegularExpression byAlias(QStringLiteral(R"re((?<![\w.])(?:alias|id)\s*\(\s*(\w+)\.plugins\.([\w.]+?)(?:\.get\(\)\.pluginId)?\s*\))re"));
    for (auto it = byAlias.globalMatch(t); it.hasNext();) {
        const auto m = it.next();
        if (!includeApplyFalse && applyFalse(m.capturedEnd()))
            continue;
        PluginRef r;
        const QString toml = catalog(m.captured(1));
        const VersionCatalog::Item item = toml.isEmpty() ? VersionCatalog::Item() : VersionCatalog::plugin(toml, m.captured(2));
        r.id = item.isValid() && !item.id.isEmpty() ? item.id : m.captured(2);
        r.where = {m.captured(1) + QStringLiteral(".plugins.") + m.captured(2), file, lineAt(t, m.capturedStart(1))};
        if (item.isValid() && !item.version.isEmpty())
            r.version = {item.version, toml, item.versionLine};
        out << r;
    }
    return out;
}

// A value as a build script writes it, followed to the number or string it stands for.
JvmTools::Found AndroidProjectReader::resolve(const QString &exprIn, const QString &file, int line, int depth)
{
    if (depth > 4)
        return {};
    QString e = unwrap(cutExpr(exprIn));
    // Conversions that do not change the value: .toInt(), .get(), as String, Integer.parseInt(…), .toInteger() …
    static const QRegularExpression tail(QStringLiteral(R"((?:\.(?:get|toInt|toInteger|toString|orNull|getOrNull)\(\)|\.orNull|!!|\s+as\s+\w+\??|\.map\s*\{[^}]*\}|\.toInt\s*\(\s*\)))"
                                                        R"(\s*$)"));
    static const QRegularExpression parse(QStringLiteral(R"(^(?:Integer\.parseInt|Integer\.valueOf|java\.lang\.Integer\.parseInt)\s*\((.*)\)$)"));
    for (int guard = 0; guard < 8; ++guard) {
        const QString before = e;
        e = unwrap(e.remove(tail));
        const auto p = parse.match(e);
        if (p.hasMatch())
            e = unwrap(p.captured(1));
        if (e == before)
            break;
    }
    if (e.isEmpty())
        return {};

    static const QRegularExpression number(QStringLiteral(R"(^\d+(?:\.\d+)*$)"));
    if (number.match(e).hasMatch())
        return {e, file, line};

    if ((e.startsWith(QLatin1Char('"')) || e.startsWith(QLatin1Char('\''))) && e.size() >= 2 && e.endsWith(e.at(0))) {
        QString inner = e.mid(1, e.size() - 2);
        static const QRegularExpression template_(QStringLiteral(R"(^\$\{?\s*([\w.]+?)(?:\.get\(\))?\s*\}?$)"));
        const auto t = template_.match(inner);
        if (t.hasMatch())
            return resolve(t.captured(1), file, line, depth + 1);
        static const QRegularExpression androidN(QStringLiteral(R"(^android-(\d+(?:\.\d+)?)$)"));
        const auto a = androidN.match(inner);
        if (a.hasMatch())
            inner = a.captured(1);
        return {inner, file, line};
    }

    // libs.versions.compileSdk (a catalog's [versions] entry)
    static const QRegularExpression catalogVersion(QStringLiteral(R"(^(\w+)\.versions\.([\w.]+)$)"));
    auto cv = catalogVersion.match(e);
    if (cv.hasMatch()) {
        const QString toml = catalog(cv.captured(1));
        const VersionCatalog::Item item = toml.isEmpty() ? VersionCatalog::Item() : VersionCatalog::version(toml, cv.captured(2));
        if (item.isValid())
            return {item.version, toml, item.versionLine};
        return {};
    }

    // property("x"), findProperty("x"), providers.gradleProperty("x"), extra["x"], rootProject.ext["x"], ext.get("x")
    static const QRegularExpression named(QStringLiteral(R"re((?:property|findProperty|gradleProperty|getProperty|get)\s*\(\s*["']([\w.\-]+)["']\s*\)|(?:extra|ext|properties)\s*\[\s*["']([\w.\-]+)["']\s*\])re"));
    const auto n = named.match(e);
    if (n.hasMatch())
        return lookupName(n.captured(1).isEmpty() ? n.captured(2) : n.captured(1), depth + 1);

    // rootProject.ext.compileSdk, Versions.compileSdk, AppConfig.COMPILE_SDK, compileSdkVersion
    static const QRegularExpression ident(QStringLiteral(R"(^[A-Za-z_][\w]*(?:\.[A-Za-z_][\w]*)*$)"));
    if (ident.match(e).hasMatch())
        return lookupName(e.mid(e.lastIndexOf(QLatin1Char('.')) + 1), depth + 1);
    return {};
}

// Where a name gets its value: gradle.properties, then `val name = …` / ext / extra definitions in the root build,
// the settings file and the convention plugins (buildSrc, build-logic).
JvmTools::Found AndroidProjectReader::lookupName(const QString &name, int depth)
{
    if (depth > 4 || name.isEmpty())
        return {};
    const QString esc = QRegularExpression::escape(name);
    const QString props = m_root + QStringLiteral("/gradle.properties");
    const QString pt = text(props);
    if (!pt.isEmpty()) {
        const auto m = rx(QStringLiteral(R"(^[ \t]*%1[ \t]*[=:][ \t]*(.*?)[ \t\r]*$)").arg(esc)).match(pt);
        if (m.hasMatch())
            return {m.captured(1), props, lineAt(pt, m.capturedStart(1))};
    }
    const QList<QRegularExpression> definitions = {
        rx(QStringLiteral(R"((?<![\w.])(?:const\s+)?(?:val|var|def)\s+%1\b(?:\s*:\s*[\w<>?]+)?\s*=\s*([^\n;]+))").arg(esc)),
        rx(QStringLiteral(R"((?<![\w.])val\s+%1\b(?:\s*:\s*[\w<>?]+)?\s+by\s+extra\s*\(\s*([^\n;]+)\))").arg(esc)),
        rx(QStringLiteral(R"((?<!\w)(?:ext|extra)\s*\.\s*%1\s*=\s*([^\n;]+))").arg(esc)),
        rx(QStringLiteral(R"re((?<!\w)(?:ext|extra)\s*\[\s*["']%1["']\s*\]\s*=\s*([^\n;]+))re").arg(esc)),
        rx(QStringLiteral(R"re((?<!\w)set\s*\(\s*["']%1["']\s*,\s*([^\n;]+)\))re").arg(esc)),
        rx(QStringLiteral(R"re(["']%1["']\s+to\s+([^\n,;)]+))re").arg(esc)),
        rx(QStringLiteral(R"re((?<![\w.])%1\s*:\s*(\d[\w.]*|"[^"\n]*"|'[^'\n]*'))re").arg(esc)), // Groovy map: [compileSdk: 34]
        rx(QStringLiteral(R"(^[ \t]*%1\s*=\s*([^\n;]+))").arg(esc)),                             // inside ext { } / an object
    };
    for (const QString &f : std::as_const(m_definitionFiles)) {
        const QString t = text(f);
        if (t.isEmpty() || !t.contains(name))
            continue;
        for (const QRegularExpression &re : definitions) {
            const auto m = re.match(t);
            if (!m.hasMatch())
                continue;
            const JvmTools::Found v = resolve(m.captured(1), f, lineAt(t, m.capturedStart(1)), depth + 1);
            if (!v.isEmpty())
                return v;
        }
    }
    return {};
}

// The first assignment of one of `names` in a build file: `name = X`, `name X` (Groovy), `name(X)`, `name.set(X)`;
// with `blockName`, also `blockName { version = release(36) { minorApiLevel = 1 } }` (AGP 9's compileSdk / minSdk).
JvmTools::Found AndroidProjectReader::field(const QString &file, const QStringList &names, const QString &blockName, int *extension)
{
    const QString t = text(file);
    if (t.isEmpty())
        return {};
    if (!blockName.isEmpty() && t.contains(blockName)) {
        static QHash<QString, QRegularExpression> blocks;
        if (!blocks.contains(blockName))
            blocks.insert(blockName, QRegularExpression(QStringLiteral(R"((?<![\w.])%1\s*\{)").arg(blockName)));
        for (auto it = blocks.value(blockName).globalMatch(t); it.hasNext();) {
            const auto m = it.next();
            const qsizetype open = m.capturedEnd() - 1, close = matching(t, open);
            if (close < 0)
                continue;
            const QString body = t.mid(open, close - open + 1);
            static const QRegularExpression release(QStringLiteral(R"(\bversion\s*=\s*release\s*\()"));
            static const QRegularExpression preview(QStringLiteral(R"re(\bversion\s*=\s*preview\s*\(\s*["']([\w.\-]+)["'])re"));
            static const QRegularExpression minor(QStringLiteral(R"(\bminorApiLevel\s*=\s*(\d+))"));
            static const QRegularExpression ext(QStringLiteral(R"(\b(?:sdkExtension|extension)\s*=\s*(\d+))"));
            const auto r = release.match(body);
            if (r.hasMatch()) {
                const qsizetype po = r.capturedEnd() - 1, pc = matching(body, po);
                if (pc < 0)
                    continue;
                const qsizetype argPos = open + po + 1;
                JvmTools::Found v = resolve(body.mid(po + 1, pc - po - 1), file, lineAt(t, argPos));
                const auto mi = minor.match(body, pc);
                if (!v.isEmpty() && mi.hasMatch() && mi.captured(1) != QLatin1String("0") && !v.value.contains(QLatin1Char('.')))
                    v.value += QLatin1Char('.') + mi.captured(1);
                const auto ex = ext.match(body, pc);
                if (extension && ex.hasMatch())
                    *extension = ex.captured(1).toInt();
                if (!v.isEmpty())
                    return v;
            }
            const auto p = preview.match(body);
            if (p.hasMatch())
                return {p.captured(1), file, lineAt(t, open + p.capturedStart(1))};
        }
    }
    return assignment(file, 0, t.size(), names);
}

// The first assignment of one of `names` between two offsets of a build file: `name = X`, `name X` (Groovy), `name(X)`,
// `name.set(X)`.
JvmTools::Found AndroidProjectReader::assignment(const QString &file, qsizetype from, qsizetype to, const QStringList &names)
{
    const QString t = text(file);
    for (const QString &name : names) {
        if (!t.contains(name))
            continue;
        const QRegularExpression re(QStringLiteral(R"((?<![\w])%1(\s*=|\s*\.set\s*\(|\s*\(|[ \t]+)\s*([^\n;]*))").arg(name));
        for (auto it = re.globalMatch(t, from); it.hasNext();) {
            const auto m = it.next();
            if (m.capturedStart() >= to)
                break;
            QString expr = m.captured(2);
            if (expr.isEmpty() || expr.startsWith(QLatin1Char('{')) || expr.startsWith(QLatin1Char('=')))
                continue;
            if (m.captured(1).contains(QLatin1Char('('))) { // name(X) / name.set(X): up to the closing parenthesis
                const QString call = QLatin1Char('(') + expr;
                const qsizetype close = matching(call, 0);
                if (close < 0)
                    continue;
                expr = call.mid(1, close - 1);
            }
            const JvmTools::Found v = resolve(expr, file, lineAt(t, m.capturedStart(2)));
            if (!v.isEmpty())
                return v;
        }
    }
    return {};
}

void AndroidProjectReader::readModule(AndroidProject::Module &m)
{
    const QString f = m.buildFile;
    const QString t = text(f);
    const QStringList fallback = m_conventionFiles; // values a convention plugin or the root's subprojects { } sets
    auto withFallback = [&](auto get) {
        JvmTools::Found v = get(f);
        for (int i = 0; v.isEmpty() && i < fallback.size(); ++i)
            if (fallback.at(i) != f)
                v = get(fallback.at(i));
        return v;
    };
    m.compileSdk = withFallback([&](const QString &file) {
        int ext = 0;
        JvmTools::Found v = field(file, {QStringLiteral("compileSdk"), QStringLiteral("compileSdkVersion")}, QStringLiteral("compileSdk"), &ext);
        if (v.isEmpty())
            v = field(file, {QStringLiteral("compileSdkPreview")});
        if (!v.isEmpty() && ext > 0)
            m.compileSdkExtension = ext;
        return v;
    });
    if (m.compileSdkExtension == 0 && !m.compileSdk.isEmpty())
        m.compileSdkExtension = field(f, {QStringLiteral("compileSdkExtension")}).value.toInt();
    m.minSdk = withFallback([&](const QString &file) {
        JvmTools::Found v = field(file, {QStringLiteral("minSdk"), QStringLiteral("minSdkVersion")}, QStringLiteral("minSdk"));
        return v.isEmpty() ? field(file, {QStringLiteral("minSdkPreview")}) : v;
    });
    if (m.kind != AndroidProject::Kind::Library && m.kind != AndroidProject::Kind::KmpLibrary)
        m.targetSdk = withFallback([&](const QString &file) {
            JvmTools::Found v = field(file, {QStringLiteral("targetSdk"), QStringLiteral("targetSdkVersion")}, QStringLiteral("targetSdk"));
            return v.isEmpty() ? field(file, {QStringLiteral("targetSdkPreview")}) : v;
        });
    m.namespace_ = field(f, {QStringLiteral("namespace")});
    if (m.isApp()) {
        // defaultConfig's, not a flavor's
        for (qsizetype open : blocksNamed(t, QStringLiteral("defaultConfig")))
            if (m.applicationId.isEmpty())
                m.applicationId = assignment(f, open, matching(t, open), {QStringLiteral("applicationId")});
        if (m.applicationId.isEmpty() && !t.contains(QLatin1String("productFlavors")))
            m.applicationId = field(f, {QStringLiteral("applicationId")});
    }
    m.buildTools = withFallback([&](const QString &file) { return field(file, {QStringLiteral("buildToolsVersion")}); });
    m.ndk = withFallback([&](const QString &file) { return field(file, {QStringLiteral("ndkVersion")}); });
    static const QRegularExpression compose(QStringLiteral(R"(\bcompose\s*(?:=\s*|\s+)true\b)"));
    m.composeFeature = compose.match(t).hasMatch();
    m.compose = m.composeFeature;
    readVariants(m);
    readManifest(m);
}

void AndroidProjectReader::readVariants(AndroidProject::Module &m)
{
    const QString f = m.buildFile;
    const QString t = text(f);
    AndroidProject::BuildType debug;
    debug.name = QStringLiteral("debug");
    debug.debuggable = true;
    AndroidProject::BuildType release;
    release.name = QStringLiteral("release");
    m.buildTypes = {debug, release};
    static const QRegularExpression debuggable(QStringLiteral(R"(\b(?:isDebuggable\s*=\s*|debuggable\s*(?:=\s*)?\(?\s*)(true|false)\b)"));
    static const QRegularExpression minify(QStringLiteral(R"(\b(?:isMinifyEnabled\s*=\s*|minifyEnabled\s*(?:=\s*)?\(?\s*)(true|false)\b)"));
    static const QRegularExpression enable(QStringLiteral(R"(\b(?:enable|isEnable|enabled)\s*(?:=\s*|\s+)(true|false)\b)"));
    static const QRegularExpression scope(QStringLiteral(R"(\bpackageScope\s*(?:=|\+=)?\s*(?:setOf|listOf|mutableSetOf)?\s*[\(\[]([^\)\]]*)[\)\]])"));
    static const QRegularExpression quoted(QStringLiteral(R"(["']([^"']+)["'])"));
    for (qsizetype open : blocksNamed(t, QStringLiteral("buildTypes"))) {
        for (const Entry &e : blockEntries(t, open)) {
            AndroidProject::BuildType *bt = nullptr;
            for (AndroidProject::BuildType &b : m.buildTypes)
                if (b.name == e.name)
                    bt = &b;
            if (!bt) {
                AndroidProject::BuildType b;
                b.name = e.name;
                m.buildTypes << b;
                bt = &m.buildTypes.last();
            }
            if (bt->where.isEmpty())
                bt->where = {e.name, f, lineAt(t, e.pos)};
            if (e.bodyTo > e.bodyFrom) {
                const JvmTools::Found suffix = assignment(f, e.bodyFrom, e.bodyTo, {QStringLiteral("applicationIdSuffix")});
                if (!suffix.isEmpty())
                    bt->applicationIdSuffix = suffix;
                const QString body = t.mid(e.bodyFrom, e.bodyTo - e.bodyFrom);
                const auto d = debuggable.match(body);
                if (d.hasMatch())
                    bt->debuggable = d.captured(1) == QLatin1String("true");
                bt->bodyFrom = e.bodyFrom;
                bt->bodyTo = e.bodyTo;
                const auto mi = minify.match(body);
                if (mi.hasMatch())
                    bt->minify = mi.captured(1) == QLatin1String("true");
                for (qsizetype o : blocksNamed(t, QStringLiteral("optimization"))) {
                    if (o <= e.bodyFrom || o >= e.bodyTo)
                        continue;
                    bt->optimizationBlock = true;
                    const QString ob = t.mid(o, matching(t, o) - o);
                    const auto en = enable.match(ob);
                    if (en.hasMatch() && en.captured(1) == QLatin1String("true"))
                        bt->minify = true;
                    const auto sc = scope.match(ob);
                    if (sc.hasMatch()) {
                        auto it = quoted.globalMatch(sc.captured(1));
                        while (it.hasNext())
                            bt->packageScope << it.next().captured(1);
                    }
                }
            }
        }
    }

    for (qsizetype open : blocksNamed(t, QStringLiteral("productFlavors"))) {
        for (const Entry &e : blockEntries(t, open)) {
            AndroidProject::Flavor fl;
            fl.name = e.name;
            fl.where = {e.name, f, lineAt(t, e.pos)};
            if (e.bodyTo > e.bodyFrom) {
                fl.dimension = assignment(f, e.bodyFrom, e.bodyTo, {QStringLiteral("dimension"), QStringLiteral("setDimension")}).value;
                fl.applicationId = assignment(f, e.bodyFrom, e.bodyTo, {QStringLiteral("applicationId")});
                fl.applicationIdSuffix = assignment(f, e.bodyFrom, e.bodyTo, {QStringLiteral("applicationIdSuffix")});
            }
            bool dup = false;
            for (const AndroidProject::Flavor &o : std::as_const(m.flavors))
                dup = dup || o.name == fl.name;
            if (!dup)
                m.flavors << fl;
        }
    }
    if (m.flavors.isEmpty())
        return;

    // flavorDimensions("a", "b") / flavorDimensions "a", "b" / flavorDimensions += listOf("a") / .add("a") / .addAll(…)
    static const QRegularExpression dimStmt(QStringLiteral(R"((?<![\w.])flavorDimensions\b)"));
    static const QRegularExpression quotedName(QStringLiteral(R"re(["']([\w\-]+)["'])re"));
    for (auto it = dimStmt.globalMatch(t); it.hasNext();) {
        const qsizetype from = it.next().capturedEnd();
        const qsizetype eol = t.indexOf(QLatin1Char('\n'), from);
        const qsizetype paren = t.indexOf(QLatin1Char('('), from);
        qsizetype to = eol < 0 ? t.size() : eol;
        if (paren >= 0 && paren < to) {
            const qsizetype close = matching(t, paren);
            if (close > 0)
                to = qMax(to, close);
        }
        for (auto q = quotedName.globalMatch(t.mid(from, to - from)); q.hasNext();) {
            const QString d = q.next().captured(1);
            if (!m.dimensions.contains(d))
                m.dimensions << d;
        }
    }
    // A flavor without a dimension takes the only one there is (AGP does the same).
    for (AndroidProject::Flavor &fl : m.flavors)
        if (fl.dimension.isEmpty() && m.dimensions.size() == 1)
            fl.dimension = m.dimensions.first();
}

void AndroidProjectReader::readManifest(AndroidProject::Module &m)
{
    const QString t = text(m.buildFile);
    static const QRegularExpression srcFile(QStringLiteral(R"re(\bmanifest\s*\.\s*(?:srcFile|setSrcFile)\s*(?:=\s*)?\(?\s*(?:file\s*\(\s*)?["']([^"'\n]+)["'])re"));
    const auto sm = srcFile.match(t);
    QString file;
    if (sm.hasMatch())
        file = QDir::cleanPath(QDir(m.dir).absoluteFilePath(sm.captured(1)));
    else
        file = m.dir + (m.kind == AndroidProject::Kind::KmpLibrary ? QStringLiteral("/src/androidMain/AndroidManifest.xml")
                                                                   : QStringLiteral("/src/main/AndroidManifest.xml"));
    m.manifest.file = file;
    m_stamps.insert(file, stampOf(file)); // one that appears later invalidates the cache
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly))
        return;

    const QString android = QStringLiteral("http://schemas.android.com/apk/res/android");
    const QString tools = QStringLiteral("http://schemas.android.com/tools");
    QXmlStreamReader x(&in);
    int current = -1; // activity being read
    bool inFilter = false, main = false, launcher = false, leanback = false, disabled = false;
    QList<int> leanbackOnes;
    QStringList rawNames;
    while (!x.atEnd()) {
        const QXmlStreamReader::TokenType tok = x.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            const QStringView name = x.name();
            const QXmlStreamAttributes a = x.attributes();
            if (name == QLatin1String("manifest")) {
                m.manifest.package = a.value(QStringLiteral("package")).toString();
            } else if (name == QLatin1String("application")) {
                m.manifest.applicationLine = int(x.lineNumber());
                for (const QXmlStreamAttribute &attr : a)
                    if (attr.namespaceUri() == android)
                        m.manifest.application.insert(attr.name().toString(), attr.value().toString());
            } else if (name == QLatin1String("activity") || name == QLatin1String("activity-alias")) {
                if (a.value(tools, QStringLiteral("node")) == QLatin1String("remove"))
                    continue;
                AndroidProject::Activity act;
                act.line = int(x.lineNumber());
                act.alias = name == QLatin1String("activity-alias");
                rawNames << a.value(android, QStringLiteral("name")).toString();
                m.manifest.activities << act;
                current = int(m.manifest.activities.size()) - 1;
                disabled = a.value(android, QStringLiteral("enabled")) == QLatin1String("false");
                AndroidProject::Activity &cur = m.manifest.activities[current];
                cur.enabled = !disabled;
                const QStringView exported = a.value(android, QStringLiteral("exported"));
                if (exported == QLatin1String("true"))
                    cur.exported = 1;
                else if (exported == QLatin1String("false"))
                    cur.exported = 0;
            } else if (name == QLatin1String("intent-filter") && current >= 0) {
                inFilter = true;
                main = launcher = leanback = false;
                AndroidProject::IntentFilter f;
                f.line = int(x.lineNumber());
                f.autoVerify = a.value(android, QStringLiteral("autoVerify")) == QLatin1String("true");
                m.manifest.activities[current].filters << f;
            } else if (inFilter && name == QLatin1String("action")) {
                const QString act = a.value(android, QStringLiteral("name")).toString();
                main = main || act == QLatin1String("android.intent.action.MAIN");
                m.manifest.activities[current].filters.last().actions << act;
            } else if (inFilter && name == QLatin1String("category")) {
                const QStringView c = a.value(android, QStringLiteral("name"));
                launcher = launcher || c == QLatin1String("android.intent.category.LAUNCHER");
                leanback = leanback || c == QLatin1String("android.intent.category.LEANBACK_LAUNCHER");
                m.manifest.activities[current].filters.last().categories << c.toString();
            } else if (inFilter && name == QLatin1String("data")) {
                AndroidProject::IntentData d;
                auto v = [&](const char *key) { return a.value(android, QLatin1String(key)).toString(); };
                d.scheme = v("scheme");
                d.host = v("host");
                d.port = v("port");
                d.path = v("path");
                d.pathPrefix = v("pathPrefix");
                d.pathPattern = v("pathPattern");
                if (d.pathPattern.isEmpty())
                    d.pathPattern = v("pathAdvancedPattern");
                d.mimeType = v("mimeType");
                m.manifest.activities[current].filters.last().data << d;
            } else if (name == QLatin1String("uses-permission") || name == QLatin1String("uses-permission-sdk-23")) {
                const QString perm = a.value(android, QStringLiteral("name")).toString();
                if (!perm.isEmpty() && !m.manifest.permissions.contains(perm))
                    m.manifest.permissions << perm;
            }
        } else if (tok == QXmlStreamReader::EndElement) {
            const QStringView name = x.name();
            if (name == QLatin1String("intent-filter") && inFilter) {
                inFilter = false;
                if (main && launcher && !disabled)
                    m.manifest.activities[current].launcher = true;
                else if (main && leanback && !disabled)
                    leanbackOnes << current;
            } else if (name == QLatin1String("activity") || name == QLatin1String("activity-alias")) {
                current = -1;
            }
        }
    }
    const QString ns = m.effectiveNamespace();
    for (int i = 0; i < m.manifest.activities.size(); ++i)
        m.manifest.activities[i].name = qualified(rawNames.value(i), ns);
    if (!m.manifest.launcher() && !leanbackOnes.isEmpty()) // a TV app
        m.manifest.activities[leanbackOnes.first()].launcher = true;
}

JvmTools::Found AndroidProjectReader::findAgp(const QStringList &moduleFiles)
{
    const QString settings = settingsFile();
    const QString rootBuild = buildFile(m_root);
    QStringList files;
    for (const QString &f : {settings, rootBuild})
        if (!f.isEmpty())
            files << f;
    files << moduleFiles;
    // 1. id("com.android.application") version "9.5.1" / alias(libs.plugins.android.application), wherever applied.
    for (const QString &f : std::as_const(files))
        for (const PluginRef &r : plugins(f, true))
            if (r.id.startsWith(QLatin1String("com.android.")) && !r.version.isEmpty())
                return r.version;
    // 2. buildscript classpath / resolutionStrategy useModule / a convention build's dependency.
    static const QRegularExpression coords(QStringLiteral(R"re(["']com\.android\.tools\.build:gradle(?:-api)?:([^"'\n]+)["'])re"));
    QStringList withConvention = files;
    for (const QString &f : std::as_const(m_conventionFiles))
        if ((f.endsWith(QLatin1String(".gradle.kts")) || f.endsWith(QLatin1String(".gradle"))) && !withConvention.contains(f))
            withConvention << f;
    for (const QString &f : std::as_const(withConvention)) {
        const QString t = text(f);
        const auto m = coords.match(t);
        if (!m.hasMatch())
            continue;
        const int line = lineAt(t, m.capturedStart(1));
        const QString v = m.captured(1);
        const JvmTools::Found r = v.contains(QLatin1Char('$')) ? resolve(QLatin1Char('"') + v + QLatin1Char('"'), f, line) : JvmTools::Found{v, f, line};
        if (!r.isEmpty())
            return r;
    }
    // 3. The catalog alone (a convention build that reads it, `classpath(libs.android.gradlePlugin)`).
    const QString toml = catalog(QStringLiteral("libs"));
    if (!toml.isEmpty()) {
        for (const VersionCatalog::Item &p : VersionCatalog::plugins(toml))
            if (p.id.startsWith(QLatin1String("com.android.")) && !p.version.isEmpty())
                return {p.version, toml, p.versionLine};
        for (const VersionCatalog::Item &l : VersionCatalog::libraries(toml))
            if ((l.id == QLatin1String("com.android.tools.build:gradle") || l.id == QLatin1String("com.android.tools.build:gradle-api")) && !l.version.isEmpty())
                return {l.version, toml, l.versionLine};
    }
    return {};
}

AndroidProject AndroidProjectReader::read()
{
    AndroidProject p;
    p.m_root = m_root;
    const QString settings = settingsFile();
    const QString st = text(settings);

    // Modules: settings' include(…) (Kotlin: include(":a", ":b"), Groovy: include ':a', ':b'), with
    // project(":x").projectDir = file("…") moves, then any direct sub-folder with a build file.
    QHash<QString, QString> moved;
    static const QRegularExpression projectDir(QStringLiteral(
        R"re(project\s*\(\s*["'](:?[\w:.\-]+)["']\s*\)\s*\.projectDir\s*=\s*(?:file\s*\(|new\s+File\s*\(\s*(?:rootDir|settingsDir)\s*,|File\s*\(\s*(?:rootDir|settingsDir)\s*,)\s*["']([^"'\n]+)["'])re"));
    for (auto it = projectDir.globalMatch(st); it.hasNext();) {
        const auto m = it.next();
        QString gp = m.captured(1);
        if (!gp.startsWith(QLatin1Char(':')))
            gp.prepend(QLatin1Char(':'));
        moved.insert(gp, QDir::cleanPath(QDir(m_root).absoluteFilePath(m.captured(2))));
    }
    QStringList includes;
    static const QRegularExpression include(QStringLiteral(R"((?<![\w.])include\b\s*)"));
    static const QRegularExpression quoted(QStringLiteral(R"re(["']([^"'$\n]+)["'])re"));
    for (auto it = include.globalMatch(st); it.hasNext();) {
        const auto m = it.next();
        qsizetype from = m.capturedEnd(), to;
        if (from < st.size() && st.at(from) == QLatin1Char('(')) {
            to = matching(st, from);
            if (to < 0)
                continue;
        } else { // Groovy: to the end of the line, continued after a trailing comma
            to = from;
            while (true) {
                const qsizetype eol = st.indexOf(QLatin1Char('\n'), to);
                to = eol < 0 ? st.size() : eol;
                if (eol < 0 || !st.mid(from, to - from).trimmed().endsWith(QLatin1Char(',')))
                    break;
                ++to;
            }
        }
        for (auto q = quoted.globalMatch(st.mid(from, to - from)); q.hasNext();)
            includes << q.next().captured(1);
    }

    struct Candidate {
        QString path, dir;
    };
    QList<Candidate> candidates{{QStringLiteral(":"), m_root}};
    QSet<QString> seen{m_root};
    for (QString gp : std::as_const(includes)) {
        if (!gp.startsWith(QLatin1Char(':')))
            gp.prepend(QLatin1Char(':'));
        const QString dir = moved.value(gp, QDir::cleanPath(m_root + gp.mid(1).replace(QLatin1Char(':'), QLatin1Char('/')).prepend(QLatin1Char('/'))));
        if (!seen.contains(dir)) {
            seen.insert(dir);
            candidates.append({gp, dir});
        }
    }
    static const QStringList skip = {QStringLiteral("build"), QStringLiteral("gradle"), QStringLiteral("buildSrc"), QStringLiteral("build-logic"),
                                     QStringLiteral("node_modules"), QStringLiteral("src")};
    for (const QString &d : QDir(m_root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString dir = m_root + QLatin1Char('/') + d;
        if (d.startsWith(QLatin1Char('.')) || skip.contains(d) || seen.contains(dir))
            continue;
        seen.insert(dir);
        candidates.append({QLatin1Char(':') + d, dir});
    }

    // Convention plugins: buildSrc, build-logic and the builds settings includes (includeBuild("…")).
    QStringList conventionDirs;
    for (const char *d : {"buildSrc", "build-logic"})
        if (QFileInfo(m_root + QLatin1Char('/') + QLatin1String(d)).isDir())
            conventionDirs << m_root + QLatin1Char('/') + QLatin1String(d);
    static const QRegularExpression includeBuild(QStringLiteral(R"re((?<![\w.])includeBuild\s*\(?\s*["']([^"'\n]+)["'])re"));
    for (auto it = includeBuild.globalMatch(st); it.hasNext();) {
        const QString d = QDir::cleanPath(QDir(m_root).absoluteFilePath(it.next().captured(1)));
        if (QFileInfo(d).isDir() && !conventionDirs.contains(d))
            conventionDirs << d;
    }
    const QString rootBuild = buildFile(m_root);
    if (!rootBuild.isEmpty())
        m_conventionFiles << rootBuild;
    int budget = 400;
    for (const QString &d : std::as_const(conventionDirs)) {
        QDirIterator it(d, {QStringLiteral("*.kt"), QStringLiteral("*.kts"), QStringLiteral("*.gradle"), QStringLiteral("*.java")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext() && budget > 0) {
            const QString f = it.next();
            if (f.contains(QLatin1String("/build/")) || f.contains(QLatin1String("/.gradle/")))
                continue;
            m_conventionFiles << f;
            --budget;
        }
    }
    m_definitionFiles = m_conventionFiles;
    if (!settings.isEmpty())
        m_definitionFiles.insert(rootBuild.isEmpty() ? 0 : 1, settings);

    QStringList moduleFiles;
    for (const Candidate &c : std::as_const(candidates)) {
        const QString bf = buildFile(c.dir);
        if (bf.isEmpty())
            continue;
        bool found = false;
        AndroidProject::Module m;
        bool composeCompiler = false, convention = false;
        for (const PluginRef &r : plugins(bf, false)) {
            if (r.id == QLatin1String("org.jetbrains.kotlin.plugin.compose") || r.id == QLatin1String("org.jetbrains.compose")
                || r.id.endsWith(QLatin1String(".compose")))
                m.compose = true;
            if (r.id == QLatin1String("org.jetbrains.kotlin.plugin.compose")
                || (r.id.endsWith(QLatin1String(".compose")) && r.id != QLatin1String("org.jetbrains.compose")))
                composeCompiler = true;
            bool ok = false;
            const AndroidProject::Kind k = classify(r.id, &ok);
            if (!ok)
                continue;
            if (!r.id.startsWith(QLatin1String("com.android.")))
                convention = true;
            if (!found || rank(k) < rank(m.kind)) {
                m.kind = k;
                m.plugin = r.where;
            }
            found = true;
        }
        if (!found) {
            if (c.path != QLatin1String(":"))
                p.m_otherModules.append({c.path, c.dir, bf});
            continue;
        }
        const bool composePlugin = m.compose;
        if (!m_definitionFiles.contains(bf))
            m_definitionFiles << bf; // `val minSdkLevel = 24` at the top of the module's own build file
        m.path = c.path;
        m.dir = c.dir;
        m.buildFile = bf;
        readModule(m);
        m.compose = m.compose || composePlugin;
        m.composeCompiler = composeCompiler;
        m.conventionPlugin = convention;
        moduleFiles << bf;
        p.m_modules << m;
    }
    if (!p.m_modules.isEmpty())
        p.m_agp = findAgp(moduleFiles);
    return p;
}

QString AndroidProject::Module::kindName() const
{
    switch (kind) {
    case Kind::Application: return QStringLiteral("application");
    case Kind::Library: return QStringLiteral("library");
    case Kind::Test: return QStringLiteral("test");
    case Kind::DynamicFeature: return QStringLiteral("dynamic feature");
    case Kind::KmpLibrary: return QStringLiteral("multiplatform library");
    }
    return {};
}

bool AndroidProject::isFresh(const QString &root)
{
    auto it = cache().constFind(QDir::cleanPath(root));
    if (it == cache().constEnd())
        return false;
    for (auto s = it->stamps.constBegin(); s != it->stamps.constEnd(); ++s)
        if (!(stampOf(s.key()) == s.value()))
            return false;
    return true;
}

AndroidProject AndroidProject::detect(const QString &root)
{
    if (root.isEmpty())
        return {};
    const QString key = QDir::cleanPath(root);
    auto it = cache().constFind(key);
    if (it != cache().constEnd() && isFresh(key))
        return it->project;
    AndroidProjectReader reader(key);
    CacheEntry e;
    e.project = reader.read();
    e.stamps = reader.stamps();
    cache().insert(key, e);
    return e.project;
}

const AndroidProject::Activity *AndroidProject::Manifest::launcher() const
{
    for (const Activity &a : activities)
        if (a.launcher)
            return &a;
    return nullptr;
}

QString AndroidProject::Module::effectiveNamespace() const
{
    return namespace_.isEmpty() ? manifest.package : namespace_.value;
}

bool AndroidProject::BuildType::shrinks(const QString &qualifiedName) const
{
    if (!minify)
        return false;
    if (packageScope.isEmpty())
        return true;
    const QString pkg = qualifiedName.section(QLatin1Char('.'), 0, -2);
    for (const QString &raw : packageScope) {
        const QString p = raw.trimmed();
        if (p.endsWith(QLatin1String(".**"))) {
            const QString base = p.chopped(3);
            if (pkg == base || pkg.startsWith(base + QLatin1Char('.')))
                return true;
        } else if (p.endsWith(QLatin1String(".*"))) {
            if (pkg == p.chopped(2))
                return true;
        } else if (pkg == p || qualifiedName == p) {
            return true;
        }
    }
    return false;
}

QList<const AndroidProject::BuildType *> AndroidProject::Module::shrinkingBuildTypes() const
{
    QList<const BuildType *> out;
    for (const BuildType &b : buildTypes)
        if (b.minify)
            out << &b;
    return out;
}

QStringList AndroidProject::Module::ruleFiles() const
{
    QStringList out;
    QDirIterator sets(dir + QStringLiteral("/src"), QDir::Dirs | QDir::NoDotAndDotDot);
    while (sets.hasNext()) {
        QDirIterator keep(sets.next() + QStringLiteral("/keepRules"), {QStringLiteral("*.keep")}, QDir::Files);
        while (keep.hasNext())
            out << keep.next();
    }
    QDirIterator pro(dir, {QStringLiteral("*.pro"), QStringLiteral("*.txt")}, QDir::Files);
    while (pro.hasNext()) {
        const QString f = pro.next();
        const QString name = QFileInfo(f).fileName();
        if (name.endsWith(QLatin1String(".pro")) || name.startsWith(QLatin1String("proguard")))
            out << f;
    }
    out.sort();
    return out;
}

QString AndroidProject::Module::keepRulesFile() const
{
    const QString keepDir = dir + QStringLiteral("/src/main/keepRules");
    QStringList keeps = QDir(keepDir).entryList({QStringLiteral("*.keep")}, QDir::Files, QDir::Name);
    if (!keeps.isEmpty())
        return keepDir + QLatin1Char('/') + keeps.first();
    QFile f(buildFile);
    bool legacy = false;
    bool newDsl = false;
    for (const BuildType &b : buildTypes)
        newDsl = newDsl || b.optimizationBlock;
    if (!newDsl && f.open(QIODevice::ReadOnly)) {
        const QString t = QString::fromUtf8(f.readAll());
        legacy = t.contains(QLatin1String("proguard-rules.pro"));
    }
    if (legacy)
        return dir + QStringLiteral("/proguard-rules.pro");
    return keepDir + QStringLiteral("/rules.keep");
}

QStringList AndroidProject::Module::variants() const
{
    QStringList out;
    for (const Combo &c : combos(*this))
        out << c.name;
    return out;
}

const AndroidProject::BuildType *AndroidProject::Module::buildTypeOf(const QString &variant) const
{
    for (const Combo &c : combos(*this))
        if (c.name == variant)
            for (const BuildType &b : buildTypes)
                if (b.name == c.buildType)
                    return &b;
    return nullptr;
}

QString AndroidProject::Module::applicationIdOf(const QString &variant) const
{
    for (const Combo &c : combos(*this)) {
        if (c.name != variant)
            continue;
        QString id, suffix;
        for (const QString &fn : c.flavors)
            for (const Flavor &f : flavors)
                if (f.name == fn) {
                    if (id.isEmpty() && !f.applicationId.isEmpty())
                        id = f.applicationId.value;
                    suffix += f.applicationIdSuffix.value;
                }
        if (id.isEmpty())
            id = applicationId.isEmpty() ? effectiveNamespace() : applicationId.value;
        if (id.isEmpty() || id.contains(QLatin1Char('$')))
            return {};
        for (const BuildType &b : buildTypes)
            if (b.name == c.buildType)
                suffix += b.applicationIdSuffix.value;
        return id + suffix;
    }
    return {};
}

QStringList AndroidProject::variants() const
{
    QStringList out;
    auto addFrom = [&out](const Module &m) {
        for (const QString &v : m.variants())
            if (!out.contains(v))
                out << v;
    };
    if (const Module *main = mainModule())
        addFrom(*main);
    bool apps = false;
    for (const Module &m : m_modules)
        apps = apps || m.isApp();
    for (const Module &m : m_modules)
        if (m.isApp() || !apps)
            addFrom(m);
    if (out.isEmpty())
        out = QStringList{QStringLiteral("debug"), QStringLiteral("release")};
    return out;
}

QString AndroidProject::pickVariant(const QString &wanted) const
{
    const QStringList all = variants();
    if (!wanted.isEmpty() && all.contains(wanted))
        return wanted;
    return all.contains(QLatin1String("debug")) ? QStringLiteral("debug") : all.value(0, QStringLiteral("debug"));
}

QString AndroidProject::task(const QString &verb, const QString &variant, const QString &suffix)
{
    return verb + capitalized(variant) + suffix;
}

QStringList AndroidProject::composeProblems(const QString &kotlinVersion) const
{
    QStringList out;
    if (kotlinVersion.isEmpty() || !kotlinVersion.at(0).isDigit() || JvmTools::compareVersions(kotlinVersion, QStringLiteral("2.0")) < 0)
        return out;
    for (const Module &m : m_modules)
        if (m.composeFeature && !m.composeCompiler && !m.conventionPlugin)
            out << QCoreApplication::translate("AndroidProject", "%1 turns Compose on, but Kotlin %2 also needs the Compose compiler "
                                                                 "plugin (org.jetbrains.kotlin.plugin.compose) in its plugins { }: builds fail.")
                       .arg(m.path, kotlinVersion);
    return out;
}

const AndroidProject::Module *AndroidProject::mainModule() const
{
    for (const Module &m : m_modules)
        if (m.isApp())
            return &m;
    return m_modules.isEmpty() ? nullptr : &m_modules.first();
}

QString AndroidProject::Module::variantLike(const QString &wanted) const
{
    const QStringList own = variants();
    if (own.contains(wanted))
        return wanted;
    for (const QString &o : own)
        if (o.endsWith(QLatin1String("ebug")))
            return o;
    return own.value(0);
}

const AndroidProject::Module *AndroidProject::appModule(const QString &wanted) const
{
    const Module *first = nullptr;
    for (const Module &m : m_modules) {
        if (!m.isApp())
            continue;
        if (m.path == wanted)
            return &m;
        if (!first)
            first = &m;
    }
    const Module *main = mainModule();
    return main && main->isApp() ? main : first;
}

const AndroidProject::Module *AndroidProject::moduleOf(const QString &path) const
{
    const Module *best = nullptr;
    for (const Module &m : m_modules)
        if ((Platform::samePath(path, m.dir) || Platform::isUnder(path, m.dir)) && (!best || m.dir.size() > best->dir.size()))
            best = &m;
    return best;
}

bool AndroidProject::resourceSource(const QString &id, const QString &file, int line, QString *path, int *outLine) const
{
    static const QRegularExpression parts(QStringLiteral(R"(^(.+)-([A-Za-z0-9_]+)-(\d+)$)"));
    const QRegularExpressionMatch m = parts.match(id);
    if (!m.hasMatch() || !file.startsWith(QLatin1Char('/')) || file.contains(QLatin1String("..")))
        return false;
    const QString set = m.captured(2);
    // "mergeDebugResources": a values file AGP merged from every source set and library; its blame log says where each
    // line came from (to: lines in the merged file, from: lines in the source, both 0-based, in step).
    static const QRegularExpression merge(QStringLiteral(R"(^merge(\w+)Resources$)"));
    if (const QRegularExpressionMatch mm = merge.match(set); mm.hasMatch()) {
        QString variant = mm.captured(1);
        variant[0] = variant.at(0).toLower();
        const QString folder = file.section(QLatin1Char('/'), 1, 1); // "values", "values-de"
        for (const Module &mod : m_modules) {
            QFile f(mod.dir + QStringLiteral("/build/intermediates/merged_res_blame_folder/") + variant + QLatin1Char('/') + set +
                    QStringLiteral("/out/multi-v2/") + folder + QStringLiteral(".json"));
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QJsonArray logs = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("logs")).toArray();
            for (const QJsonValue &log : logs) {
                if (log.toObject().value(QStringLiteral("outputFile")).toString() != id + QLatin1Char(':') + file)
                    continue;
                QString bestSource;
                int bestTo = -1, bestFrom = 0;
                for (const QJsonValue &entry : log.toObject().value(QStringLiteral("map")).toArray()) {
                    const QJsonObject e = entry.toObject();
                    const QStringList to = e.value(QStringLiteral("to")).toObject().value(QStringLiteral("startLines")).toString().split(QLatin1Char(','));
                    const QStringList from = e.value(QStringLiteral("from")).toObject().value(QStringLiteral("startLines")).toString().split(QLatin1Char(','));
                    for (int i = 0; i < to.size() && i < from.size(); ++i) {
                        const int t = to.at(i).toInt();
                        if (t <= line - 1 && t > bestTo) {
                            bestTo = t;
                            bestFrom = from.at(i).toInt();
                            bestSource = e.value(QStringLiteral("source")).toString();
                        }
                    }
                }
                if (bestSource.isEmpty() || !QFileInfo(bestSource).isFile())
                    return false;
                *path = QDir::cleanPath(bestSource);
                *outLine = bestFrom + (line - 1 - bestTo) + 1;
                return true;
            }
        }
        return false;
    }
    // A source set's own file: src/<set>/res/<folder>/<file>.
    for (const Module &mod : m_modules) {
        const QString candidate = mod.dir + QStringLiteral("/src/") + set + QStringLiteral("/res") + file;
        if (QFileInfo(candidate).isFile()) {
            *path = QDir::cleanPath(candidate);
            *outLine = line;
            return true;
        }
    }
    return false;
}

QString AndroidProject::platformPackage(const QString &compileSdk, int extension)
{
    if (compileSdk.isEmpty())
        return {};
    // From API 37 on, a platform's package carries its minor level: compileSdk 37 is "platforms;android-37.0"
    // (36 stayed "android-36", 36.1 is "android-36.1").
    QString level = compileSdk;
    bool whole = false;
    if (level.toInt(&whole) >= 37 && whole)
        level += QStringLiteral(".0");
    QString p = QStringLiteral("platforms;android-") + level;
    if (extension > 0)
        p += QStringLiteral("-ext%1").arg(extension);
    return p;
}

QStringList AndroidProject::sdkPackages() const
{
    QStringList out;
    auto add = [&out](const QString &p) {
        if (!p.isEmpty() && !out.contains(p))
            out << p;
    };
    for (const Module &m : m_modules) {
        add(platformPackage(m.compileSdk.value, m.compileSdkExtension));
        if (!m.buildTools.isEmpty())
            add(QStringLiteral("build-tools;") + m.buildTools.value);
        if (!m.ndk.isEmpty())
            add(QStringLiteral("ndk;") + m.ndk.value);
    }
    return out;
}

// --- AGP compatibility ---------------------------------------------------------------------------------------------------

namespace Agp {

QString minGradle(const QString &agp)
{
    // developer.android.com/build/releases/about-agp: "Minimum required Gradle version" (and the earlier versions table).
    static const QList<QPair<const char *, const char *>> rows = {
        {"9.5", "9.6.0"}, {"9.4", "9.6.0"}, {"9.3", "9.5.0"}, {"9.2", "9.4.1"}, {"9.1", "9.3.1"}, {"9.0", "9.1.0"},
        {"8.13", "8.13"}, {"8.12", "8.13"}, {"8.11", "8.13"}, {"8.10", "8.11.1"}, {"8.9", "8.11.1"}, {"8.8", "8.10.2"},
        {"8.7", "8.9"}, {"8.6", "8.7"}, {"8.5", "8.7"}, {"8.4", "8.6"}, {"8.3", "8.4"}, {"8.2", "8.2"}, {"8.1", "8.0"},
        {"8.0", "8.0"}, {"7.4", "7.5"}, {"7.3", "7.4"}, {"7.2", "7.3.3"}, {"7.1", "7.2"}, {"7.0", "7.0"}, {"4.2", "6.7.1"},
        {"4.1", "6.5"}, {"4.0", "6.1.1"}, {"3.6", "5.6.4"}, {"3.5", "5.4.1"}, {"3.4", "5.1.1"}, {"3.3", "4.10.1"},
        {"3.2", "4.6"}, {"3.1", "4.4"}, {"3.0", "4.1"},
    };
    if (agp.isEmpty() || !agp.at(0).isDigit())
        return {};
    for (const auto &r : rows)
        if (JvmTools::compareVersions(agp, QLatin1String(r.first)) >= 0)
            return QLatin1String(r.second);
    return {};
}

int minJava(const QString &agp)
{
    if (agp.isEmpty() || !agp.at(0).isDigit())
        return 0;
    if (JvmTools::compareVersions(agp, QStringLiteral("8.0")) >= 0)
        return 17;
    if (JvmTools::compareVersions(agp, QStringLiteral("7.0")) >= 0)
        return 11;
    return 8;
}

QString minForApi(const QString &api)
{
    // "Minimum versions of tools for Android API level".
    static const QList<QPair<const char *, const char *>> rows = {
        {"37", "9.1.1"}, {"36.1", "8.13.0"}, {"36", "8.9.1"}, {"35", "8.6.0"}, {"34", "8.1.1"}, {"33", "7.2"},
    };
    if (api.isEmpty() || !api.at(0).isDigit())
        return {};
    for (const auto &r : rows)
        if (JvmTools::compareVersions(api, QLatin1String(r.first)) >= 0)
            return QLatin1String(r.second);
    return {};
}

} // namespace Agp

int AndroidProject::androidBlockEnd(const QString &text)
{
    static const QRegularExpression open(QStringLiteral(R"((?m)^\s*android\s*\{)"));
    const QRegularExpressionMatch m = open.match(text);
    if (!m.hasMatch())
        return -1;
    int depth = 0;
    bool inString = false;
    for (int i = int(m.capturedEnd()) - 1; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inString) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == QLatin1Char('"'))
                inString = false;
            continue;
        }
        if (c == QLatin1Char('"'))
            inString = true;
        else if (c == QLatin1Char('/') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('/'))
            i = int(text.indexOf(QLatin1Char('\n'), i)) < 0 ? int(text.size()) : int(text.indexOf(QLatin1Char('\n'), i));
        else if (c == QLatin1Char('{'))
            ++depth;
        else if (c == QLatin1Char('}') && --depth == 0)
            return i;
    }
    return -1;
}
