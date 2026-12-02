#include "android/ReleaseConfig.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {

const QString kUnit = QStringLiteral("    ");

int lineStart(const QString &t, int pos)
{
    return pos <= 0 ? 0 : int(t.lastIndexOf(QLatin1Char('\n'), pos - 1)) + 1;
}

QString indentAt(const QString &t, int pos)
{
    const int s = lineStart(t, pos);
    int e = s;
    while (e < t.size() && (t.at(e) == QLatin1Char(' ') || t.at(e) == QLatin1Char('\t')))
        ++e;
    return t.mid(s, e - s);
}

// An edit putting `lines` (each without indentation and newline) inside the block whose '}' is at `close`, indented one
// level deeper than that brace's line.
ResourceXml::Edit insertBeforeClose(const QString &t, int close, const QStringList &lines)
{
    const QString outer = indentAt(t, close);
    const QString inner = outer + kUnit;
    QString body;
    for (const QString &l : lines)
        body += (l.isEmpty() ? QString() : inner + l) + QLatin1Char('\n');
    const int start = lineStart(t, close);
    const bool aloneOnLine = t.mid(start, close - start).trimmed().isEmpty();
    if (aloneOnLine)
        return {start, 0, body};
    return {close, 0, QLatin1Char('\n') + body + outer};
}

// The '{' after `name` (a whole word) within [from, to), skipping strings and comments roughly; -1 when not there.
int blockOpen(const QString &t, const QString &name, int from, int to)
{
    const QRegularExpression re(QStringLiteral(R"(\b%1\s*(?:\(\s*\)\s*)?\{)").arg(QRegularExpression::escape(name)));
    auto it = re.globalMatch(t.mid(from, to - from));
    while (it.hasNext()) {
        const auto m = it.next();
        const int pos = from + int(m.capturedStart());
        // Skip a match inside a // comment line.
        const int ls = lineStart(t, pos);
        if (t.mid(ls, pos - ls).contains(QLatin1String("//")))
            continue;
        return from + int(m.capturedEnd()) - 1;
    }
    return -1;
}

QStringList shrinkLines(bool kotlinDsl, bool newDsl, bool needProguardFiles)
{
    if (newDsl)
        return {QStringLiteral("optimization {"), kUnit + QStringLiteral("enable = true"), QStringLiteral("}")};
    QStringList l;
    if (kotlinDsl) {
        l << QStringLiteral("isMinifyEnabled = true") << QStringLiteral("isShrinkResources = true");
        if (needProguardFiles)
            l << QStringLiteral("proguardFiles(getDefaultProguardFile(\"proguard-android-optimize.txt\"), \"proguard-rules.pro\")");
    } else {
        l << QStringLiteral("minifyEnabled true") << QStringLiteral("shrinkResources true");
        if (needProguardFiles)
            l << QStringLiteral("proguardFiles getDefaultProguardFile('proguard-android-optimize.txt'), 'proguard-rules.pro'");
    }
    return l;
}

} // namespace

namespace ReleaseConfig {

int closingBrace(const QString &t, int open)
{
    int depth = 0;
    for (int i = open; i < t.size(); ++i) {
        const QChar c = t.at(i);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            const bool triple = t.mid(i, 3) == QLatin1String("\"\"\"");
            if (triple) {
                const int e = int(t.indexOf(QLatin1String("\"\"\""), i + 3));
                if (e < 0)
                    return -1;
                i = e + 2;
                continue;
            }
            for (++i; i < t.size() && t.at(i) != c && t.at(i) != QLatin1Char('\n'); ++i)
                if (t.at(i) == QLatin1Char('\\'))
                    ++i;
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < t.size() && t.at(i + 1) == QLatin1Char('/')) {
            const int e = int(t.indexOf(QLatin1Char('\n'), i));
            if (e < 0)
                return -1;
            i = e;
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < t.size() && t.at(i + 1) == QLatin1Char('*')) {
            const int e = int(t.indexOf(QLatin1String("*/"), i + 2));
            if (e < 0)
                return -1;
            i = e + 1;
            continue;
        }
        if (c == QLatin1Char('{'))
            ++depth;
        else if (c == QLatin1Char('}') && --depth == 0)
            return i;
    }
    return -1;
}

