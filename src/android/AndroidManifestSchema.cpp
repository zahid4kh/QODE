#include "android/AndroidManifestSchema.h"

#include "jvm/JvmTools.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QXmlStreamReader>

namespace AndroidManifestSchema {

namespace {

const QString kAttrs = QStringLiteral("/data/res/values/attrs_manifest.xml");

// {@link android.app.Activity} → android.app.Activity, <code>x</code> → x, one paragraph per <p>.
QString plainDoc(QString s)
{
    static const QRegularExpression link(QStringLiteral("\\{@(?:link|linkplain|code)\\s+#?([^}\\s]+)[^}]*\\}"));
    static const QRegularExpression tags(QStringLiteral("</?(?:code|em|strong|b|i|var|ul|li|a[^>]*)>"));
    static const QRegularExpression para(QStringLiteral("\\s*<p>\\s*"));
    s.replace(link, QStringLiteral("\\1"));
    s.replace(para, QStringLiteral("\n\n"));
    s.replace(tags, QString());
    const QStringList parts = s.split(QStringLiteral("\n\n"));
    QStringList out;
    for (const QString &p : parts)
        if (!p.simplified().isEmpty())
            out << p.simplified();
    return out.join(QStringLiteral("\n\n"));
}

struct Data {
    QHash<QString, Attribute> defs;            // top-level and inline <attr> definitions
    QHash<QString, QList<Attribute>> styleables; // AndroidManifestActivity → its attributes
    QList<Value> permissions;
    QHash<QString, QStringList> lists;         // "features" → names …
};

QStringList readList(const QString &file)
{
    QStringList out;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    while (!f.atEnd()) {
        const QString l = QString::fromUtf8(f.readLine()).trimmed();
        if (!l.isEmpty() && !l.startsWith(QLatin1Char('#')))
            out << l;
    }
    return out;
}

void readAttrs(const QString &file, Data &d)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    QXmlStreamReader r(&f);
    QString comment, styleable;
    Attribute *current = nullptr; // the definition whose enum / flag children follow
    while (!r.atEnd()) {
        r.readNext();
        if (r.isComment()) {
            comment = r.text().toString();
            continue;
        }
        if (r.isEndElement()) {
            if (r.name() == QLatin1String("declare-styleable"))
                styleable.clear();
            if (r.name() == QLatin1String("attr"))
                current = nullptr;
            continue;
        }
        if (!r.isStartElement())
            continue;
        const QString tag = r.name().toString();
        const QString name = r.attributes().value(QLatin1String("name")).toString();
        if (tag == QLatin1String("declare-styleable")) {
            styleable = name;
            d.styleables[styleable]; // exists even without attributes (<queries>)
        } else if (tag == QLatin1String("attr")) {
            const QString format = r.attributes().value(QLatin1String("format")).toString();
            const bool hidden = comment.contains(QLatin1String("@hide")) || comment.contains(QLatin1String("@SystemApi"));
            // A definition: top level, or inside a styleable with a format; a bare <attr name="x"/> there uses one.
            const bool defines = !format.isEmpty() || styleable.isEmpty();
            Attribute &a = d.defs[name]; // enum / flag children may follow either way (no other insertion until then)
            a.name = name;
            if (!format.isEmpty())
                a.format = format;
            if (!comment.isEmpty() && (a.doc.isEmpty() || defines))
                a.doc = plainDoc(comment);
            current = &a;
            if (!styleable.isEmpty() && !hidden) {
                Attribute use;
                use.name = name;
                if (!comment.isEmpty())
                    use.doc = plainDoc(comment); // the element's own words about it
                d.styleables[styleable].append(use);
            }
        } else if ((tag == QLatin1String("enum") || tag == QLatin1String("flag")) && current) {
            if (!comment.contains(QLatin1String("@hide")))
                current->values << name;
            current->flags = tag == QLatin1String("flag");
            if (current->format.isEmpty())
                current->format = tag;
        }
        comment.clear();
    }
}

// android/Manifest$permission's fields: android.permission.<NAME>, except the few that live elsewhere.
QList<Value> readPermissions(const QString &file)
{
    QList<Value> out;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    static const QHash<QString, QString> elsewhere{
        {QStringLiteral("ADD_VOICEMAIL"), QStringLiteral("com.android.voicemail.permission.ADD_VOICEMAIL")},
        {QStringLiteral("READ_VOICEMAIL"), QStringLiteral("com.android.voicemail.permission.READ_VOICEMAIL")},
        {QStringLiteral("WRITE_VOICEMAIL"), QStringLiteral("com.android.voicemail.permission.WRITE_VOICEMAIL")},
        {QStringLiteral("INSTALL_SHORTCUT"), QStringLiteral("com.android.launcher.permission.INSTALL_SHORTCUT")},
        {QStringLiteral("UNINSTALL_SHORTCUT"), QStringLiteral("com.android.launcher.permission.UNINSTALL_SHORTCUT")}};
    static const QRegularExpression field(QStringLiteral("<field name=\"(\\w+)\""));
    static const QRegularExpression since(QStringLiteral("since=\"(\\d+)\""));
    bool inside = false;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (!inside) {
            inside = line.contains("<class name=\"android/Manifest$permission\"");
            continue;
        }
        if (line.contains("</class>"))
            break;
        const QString l = QString::fromUtf8(line);
        const QRegularExpressionMatch m = field.match(l);
        if (!m.hasMatch() || l.contains(QLatin1String("removed=")))
            continue;
        Value v;
        v.name = elsewhere.value(m.captured(1), QStringLiteral("android.permission.") + m.captured(1));
        const QRegularExpressionMatch s = since.match(l);
        if (s.hasMatch() && s.captured(1).toInt() > 1)
            v.detail = QStringLiteral("API %1").arg(s.captured(1));
        v.deprecated = l.contains(QLatin1String("deprecated="));
        out << v;
    }
    return out;
}

