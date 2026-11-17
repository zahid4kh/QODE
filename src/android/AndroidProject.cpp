#include "android/AndroidProject.h"

#include "editor/TextEncoding.h"
#include "project/VersionCatalog.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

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
    void readModule(AndroidProject::Module &m);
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
    for (const QString &name : names) {
        if (!t.contains(name))
            continue;
        const QRegularExpression re(QStringLiteral(R"((?<![\w])%1(\s*=|\s*\.set\s*\(|\s*\(|[ \t]+)\s*([^\n;]*))").arg(name));
        for (auto it = re.globalMatch(t); it.hasNext();) {
            const auto m = it.next();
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
    if (m.isApp())
        m.applicationId = field(f, {QStringLiteral("applicationId")});
    m.buildTools = withFallback([&](const QString &file) { return field(file, {QStringLiteral("buildToolsVersion")}); });
    m.ndk = withFallback([&](const QString &file) { return field(file, {QStringLiteral("ndkVersion")}); });
    static const QRegularExpression compose(QStringLiteral(R"(\bcompose\s*(?:=\s*|\s+)true\b)"));
    m.compose = compose.match(t).hasMatch();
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
        for (const PluginRef &r : plugins(bf, false)) {
            if (r.id == QLatin1String("org.jetbrains.kotlin.plugin.compose") || r.id == QLatin1String("org.jetbrains.compose")
                || r.id.endsWith(QLatin1String(".compose")))
                m.compose = true;
            bool ok = false;
            const AndroidProject::Kind k = classify(r.id, &ok);
            if (!ok)
                continue;
            if (!found || rank(k) < rank(m.kind)) {
                m.kind = k;
                m.plugin = r.where;
            }
            found = true;
        }
        if (!found)
            continue;
        const bool composePlugin = m.compose;
        if (!m_definitionFiles.contains(bf))
            m_definitionFiles << bf; // `val minSdkLevel = 24` at the top of the module's own build file
        m.path = c.path;
        m.dir = c.dir;
        m.buildFile = bf;
        readModule(m);
        m.compose = m.compose || composePlugin;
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

AndroidProject AndroidProject::detect(const QString &root)
{
    if (root.isEmpty())
        return {};
    const QString key = QDir::cleanPath(root);
    auto it = cache().constFind(key);
    if (it != cache().constEnd()) {
        bool fresh = true;
        for (auto s = it->stamps.constBegin(); fresh && s != it->stamps.constEnd(); ++s)
            fresh = stampOf(s.key()) == s.value();
        if (fresh)
            return it->project;
    }
    AndroidProjectReader reader(key);
    CacheEntry e;
    e.project = reader.read();
    e.stamps = reader.stamps();
    cache().insert(key, e);
    return e.project;
}

const AndroidProject::Module *AndroidProject::mainModule() const
{
    for (const Module &m : m_modules)
        if (m.isApp())
            return &m;
    return m_modules.isEmpty() ? nullptr : &m_modules.first();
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