QList<ResourceXml::Edit> enableShrinking(const QString &t, bool kotlinDsl, const AndroidProject::BuildType *bt, const QString &name,
                                         bool newDsl, QString *error)
{
    QList<ResourceXml::Edit> out;
    const bool needPro = !t.contains(QLatin1String("proguard-rules.pro"));
    if (bt && bt->bodyFrom >= 0 && bt->bodyTo > bt->bodyFrom && bt->bodyTo < t.size() && t.at(bt->bodyFrom) == QLatin1Char('{')
        && t.at(bt->bodyTo) == QLatin1Char('}')) {
        const int from = int(bt->bodyFrom) + 1, to = int(bt->bodyTo);
        const QString body = t.mid(from, to - from);
        if (newDsl) {
            const int open = blockOpen(t, QStringLiteral("optimization"), from, to);
            if (open >= 0) {
                const int close = closingBrace(t, open);
                static const QRegularExpression off(QStringLiteral(R"(\b(?:enable|isEnable)\s*(?:=\s*|\s+)(false)\b)"));
                const auto m = off.match(t.mid(open, close - open));
                if (m.hasMatch())
                    out << ResourceXml::Edit{open + int(m.capturedStart(1)), 5, QStringLiteral("true")};
                else if (close > open)
                    out << insertBeforeClose(t, close, {QStringLiteral("enable = true")});
                return out;
            }
            out << insertBeforeClose(t, to, shrinkLines(kotlinDsl, true, false));
            return out;
        }
        static const QRegularExpression minify(QStringLiteral(R"(\b(?:isMinifyEnabled\s*=\s*|minifyEnabled\s*(?:=\s*)?\(?\s*)(false)\b)"));
        static const QRegularExpression shrink(QStringLiteral(R"(\b(?:isShrinkResources\s*=\s*|shrinkResources\s*(?:=\s*)?\(?\s*)(false)\b)"));
        const auto mm = minify.match(body);
        const auto sm = shrink.match(body);
        QStringList lines;
        if (mm.hasMatch())
            out << ResourceXml::Edit{from + int(mm.capturedStart(1)), 5, QStringLiteral("true")};
        else if (!body.contains(QLatin1String("inifyEnabled")))
            lines << shrinkLines(kotlinDsl, false, false).at(0);
        if (sm.hasMatch())
            out << ResourceXml::Edit{from + int(sm.capturedStart(1)), 5, QStringLiteral("true")};
        else if (!body.contains(QLatin1String("hrinkResources")))
            lines << shrinkLines(kotlinDsl, false, false).at(1);
        if (needPro && !body.contains(QLatin1String("proguardFiles")))
            lines << shrinkLines(kotlinDsl, false, true).last();
        if (!lines.isEmpty())
            out << insertBeforeClose(t, to, lines);
        std::sort(out.begin(), out.end(), [](const ResourceXml::Edit &a, const ResourceXml::Edit &b) { return a.start < b.start; });
        return out;
    }
    // No block for the build type yet.
    const int androidEnd = AndroidProject::androidBlockEnd(t);
    if (androidEnd < 0) {
        if (error)
            *error = QObject::tr("no android { } block");
        return out;
    }
    QStringList inner = shrinkLines(kotlinDsl, newDsl, needPro);
    const QString opener = kotlinDsl && name != QLatin1String("release") && name != QLatin1String("debug")
                               ? QStringLiteral("create(\"%1\") {").arg(name)
                               : name + QStringLiteral(" {");
    QStringList block{opener};
    for (const QString &l : inner)
        block << kUnit + l;
    block << QStringLiteral("}");
    const int types = blockOpen(t, QStringLiteral("buildTypes"), 0, androidEnd);
    if (types >= 0) {
        const int close = closingBrace(t, types);
        if (close > types) {
            out << insertBeforeClose(t, close, block);
            return out;
        }
    }
    QStringList all{QStringLiteral("buildTypes {")};
    for (const QString &l : block)
        all << kUnit + l;
    all << QStringLiteral("}");
    out << insertBeforeClose(t, androidEnd, all);
    return out;
}