const Data &dataFor(const QString &dir)
{
    static QHash<QString, Data> cache;
    auto it = cache.find(dir);
    if (it != cache.end())
        return it.value();
    Data d;
    if (!dir.isEmpty()) {
        readAttrs(dir + kAttrs, d);
        d.permissions = readPermissions(dir + QStringLiteral("/data/api-versions.xml"));
        for (const char *list : {"features", "categories", "activity_actions", "broadcast_actions", "service_actions"})
            d.lists.insert(QLatin1String(list), readList(dir + QStringLiteral("/data/") + QLatin1String(list) + QStringLiteral(".txt")));
    }
    return cache.insert(dir, d).value();
}

QString styleableFor(const QString &element, const QString &parent)
{
    if (element == QLatin1String("manifest"))
        return QStringLiteral("AndroidManifest");
    static const QHash<QString, QString> special{
        {QStringLiteral("uses-permission-sdk-23"), QStringLiteral("UsesPermission")},
        {QStringLiteral("screen"), QStringLiteral("CompatibleScreensScreen")},
        {QStringLiteral("input-type"), QStringLiteral("SupportsInputInputType")},
        {QStringLiteral("inherit-from"), QStringLiteral("AttributionInheritFrom")},
        {QStringLiteral("fingerprint-prefix"), QStringLiteral("InstallConstraintsFingerprintPrefix")}};
    QString camel = special.value(element);
    if (camel.isEmpty()) {
        for (const QString &part : element.split(QLatin1Char('-'), Qt::SkipEmptyParts))
            camel += part.left(1).toUpper() + part.mid(1);
        if (parent == QLatin1String("queries") && element != QLatin1String("queries"))
            camel.prepend(QStringLiteral("Queries"));
    }
    return QStringLiteral("AndroidManifest") + camel;
}

} // namespace

QString platformDir(const QString &sdk, const QString &compileSdk)
{
    if (sdk.isEmpty())
        return {};
    const QDir platforms(sdk + QStringLiteral("/platforms"));
    if (!compileSdk.isEmpty()) {
        QString wanted = compileSdk;
        if (!wanted.contains(QLatin1Char('.')) && wanted.toInt() >= 37) // the SDK names platforms from API 37 on "android-37.0"
            wanted += QStringLiteral(".0");
        for (const QString &name : {QStringLiteral("android-") + wanted, QStringLiteral("android-") + compileSdk})
            if (QFileInfo::exists(platforms.filePath(name) + kAttrs))
                return platforms.filePath(name);
    }
    QString best, bestVersion;
    for (const QString &name : platforms.entryList({QStringLiteral("android-*")}, QDir::Dirs)) {
        const QString version = name.mid(8);
        if (QFileInfo::exists(platforms.filePath(name) + kAttrs) && (best.isEmpty() || JvmTools::compareVersions(version, bestVersion) > 0)) {
            best = platforms.filePath(name);
            bestVersion = version;
        }
    }
    return best;
}