QList<ResourceXml::Edit> signingEdits(const QString &t, bool kotlinDsl, const AndroidProject::BuildType *bt, const QString &name,
                                      QString *error)
{
    QList<ResourceXml::Edit> out;
    const int androidEnd = AndroidProject::androidBlockEnd(t);
    if (androidEnd < 0) {
        if (error)
            *error = QObject::tr("no android { } block");
        return out;
    }
    if (blockOpen(t, QStringLiteral("signingConfigs"), 0, androidEnd) >= 0) {
        if (error)
            *error = QObject::tr("it already has a signingConfigs block: change that one by hand");
        return out;
    }
    QStringList signing;
    QStringList use;
    if (kotlinDsl) {
        signing = {QStringLiteral("signingConfigs {"),
                   kUnit + QStringLiteral("create(\"release\") {"),
                   kUnit + kUnit + QStringLiteral("// The key and its passwords come from keystore.properties (git-ignored), never from this file."),
                   kUnit + kUnit + QStringLiteral("val keystoreFile = rootProject.file(\"keystore.properties\")"),
                   kUnit + kUnit + QStringLiteral("if (keystoreFile.isFile) {"),
                   kUnit + kUnit + kUnit + QStringLiteral("val props = Properties()"),
                   kUnit + kUnit + kUnit + QStringLiteral("keystoreFile.inputStream().use { props.load(it) }"),
                   kUnit + kUnit + kUnit + QStringLiteral("storeFile = file(props.getProperty(\"storeFile\"))"),
                   kUnit + kUnit + kUnit + QStringLiteral("storePassword = props.getProperty(\"storePassword\")"),
                   kUnit + kUnit + kUnit + QStringLiteral("keyAlias = props.getProperty(\"keyAlias\")"),
                   kUnit + kUnit + kUnit + QStringLiteral("keyPassword = props.getProperty(\"keyPassword\")"),
                   kUnit + kUnit + QStringLiteral("}"),
                   kUnit + QStringLiteral("}"),
                   QStringLiteral("}")};
        use = {QStringLiteral("if (rootProject.file(\"keystore.properties\").isFile) {"),
               kUnit + QStringLiteral("signingConfig = signingConfigs.getByName(\"release\")"), QStringLiteral("}")};
    } else {
        signing = {QStringLiteral("signingConfigs {"),
                   kUnit + QStringLiteral("release {"),
                   kUnit + kUnit + QStringLiteral("// The key and its passwords come from keystore.properties (git-ignored), never from this file."),
                   kUnit + kUnit + QStringLiteral("def keystoreFile = rootProject.file('keystore.properties')"),
                   kUnit + kUnit + QStringLiteral("if (keystoreFile.isFile()) {"),
                   kUnit + kUnit + kUnit + QStringLiteral("def props = new Properties()"),
                   kUnit + kUnit + kUnit + QStringLiteral("keystoreFile.withInputStream { props.load(it) }"),
                   kUnit + kUnit + kUnit + QStringLiteral("storeFile file(props.getProperty('storeFile'))"),
                   kUnit + kUnit + kUnit + QStringLiteral("storePassword props.getProperty('storePassword')"),
                   kUnit + kUnit + kUnit + QStringLiteral("keyAlias props.getProperty('keyAlias')"),
                   kUnit + kUnit + kUnit + QStringLiteral("keyPassword props.getProperty('keyPassword')"),
                   kUnit + kUnit + QStringLiteral("}"),
                   kUnit + QStringLiteral("}"),
                   QStringLiteral("}")};
        use = {QStringLiteral("if (rootProject.file('keystore.properties').isFile()) {"),
               kUnit + QStringLiteral("signingConfig signingConfigs.release"), QStringLiteral("}")};
    }
    // Inside android { }, `java` is the Java extension, so java.util.Properties does not resolve there: import it.
    if (kotlinDsl && !QRegularExpression(QStringLiteral(R"(^\s*import\s+java\.util\.(?:Properties|\*)\s*$)"), QRegularExpression::MultilineOption)
                          .match(t)
                          .hasMatch()) {
        static const QRegularExpression imports(QStringLiteral(R"(^\s*import\s+\S+.*$)"), QRegularExpression::MultilineOption);
        int after = -1;
        auto it = imports.globalMatch(t);
        while (it.hasNext())
            after = int(it.next().capturedEnd());
        if (after >= 0)
            out << ResourceXml::Edit{after, 0, QStringLiteral("\nimport java.util.Properties")};
        else
            out << ResourceXml::Edit{0, 0, QStringLiteral("import java.util.Properties\n\n")};
    }
    const int types = blockOpen(t, QStringLiteral("buildTypes"), 0, androidEnd);
    if (types < 0) {
        // Neither block yet: both before android's '}'.
        QStringList all = signing;
        all << QString() << QStringLiteral("buildTypes {") << kUnit + name + QStringLiteral(" {");
        for (const QString &l : use)
            all << kUnit + kUnit + l;
        all << kUnit + QStringLiteral("}") << QStringLiteral("}");
        out << insertBeforeClose(t, androidEnd, all);
        return out;
    }
    // signingConfigs goes right before buildTypes (Kotlin's getByName needs it declared first).
    const int typesLine = lineStart(t, types);
    const QString indent = indentAt(t, types);
    QString block;
    for (const QString &l : signing)
        block += indent + l + QLatin1Char('\n');
    out << ResourceXml::Edit{typesLine, 0, block + QLatin1Char('\n')};
    if (bt && bt->bodyFrom >= 0 && bt->bodyTo > bt->bodyFrom && bt->bodyTo < t.size() && t.at(bt->bodyTo) == QLatin1Char('}')) {
        out << insertBeforeClose(t, int(bt->bodyTo), use);
    } else {
        const int close = closingBrace(t, types);
        QStringList b{kotlinDsl && name != QLatin1String("release") && name != QLatin1String("debug") ? QStringLiteral("create(\"%1\") {").arg(name)
                                                                                                       : name + QStringLiteral(" {")};
        for (const QString &l : use)
            b << kUnit + l;
        b << QStringLiteral("}");
        if (close > types)
            out << insertBeforeClose(t, close, b);
    }
    return out;
}