QStringList children(const QString &element)
{
    static const QHash<QString, QStringList> table{
        {QStringLiteral(""), {QStringLiteral("manifest")}},
        {QStringLiteral("manifest"),
         {QStringLiteral("application"), QStringLiteral("uses-permission"), QStringLiteral("uses-permission-sdk-23"), QStringLiteral("permission"),
          QStringLiteral("permission-group"), QStringLiteral("permission-tree"), QStringLiteral("uses-feature"), QStringLiteral("uses-sdk"),
          QStringLiteral("uses-configuration"), QStringLiteral("supports-screens"), QStringLiteral("compatible-screens"),
          QStringLiteral("supports-gl-texture"), QStringLiteral("instrumentation"), QStringLiteral("queries"), QStringLiteral("attribution")}},
        {QStringLiteral("application"),
         {QStringLiteral("activity"), QStringLiteral("activity-alias"), QStringLiteral("service"), QStringLiteral("receiver"),
          QStringLiteral("provider"), QStringLiteral("meta-data"), QStringLiteral("uses-library"), QStringLiteral("uses-native-library"),
          QStringLiteral("profileable"), QStringLiteral("property")}},
        {QStringLiteral("activity"), {QStringLiteral("intent-filter"), QStringLiteral("meta-data"), QStringLiteral("layout"), QStringLiteral("property")}},
        {QStringLiteral("activity-alias"), {QStringLiteral("intent-filter"), QStringLiteral("meta-data"), QStringLiteral("property")}},
        {QStringLiteral("service"), {QStringLiteral("intent-filter"), QStringLiteral("meta-data"), QStringLiteral("property")}},
        {QStringLiteral("receiver"), {QStringLiteral("intent-filter"), QStringLiteral("meta-data"), QStringLiteral("property")}},
        {QStringLiteral("provider"),
         {QStringLiteral("grant-uri-permission"), QStringLiteral("path-permission"), QStringLiteral("meta-data"), QStringLiteral("intent-filter"),
          QStringLiteral("property")}},
        {QStringLiteral("intent-filter"), {QStringLiteral("action"), QStringLiteral("category"), QStringLiteral("data"), QStringLiteral("uri-relative-filter-group")}},
        {QStringLiteral("uri-relative-filter-group"), {QStringLiteral("data")}},
        {QStringLiteral("queries"), {QStringLiteral("package"), QStringLiteral("intent"), QStringLiteral("provider")}},
        {QStringLiteral("intent"), {QStringLiteral("action"), QStringLiteral("category"), QStringLiteral("data")}},
        {QStringLiteral("compatible-screens"), {QStringLiteral("screen")}},
        {QStringLiteral("uses-permission"), {QStringLiteral("required-feature"), QStringLiteral("required-not-feature")}},
        {QStringLiteral("attribution"), {QStringLiteral("inherit-from")}}};
    return table.value(element);
}

QList<Attribute> attributes(const QString &platformDir, const QString &element, const QString &parent)
{
    const Data &d = dataFor(platformDir);
    QList<Attribute> out;
    for (const Attribute &use : d.styleables.value(styleableFor(element, parent))) {
        Attribute a = d.defs.value(use.name);
        a.name = use.name;
        if (!use.doc.isEmpty())
            a.doc = use.doc;
        out << a;
    }
    return out;
}

QList<Value> values(const QString &platformDir, const QString &element, const QString &parent, const QString &attribute)
{
    const Data &d = dataFor(platformDir);
    QList<Value> out;
    auto list = [&](const char *name, const QString &detail) {
        for (const QString &v : d.lists.value(QLatin1String(name)))
            out.append({v, detail, false});
    };
    if (attribute == QLatin1String("name")) {
        if (element.startsWith(QLatin1String("uses-permission")))
            return d.permissions;
        if (element == QLatin1String("uses-feature"))
            list("features", QStringLiteral("feature"));
        else if (element == QLatin1String("category"))
            list("categories", QStringLiteral("category"));
        else if (element == QLatin1String("action")) {
            list("activity_actions", QStringLiteral("activity action"));
            list("broadcast_actions", QStringLiteral("broadcast action"));
            list("service_actions", QStringLiteral("service action"));
        }
        if (!out.isEmpty() || parent.isEmpty())
            return out;
    }
    if (attribute == QLatin1String("permission") || attribute == QLatin1String("readPermission") || attribute == QLatin1String("writePermission"))
        return d.permissions;
    for (const Attribute &a : attributes(platformDir, element, parent)) {
        if (a.name != attribute)
            continue;
        for (const QString &v : a.values)
            out.append({v, a.flags ? QStringLiteral("flag") : QStringLiteral("enum"), false});
        if (a.values.isEmpty() && a.format.split(QLatin1Char('|')).contains(QLatin1String("boolean")))
            out.append({{QStringLiteral("true"), QStringLiteral("boolean"), false}, {QStringLiteral("false"), QStringLiteral("boolean"), false}});
    }
    return out;
}