QString keystoreProperties(const QString &storeFile, const QString &storePassword, const QString &keyAlias, const QString &keyPassword)
{
    auto esc = [](const QString &v) {
        QString o;
        for (int i = 0; i < v.size(); ++i) {
            const QChar c = v.at(i);
            if (c == QLatin1Char('\\'))
                o += QStringLiteral("\\\\");
            else if (c == QLatin1Char('\n'))
                o += QStringLiteral("\\n");
            else if (c == QLatin1Char('\r'))
                o += QStringLiteral("\\r");
            else if (c == QLatin1Char('\t'))
                o += QStringLiteral("\\t");
            else if (i == 0 && c == QLatin1Char(' '))
                o += QStringLiteral("\\ ");
            else if (c.unicode() > 0x7e || c.unicode() < 0x20)
                o += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
            else
                o += c;
        }
        return o;
    };
    return QStringLiteral("# The release signing key (QODE: Save Signing in Build). Keep this file out of version control.\n")
           + QStringLiteral("storeFile=") + esc(QDir::fromNativeSeparators(storeFile)) + QLatin1Char('\n')
           + QStringLiteral("storePassword=") + esc(storePassword) + QLatin1Char('\n')
           + QStringLiteral("keyAlias=") + esc(keyAlias) + QLatin1Char('\n')
           + QStringLiteral("keyPassword=") + esc(keyPassword) + QLatin1Char('\n');
}

QString gitignoreAddition(const QString &existing)
{
    for (const QString &l : existing.split(QLatin1Char('\n'))) {
        const QString s = l.trimmed();
        if (s == QLatin1String("keystore.properties") || s == QLatin1String("/keystore.properties") || s == QLatin1String("*.properties"))
            return QString();
    }
    QString out;
    if (!existing.isEmpty() && !existing.endsWith(QLatin1Char('\n')))
        out += QLatin1Char('\n');
    out += QStringLiteral("# The release signing key's passwords\nkeystore.properties\n");
    return out;
}

QStringList outputs(const QString &moduleDir, const QString &variant, const QString &apkDir, bool bundle)
{
    const QString dir = bundle ? moduleDir + QStringLiteral("/build/outputs/bundle/") + variant : apkDir;
    QStringList out;
    const QFileInfoList files = QDir(dir).entryInfoList({bundle ? QStringLiteral("*.aab") : QStringLiteral("*.apk")}, QDir::Files, QDir::Time);
    for (const QFileInfo &f : files)
        out << f.absoluteFilePath();
    return out;
}

R8Report r8Report(const QString &moduleDir, const QString &variant, qint64 since)
{
    R8Report r;
    r.dir = moduleDir + QStringLiteral("/build/outputs/mapping/") + variant;
    auto fresh = [since](const QString &path) {
        const QFileInfo fi(path);
        return fi.isFile() && (since <= 0 || fi.lastModified().toMSecsSinceEpoch() >= since - 2000);
    };
    // mapping.txt and usage.txt describe the build even when R8 was up to date (older than the build); missing_rules.txt
    // only counts when this build wrote it (a later build that succeeds may leave the old one).
    auto exists = [](const QString &path) { return QFileInfo(path).isFile(); };
    if (exists(r.dir + QStringLiteral("/mapping.txt")))
        r.mapping = r.dir + QStringLiteral("/mapping.txt");
    const QString usage = r.dir + QStringLiteral("/usage.txt");
    if (exists(usage)) {
        r.usage = usage;
        QFile f(usage);
        if (f.open(QIODevice::ReadOnly)) {
            while (!f.atEnd()) {
                const QByteArray l = f.readLine();
                if (l.trimmed().isEmpty() || l.startsWith('#'))
                    continue;
                if (l.startsWith(' ') || l.startsWith('\t'))
                    ++r.removedMembers;
                else if (!l.trimmed().endsWith(':'))
                    ++r.removedClasses;
            }
        }
    }
    const QString missing = r.dir + QStringLiteral("/missing_rules.txt");
    if (fresh(missing)) {
        QFile f(missing);
        if (f.open(QIODevice::ReadOnly))
            for (const QString &l : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
                const QString s = l.trimmed();
                if (!s.isEmpty() && !s.startsWith(QLatin1Char('#')))
                    r.missingRules << s;
            }
    }
    return r;
}

QString rulesToAppend(const QString &existing, const QStringList &rules, const QString &comment)
{
    QSet<QString> have;
    for (const QString &l : existing.split(QLatin1Char('\n')))
        have.insert(l.simplified());
    QStringList add;
    for (const QString &r : rules)
        if (!have.contains(r.simplified()) && !add.contains(r))
            add << r;
    if (add.isEmpty())
        return QString();
    QString out;
    if (!existing.isEmpty() && !existing.endsWith(QLatin1Char('\n')))
        out += QLatin1Char('\n');
    if (!existing.trimmed().isEmpty())
        out += QLatin1Char('\n');
    if (!comment.isEmpty())
        out += QStringLiteral("# ") + comment + QLatin1Char('\n');
    out += add.join(QLatin1Char('\n')) + QLatin1Char('\n');
    return out;
}

QString sizeText(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

} // namespace ReleaseConfig