Where whereIn(const QString &text)
{
    Where w;
    QStringList stack;
    enum State { Text, TagName, InTag, AttrName, AfterEq, InValue } state = Text;
    QString tag, attr, value;
    QChar quote;
    const int n = int(text.size());
    for (int i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        switch (state) {
        case Text:
            if (c != QLatin1Char('<'))
                break;
            if (text.mid(i, 4) == QLatin1String("<!--")) {
                const int end = int(text.indexOf(QLatin1String("-->"), i + 4));
                if (end < 0)
                    return w; // in a comment
                i = end + 2;
            } else if (i + 1 < n && (text.at(i + 1) == QLatin1Char('?') || text.at(i + 1) == QLatin1Char('!'))) {
                const int end = int(text.indexOf(QLatin1Char('>'), i));
                if (end < 0)
                    return w;
                i = end;
            } else if (i + 1 < n && text.at(i + 1) == QLatin1Char('/')) {
                const int end = int(text.indexOf(QLatin1Char('>'), i));
                if (end < 0)
                    return w;
                const QString name = text.mid(i + 2, end - i - 2).trimmed();
                const int at = int(stack.lastIndexOf(name));
                if (at >= 0)
                    stack = stack.mid(0, at);
                i = end;
            } else {
                state = TagName;
                tag.clear();
            }
            break;
        case TagName:
            if (c.isSpace()) {
                state = InTag;
                w.present.clear();
            } else if (c == QLatin1Char('>')) {
                stack << tag;
                state = Text;
            } else if (c == QLatin1Char('/')) {
                state = InTag;
                w.present.clear();
            } else {
                tag += c;
            }
            break;
        case InTag:
        case AttrName:
            if (c == QLatin1Char('>')) {
                if (i > 0 && text.at(i - 1) != QLatin1Char('/'))
                    stack << tag;
                state = Text;
            } else if (c == QLatin1Char('=')) {
                state = AfterEq;
            } else if (c.isSpace()) {
                if (state == AttrName)
                    state = InTag;
            } else if (c != QLatin1Char('/')) {
                if (state == InTag)
                    attr.clear();
                attr += c;
                state = AttrName;
            }
            break;
        case AfterEq:
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = c;
                value.clear();
                state = InValue;
            }
            break;
        case InValue:
            if (c == quote) {
                w.present << attr.section(QLatin1Char(':'), -1);
                attr.clear();
                state = InTag;
            } else {
                value += c;
            }
            break;
        }
    }
    const QString parent = stack.isEmpty() ? QString() : stack.last();
    switch (state) {
    case TagName:
        w.kind = Where::Element;
        w.element = parent;
        w.typed = tag;
        break;
    case InTag:
    case AttrName: {
        const QString partial = state == AttrName ? attr : QString();
        if (!partial.isEmpty() && partial != QLatin1String("android:") && !QStringLiteral("android:").startsWith(partial))
            return w; // tools:… or another namespace
        w.kind = Where::Attribute;
        w.element = tag;
        w.parent = parent;
        w.prefixed = partial == QLatin1String("android:");
        if (!w.prefixed)
            w.typed = partial;
        break;
    }
    case InValue:
        if (!attr.startsWith(QLatin1String("android:")))
            return w;
        w.kind = Where::Value;
        w.element = tag;
        w.parent = parent;
        w.attribute = attr.mid(8);
        w.typed = value.section(QLatin1Char('|'), -1); // flags: the one after the last '|'
        break;
    default:
        break;
    }
    return w;
}

} // namespace AndroidManifestSchema
