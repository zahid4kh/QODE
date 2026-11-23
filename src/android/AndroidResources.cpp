#include "android/AndroidResources.h"

#include "android/AndroidProject.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>

namespace AndroidResources {

namespace {

// Folders whose files are one resource each (the folder name before its qualifiers).
const QSet<QString> &fileTypes()
{
    static const QSet<QString> t{QStringLiteral("drawable"), QStringLiteral("mipmap"), QStringLiteral("layout"), QStringLiteral("font"),
                                 QStringLiteral("raw"), QStringLiteral("xml"), QStringLiteral("menu"), QStringLiteral("anim"),
                                 QStringLiteral("animator"), QStringLiteral("color"), QStringLiteral("navigation"),
                                 QStringLiteral("transition"), QStringLiteral("interpolator")};
    return t;
}

// The R class of an element of a values file; "" for what is not a resource (<public>, <eat-comment>, <macro> …).
QString valuesType(const QString &tag)
{
    static const QHash<QString, QString> t{
        {QStringLiteral("string"), QStringLiteral("string")},   {QStringLiteral("plurals"), QStringLiteral("plurals")},
        {QStringLiteral("color"), QStringLiteral("color")},     {QStringLiteral("dimen"), QStringLiteral("dimen")},
        {QStringLiteral("style"), QStringLiteral("style")},     {QStringLiteral("bool"), QStringLiteral("bool")},
        {QStringLiteral("integer"), QStringLiteral("integer")}, {QStringLiteral("fraction"), QStringLiteral("fraction")},
        {QStringLiteral("array"), QStringLiteral("array")},     {QStringLiteral("string-array"), QStringLiteral("array")},
        {QStringLiteral("integer-array"), QStringLiteral("array")}, {QStringLiteral("attr"), QStringLiteral("attr")},
        {QStringLiteral("id"), QStringLiteral("id")},           {QStringLiteral("drawable"), QStringLiteral("drawable")},
        {QStringLiteral("declare-styleable"), QStringLiteral("styleable")}};
    return t.value(tag);
}

QString shortened(const QString &text)
{
    QString s = text.simplified();
    if (s.size() > 80)
        s = s.left(79) + QChar(0x2026);
    return s;
}

QList<Item> readValues(const QString &path, const QString &folder)
{
    QList<Item> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    QXmlStreamReader r(&f);
    int depth = 0;
    auto add = [&](const QString &type, const QString &name, int line, const QString &value) {
        if (type.isEmpty() || name.isEmpty() || name.contains(QLatin1Char(':'))) // android:attr references are not ours
            return;
        out.append({type, name, path, line, folder, value});
    };
    while (!r.atEnd()) {
        r.readNext();
        if (r.isEndElement()) {
            --depth;
            continue;
        }
        if (!r.isStartElement())
            continue;
        ++depth;
        if (depth != 2) // the children of <resources>
            continue;
        const QString tag = r.name().toString();
        const QString name = r.attributes().value(QLatin1String("name")).toString();
        const int line = int(r.lineNumber());
        QString type = tag == QLatin1String("item") ? r.attributes().value(QLatin1String("type")).toString() : valuesType(tag);
        if (type == QLatin1String("styleable")) { // R.styleable.X, X_attr for each <attr>, and the attrs it defines
            add(type, name, line, QString());
            while (!r.atEnd()) {
                r.readNext();
                if (r.isEndElement() && --depth < 2)
                    break;
                if (!r.isStartElement())
                    continue;
                ++depth;
                if (depth == 3 && r.name() == QLatin1String("attr")) {
                    const QString attr = r.attributes().value(QLatin1String("name")).toString();
                    add(type, name + QLatin1Char('_') + QString(attr).replace(QLatin1Char(':'), QLatin1Char('_')), int(r.lineNumber()), QString());
                    if (!attr.contains(QLatin1Char(':')))
                        add(QStringLiteral("attr"), attr, int(r.lineNumber()), QString());
                }
            }
            continue;
        }
        QString value;
        if (type == QLatin1String("style")) {
            const QString parent = r.attributes().value(QLatin1String("parent")).toString();
            if (!parent.isEmpty())
                value = QStringLiteral("parent: ") + parent;
        } else if (type == QLatin1String("plurals") || type == QLatin1String("array") || type == QLatin1String("attr")) {
            // the children are items / enums: the first item says enough
        } else if (!type.isEmpty()) {
            value = shortened(r.readElementText(QXmlStreamReader::IncludeChildElements));
            --depth; // readElementText consumed the end element
        }
        add(type, name, line, value);
    }
    return out;
}

// "@+id/name" in a layout, menu or navigation graph: the ids they create.
QList<Item> readIds(const QString &path, const QString &folder)
{
    QList<Item> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    static const QRegularExpression re(QStringLiteral("@\\+id/([\\w.]+)"));
    int line = 0;
    while (!f.atEnd()) {
        ++line;
        const QString text = QString::fromUtf8(f.readLine());
        if (!text.contains(QLatin1String("@+id/")))
            continue;
        for (auto it = re.globalMatch(text); it.hasNext();)
            out.append({QStringLiteral("id"), it.next().captured(1), path, line, folder, QString()});
    }
    return out;
}

QList<Item> readFile(const QString &path, const QString &folder)
{
    const QString kind = folder.section(QLatin1Char('-'), 0, 0);
    if (kind == QLatin1String("values"))
        return path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive) ? readValues(path, folder) : QList<Item>();
    if (!fileTypes().contains(kind))
        return {};
    const QString file = QFileInfo(path).fileName();
    const QString name = file.section(QLatin1Char('.'), 0, 0); // "button.9.png" → button
    if (name.isEmpty())
        return {};
    QList<Item> out{{kind, name, path, 1, folder, QString()}};
    if (file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        out += readIds(path, folder);
    return out;
}

struct FileData {
    qint64 stamp = 0, size = -1;
    QList<Item> items;
};
struct State {
    qint64 checked = 0;
    QHash<QString, FileData> files;
    QList<Item> merged;
};

QHash<QString, State> &cache()
{
    static QHash<QString, State> c;
    return c;
}

// <module>/src/<set>/res of every module, each once.
QStringList resDirs(const AndroidProject &project)
{
    QStringList out;
    QSet<QString> seen;
    for (const AndroidProject::Module &m : project.modules()) {
        if (seen.contains(m.dir))
            continue;
        seen.insert(m.dir);
        const QDir src(m.dir + QStringLiteral("/src"));
        for (const QString &set : src.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString res = src.filePath(set) + QStringLiteral("/res");
            if (QFileInfo(res).isDir())
                out << res;
        }
    }
    return out;
}

} // namespace

QList<Item> all(const AndroidProject &project)
{
    if (!project.isValid())
        return {};
    State &s = cache()[project.root()];
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (s.checked && now - s.checked < 1500)
        return s.merged;
    s.checked = now;
    bool changed = false;
    QSet<QString> present;
    for (const QString &res : resDirs(project)) {
        const QDir dir(res);
        for (const QString &folder : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString kind = folder.section(QLatin1Char('-'), 0, 0);
            if (kind != QLatin1String("values") && !fileTypes().contains(kind))
                continue;
            const QDir sub(dir.filePath(folder));
            for (const QFileInfo &fi : sub.entryInfoList(QDir::Files, QDir::Name)) {
                const QString path = fi.absoluteFilePath();
                present.insert(path);
                FileData &d = s.files[path];
                const qint64 stamp = fi.lastModified().toMSecsSinceEpoch();
                if (d.stamp == stamp && d.size == fi.size())
                    continue;
                d.stamp = stamp;
                d.size = fi.size();
                d.items = readFile(path, folder);
                changed = true;
            }
        }
    }
    for (auto it = s.files.begin(); it != s.files.end();) {
        if (present.contains(it.key())) {
            ++it;
            continue;
        }
        it = s.files.erase(it);
        changed = true;
    }
    if (changed) {
        s.merged.clear();
        for (const FileData &d : std::as_const(s.files))
            s.merged += d.items;
        // the default folder first, so a name's first declaration is its default value
        std::stable_sort(s.merged.begin(), s.merged.end(), [](const Item &a, const Item &b) {
            if (a.type != b.type)
                return a.type < b.type;
            if (a.name != b.name)
                return a.name < b.name;
            return a.folder.size() != b.folder.size() ? a.folder.size() < b.folder.size() : a.folder < b.folder;
        });
    }
    return s.merged;
}

void invalidate(const QString &projectRoot)
{
    auto it = cache().find(projectRoot);
    if (it != cache().end())
        it->checked = 0;
}

QStringList types(const QList<Item> &items)
{
    QStringList out;
    for (const Item &i : items)
        if (out.isEmpty() || out.last() != i.type)
            out << i.type;
    out.removeDuplicates();
    out.sort();
    return out;
}

QString field(const QString &name)
{
    QString f = name;
    for (QChar &c : f)
        if (c == QLatin1Char('.') || c == QLatin1Char('-') || c == QLatin1Char(':'))
            c = QLatin1Char('_');
    return f;
}

QList<Item> find(const QList<Item> &items, const QString &type, const QString &name)
{
    QList<Item> out;
    const QString f = field(name);
    for (const Item &i : items)
        if (i.type == type && field(i.name) == f)
            out << i;
    return out;
}

Context contextOf(const QString &beforeWord, bool xml)
{
    Context c;
    c.xml = xml;
    if (!xml) {
        static const QRegularExpression re(QStringLiteral("(?:^|[^\\w.])((?:\\w+\\.)*)R\\.(?:(\\w+)\\.)?$"));
        const QRegularExpressionMatch m = re.match(beforeWord);
        if (!m.hasMatch() || m.captured(1) == QLatin1String("android."))
            return c;
        c.kind = m.captured(2).isEmpty() ? Context::Types : Context::Names;
        c.type = m.captured(2);
        return c;
    }
    static const QRegularExpression types(QStringLiteral("(?:^|[\"'>\\s])@\\+?$"));
    if (types.match(beforeWord).hasMatch()) {
        c.kind = Context::Types;
        return c;
    }
    static const QRegularExpression names(QStringLiteral("(?:^|[\"'>\\s])@\\+?(?:([\\w.]+):)?(\\w+)/((?:\\w+\\.)*)$"));
    QRegularExpressionMatch m = names.match(beforeWord);
    if (m.hasMatch()) {
        if (!m.captured(1).isEmpty()) // @android:string/ …: the platform's
            return c;
        c.kind = Context::Names;
        c.type = m.captured(2);
        c.dotted = m.captured(3);
        return c;
    }
    static const QRegularExpression attrs(QStringLiteral("(?:^|[\"'>\\s])\\?(?:([\\w.]+):)?(?:attr/)?((?:\\w+\\.)*)$"));
    m = attrs.match(beforeWord);
    if (m.hasMatch() && m.captured(1).isEmpty()) {
        c.kind = Context::Names;
        c.type = QStringLiteral("attr");
        c.dotted = m.captured(2);
    }
    return c;
}

Ref refAt(const QString &lineText, int column, bool xml)
{
    if (!xml) {
        static const QRegularExpression re(QStringLiteral("\\bR\\.(\\w+)\\.(\\w+)"));
        for (auto it = re.globalMatch(lineText); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            if (column < m.capturedStart() || column > m.capturedEnd())
                continue;
            const QString before = lineText.left(m.capturedStart());
            static const QRegularExpression pkg(QStringLiteral("(?:^|[^\\w.])((?:\\w+\\.)*)$"));
            const QRegularExpressionMatch p = pkg.match(before);
            if ((p.hasMatch() && p.captured(1) == QLatin1String("android.")) || before.endsWith(QLatin1Char('_')))
                return {};
            return {m.captured(1), m.captured(2), int(m.capturedStart()), int(m.capturedEnd())};
        }
        return {};
    }
    static const QRegularExpression re(QStringLiteral("@\\+?(?:([\\w.]+):)?(\\w+)/([\\w.]+)|(?<=[\"'>\\s])\\?(?:([\\w.]+):)?(?:attr/)?([\\w.]+)"));
    for (auto it = re.globalMatch(lineText); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        if (column < m.capturedStart() || column > m.capturedEnd())
            continue;
        if (!m.captured(5).isEmpty())
            return m.captured(4).isEmpty() ? Ref{QStringLiteral("attr"), m.captured(5), int(m.capturedStart()), int(m.capturedEnd())} : Ref{};
        return m.captured(1).isEmpty() ? Ref{m.captured(2), m.captured(3), int(m.capturedStart()), int(m.capturedEnd())} : Ref{};
    }
    return {};
}

QColor parseHex(const QString &textIn)
{
    QString t = textIn.trimmed();
    if (!t.startsWith(QLatin1Char('#')))
        return {};
    t = t.mid(1);
    bool ok = false;
    const uint v = t.toUInt(&ok, 16);
    if (!ok)
        return {};
    auto nibble = [v](int i) { return int((v >> (4 * i)) & 0xF) * 17; };
    switch (t.size()) {
    case 3: return QColor(nibble(2), nibble(1), nibble(0));
    case 4: return QColor(nibble(2), nibble(1), nibble(0), nibble(3));
    case 6: return QColor(int((v >> 16) & 0xFF), int((v >> 8) & 0xFF), int(v & 0xFF));
    case 8: return QColor(int((v >> 16) & 0xFF), int((v >> 8) & 0xFF), int(v & 0xFF), int(v >> 24));
    default: return {};
    }
}

QColor resolveColor(const QList<Item> &items, const QString &valueIn)
{
    QString value = valueIn.trimmed();
    for (int depth = 0; depth < 8; ++depth) {
        if (value.startsWith(QLatin1Char('#')))
            return parseHex(value);
        if (value.startsWith(QLatin1String("@android:color/"))) {
            const QString n = value.mid(15);
            if (n == QLatin1String("black"))
                return QColor(0, 0, 0);
            if (n == QLatin1String("white"))
                return QColor(255, 255, 255);
            if (n == QLatin1String("transparent"))
                return QColor(0, 0, 0, 0);
            return {};
        }
        if (!value.startsWith(QLatin1String("@color/")))
            return {};
        const QList<Item> hits = find(items, QStringLiteral("color"), value.mid(7));
        if (hits.isEmpty() || hits.first().value.isEmpty()) // a state list file has no value
            return {};
        value = hits.first().value;
    }
    return {};
}

QString colorText(const QString &original, const QColor &c)
{
    const QString o = original.trimmed();
    auto hex = [&c](bool alpha) {
        QString s = alpha ? QStringLiteral("%1").arg(c.alpha(), 2, 16, QLatin1Char('0')) : QString();
        s += QStringLiteral("%1%2%3").arg(c.red(), 2, 16, QLatin1Char('0')).arg(c.green(), 2, 16, QLatin1Char('0')).arg(c.blue(), 2, 16, QLatin1Char('0'));
        return s;
    };
    if (o.startsWith(QLatin1Char('#'))) {
        static const QRegularExpression lower(QStringLiteral("[a-f]"));
        const int digits = int(o.size()) - 1;
        const bool alpha = c.alpha() != 255 || digits == 4 || digits == 8;
        const QString h = hex(alpha);
        return QLatin1Char('#') + (lower.match(o.mid(1)).hasMatch() ? h : h.toUpper());
    }
    const QString prefix = o.startsWith(QLatin1String("0X")) ? QStringLiteral("0X") : QStringLiteral("0x");
    const QString literal = prefix + hex(true).toUpper();
    return o.startsWith(QLatin1String("Color.")) ? QStringLiteral("Color(%1)").arg(literal) : literal;
}

QList<ColorSpan> colorSpans(const QString &text, bool kotlin)
{
    QList<ColorSpan> out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    if (!kotlin) {
        static const QRegularExpression re(QStringLiteral("(?<=[\">\\s])#(?:[0-9A-Fa-f]{8}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{4}|[0-9A-Fa-f]{3})(?=[\"<\\s]|$)"));
        for (int i = 0; i < lines.size(); ++i) {
            if (!lines[i].contains(QLatin1Char('#')))
                continue;
            for (auto it = re.globalMatch(lines[i]); it.hasNext();) {
                const QRegularExpressionMatch m = it.next();
                out.append({i, int(m.capturedStart()), int(m.capturedEnd()), parseHex(m.captured())});
            }
        }
        return out;
    }
    static const QRegularExpression literal(QStringLiteral("\\bColor\\(\\s*(0[xX](?:[0-9A-Fa-f]{8}|[0-9A-Fa-f]{6}))[uU]?[lL]?\\s*\\)"));
    static const QRegularExpression named(QStringLiteral("\\bColor\\.(Black|DarkGray|Gray|LightGray|White|Red|Green|Blue|Yellow|Cyan|Magenta|Transparent)\\b"));
    static const QHash<QString, QRgb> names{
        {QStringLiteral("Black"), 0xFF000000},  {QStringLiteral("DarkGray"), 0xFF444444}, {QStringLiteral("Gray"), 0xFF888888},
        {QStringLiteral("LightGray"), 0xFFCCCCCC}, {QStringLiteral("White"), 0xFFFFFFFF}, {QStringLiteral("Red"), 0xFFFF0000},
        {QStringLiteral("Green"), 0xFF00FF00},  {QStringLiteral("Blue"), 0xFF0000FF},     {QStringLiteral("Yellow"), 0xFFFFFF00},
        {QStringLiteral("Cyan"), 0xFF00FFFF},   {QStringLiteral("Magenta"), 0xFFFF00FF},  {QStringLiteral("Transparent"), 0x00000000}};
    for (int i = 0; i < lines.size(); ++i) {
        const QString &l = lines[i];
        if (!l.contains(QLatin1String("Color")) || l.trimmed().startsWith(QLatin1String("import ")))
            continue;
        for (auto it = literal.globalMatch(l); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString digits = m.captured(1).mid(2);
            // Compose's Color(Int) / Color(Long) is ARGB: six digits mean alpha 0 (transparent), as on the device.
            const uint v = digits.toUInt(nullptr, 16);
            out.append({i, int(m.capturedStart(1)), int(m.capturedEnd(1)), QColor::fromRgba(digits.size() == 8 ? QRgb(v) : QRgb(v & 0xFFFFFF))});
        }
        for (auto it = named.globalMatch(l); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            out.append({i, int(m.capturedStart()), int(m.capturedEnd()), QColor::fromRgba(names.value(m.captured(1)))});
        }
    }
    std::sort(out.begin(), out.end(), [](const ColorSpan &a, const ColorSpan &b) { return a.line != b.line ? a.line < b.line : a.start < b.start; });
    return out;
}

bool isVectorDrawable(const QString &path, const QString &text)
{
    if (!path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        return false;
    const QString folder = QFileInfo(path).absoluteDir().dirName();
    if (!folder.startsWith(QLatin1String("drawable")) && !folder.startsWith(QLatin1String("mipmap")))
        return false;
    static const QRegularExpression root(QStringLiteral("^\\s*(?:<\\?.*?\\?>\\s*)?(?:<!--.*?-->\\s*)*<vector\\b"),
                                         QRegularExpression::DotMatchesEverythingOption);
    return root.match(text.left(4000)).hasMatch();
}

// --- VectorDrawable → SVG ----------------------------------------------------------------------------------------

namespace {

struct Node {
    QString tag;
    QHash<QString, QString> attrs; // local names ("pathData", "fillColor"; aapt:attr's "name" keeps its prefix)
    QList<Node> children;
};

Node readNode(QXmlStreamReader &r)
{
    Node n;
    n.tag = r.name().toString();
    for (const QXmlStreamAttribute &a : r.attributes())
        n.attrs.insert(n.tag == QLatin1String("attr") && a.name() == QLatin1String("name") ? QStringLiteral("name") : a.name().toString(),
                       a.value().toString());
    if (n.tag == QLatin1String("attr")) // aapt:attr name="android:fillColor": keep the attribute it sets, without prefix
        n.attrs.insert(QStringLiteral("name"), n.attrs.value(QStringLiteral("name")).section(QLatin1Char(':'), -1));
    while (!r.atEnd()) {
        r.readNext();
        if (r.isEndElement())
            break;
        if (r.isStartElement())
            n.children.append(readNode(r));
    }
    return n;
}

double number(const QString &s, double fallback)
{
    static const QRegularExpression re(QStringLiteral("^\\s*(-?[0-9]*\\.?[0-9]+(?:[eE][-+]?[0-9]+)?)"));
    const QRegularExpressionMatch m = re.match(s);
    return m.hasMatch() ? m.captured(1).toDouble() : fallback;
}

QString num(double v) { return QString::number(v, 'g', 8); }

class SvgWriter
{
public:
    SvgWriter(const std::function<QColor(const QString &)> &color, QXmlStreamWriter &w) : m_color(color), m_w(w) {}
    QColor tint;
    bool tinted = false;

    QColor colorOf(const QString &value) const
    {
        const QString v = value.trimmed();
        if (v.isEmpty())
            return {};
        if (v.startsWith(QLatin1Char('#')))
            return parseHex(v);
        if (v.startsWith(QLatin1Char('?')))
            return QColor(128, 128, 128); // a theme attribute: its value depends on the theme
        const QColor c = m_color ? m_color(v) : QColor();
        return c.isValid() ? c : QColor(128, 128, 128);
    }

    // The gradients and clip paths go first, so every reference is defined before it is used.
    void defs(const Node &n)
    {
        for (const Node &c : n.children) {
            if (c.tag == QLatin1String("clip-path")) {
                const QString id = QStringLiteral("c%1").arg(++m_clips);
                m_clipIds.insert(&c, id);
                m_w.writeStartElement(QStringLiteral("clipPath"));
                m_w.writeAttribute(QStringLiteral("id"), id);
                m_w.writeEmptyElement(QStringLiteral("path"));
                m_w.writeAttribute(QStringLiteral("d"), c.attrs.value(QStringLiteral("pathData")));
                m_w.writeEndElement();
            } else if (c.tag == QLatin1String("path")) {
                for (const Node &a : c.children)
                    if (a.tag == QLatin1String("attr") && !a.children.isEmpty() && a.children.first().tag == QLatin1String("gradient"))
                        gradient(&c, a.attrs.value(QStringLiteral("name")), a.children.first());
            }
            defs(c);
        }
    }

    void body(const Node &n)
    {
        int clipped = 0;
        for (const Node &c : n.children) {
            if (c.tag == QLatin1String("clip-path")) { // clips what follows it in the group
                m_w.writeStartElement(QStringLiteral("g"));
                m_w.writeAttribute(QStringLiteral("clip-path"), QStringLiteral("url(#%1)").arg(m_clipIds.value(&c)));
                ++clipped;
            } else if (c.tag == QLatin1String("group")) {
                m_w.writeStartElement(QStringLiteral("g"));
                const auto a = [&c](const char *k, double d) { return number(c.attrs.value(QLatin1String(k)), d); };
                const double px = a("pivotX", 0), py = a("pivotY", 0);
                const QString t = QStringLiteral("translate(%1 %2) rotate(%3) scale(%4 %5) translate(%6 %7)")
                                      .arg(num(a("translateX", 0) + px), num(a("translateY", 0) + py), num(a("rotation", 0)),
                                           num(a("scaleX", 1)), num(a("scaleY", 1)), num(-px), num(-py));
                m_w.writeAttribute(QStringLiteral("transform"), t);
                body(c);
                m_w.writeEndElement();
            } else if (c.tag == QLatin1String("path")) {
                path(c);
            }
        }
        for (int i = 0; i < clipped; ++i)
            m_w.writeEndElement();
    }

private:
    const std::function<QColor(const QString &)> &m_color;
    QXmlStreamWriter &m_w;
    int m_clips = 0, m_gradients = 0;
    QHash<const Node *, QString> m_clipIds;
    QHash<QPair<const Node *, QString>, QString> m_gradientIds; // (path, "fillColor" / "strokeColor") → id

    void stop(double offset, const QColor &c)
    {
        m_w.writeEmptyElement(QStringLiteral("stop"));
        m_w.writeAttribute(QStringLiteral("offset"), num(offset));
        const QColor shown = tinted ? QColor(tint.red(), tint.green(), tint.blue(), qRound(tint.alpha() * c.alphaF())) : c;
        m_w.writeAttribute(QStringLiteral("stop-color"), shown.name(QColor::HexRgb));
        m_w.writeAttribute(QStringLiteral("stop-opacity"), num(shown.alphaF()));
    }

    void gradient(const Node *path, const QString &which, const Node &g)
    {
        const auto a = [&g](const char *k, double d) { return number(g.attrs.value(QLatin1String(k)), d); };
        const QString type = g.attrs.value(QStringLiteral("type"), QStringLiteral("linear"));
        if (type == QLatin1String("sweep")) // no SVG equivalent: the path is filled with its start colour
            return;
        const QString id = QStringLiteral("g%1").arg(++m_gradients);
        m_gradientIds.insert({path, which}, id);
        const bool radial = type == QLatin1String("radial");
        m_w.writeStartElement(radial ? QStringLiteral("radialGradient") : QStringLiteral("linearGradient"));
        m_w.writeAttribute(QStringLiteral("id"), id);
        m_w.writeAttribute(QStringLiteral("gradientUnits"), QStringLiteral("userSpaceOnUse"));
        if (radial) {
            m_w.writeAttribute(QStringLiteral("cx"), num(a("centerX", 0)));
            m_w.writeAttribute(QStringLiteral("cy"), num(a("centerY", 0)));
            m_w.writeAttribute(QStringLiteral("r"), num(a("gradientRadius", 1)));
        } else {
            m_w.writeAttribute(QStringLiteral("x1"), num(a("startX", 0)));
            m_w.writeAttribute(QStringLiteral("y1"), num(a("startY", 0)));
            m_w.writeAttribute(QStringLiteral("x2"), num(a("endX", 0)));
            m_w.writeAttribute(QStringLiteral("y2"), num(a("endY", 0)));
        }
        const QString tile = g.attrs.value(QStringLiteral("tileMode"));
        if (tile == QLatin1String("repeat") || tile == QLatin1String("mirror"))
            m_w.writeAttribute(QStringLiteral("spreadMethod"), tile == QLatin1String("repeat") ? QStringLiteral("repeat") : QStringLiteral("reflect"));
        bool items = false;
        for (const Node &i : g.children)
            if (i.tag == QLatin1String("item")) {
                const QColor c = colorOf(i.attrs.value(QStringLiteral("color")));
                stop(number(i.attrs.value(QStringLiteral("offset")), 0), c.isValid() ? c : QColor(0, 0, 0, 0));
                items = true;
            }
        if (!items) {
            const QColor s = colorOf(g.attrs.value(QStringLiteral("startColor"))), e = colorOf(g.attrs.value(QStringLiteral("endColor")));
            const QColor m = colorOf(g.attrs.value(QStringLiteral("centerColor")));
            stop(0, s.isValid() ? s : QColor(0, 0, 0, 0));
            if (m.isValid())
                stop(0.5, m);
            stop(1, e.isValid() ? e : QColor(0, 0, 0, 0));
        }
        m_w.writeEndElement();
    }

    // fill / stroke of a path: a gradient, a colour (tinted), or none.
    void paint(const Node &p, const char *prop, const char *alphaProp, const QString &svg)
    {
        const double alpha = qBound(0.0, number(p.attrs.value(QLatin1String(alphaProp)), 1.0), 1.0);
        const QString id = m_gradientIds.value({&p, QLatin1String(prop)});
        if (!id.isEmpty()) {
            m_w.writeAttribute(svg, QStringLiteral("url(#%1)").arg(id));
            m_w.writeAttribute(svg + QStringLiteral("-opacity"), num(alpha));
            return;
        }
        QColor c = colorOf(p.attrs.value(QLatin1String(prop)));
        if (!c.isValid()) { // a sweep gradient: its first colour
            for (const Node &a : p.children)
                if (a.tag == QLatin1String("attr") && a.attrs.value(QStringLiteral("name")) == QLatin1String(prop) && !a.children.isEmpty()) {
                    const Node &g = a.children.first();
                    c = colorOf(g.attrs.value(QStringLiteral("startColor")));
                    for (const Node &i : g.children)
                        if (!c.isValid() && i.tag == QLatin1String("item"))
                            c = colorOf(i.attrs.value(QStringLiteral("color")));
                }
        }
        if (!c.isValid() || c.alpha() == 0) {
            m_w.writeAttribute(svg, QStringLiteral("none"));
            return;
        }
        if (tinted)
            c = QColor(tint.red(), tint.green(), tint.blue(), qRound(tint.alpha() * c.alphaF()));
        m_w.writeAttribute(svg, c.name(QColor::HexRgb));
        m_w.writeAttribute(svg + QStringLiteral("-opacity"), num(c.alphaF() * alpha));
    }

    void path(const Node &p)
    {
        const QString d = p.attrs.value(QStringLiteral("pathData"));
        if (d.isEmpty() || d.startsWith(QLatin1Char('@'))) // a path kept in a string resource: not followed
            return;
        m_w.writeEmptyElement(QStringLiteral("path"));
        m_w.writeAttribute(QStringLiteral("d"), d);
        paint(p, "fillColor", "fillAlpha", QStringLiteral("fill"));
        const double width = number(p.attrs.value(QStringLiteral("strokeWidth")), 0);
        if (width > 0) {
            paint(p, "strokeColor", "strokeAlpha", QStringLiteral("stroke"));
            m_w.writeAttribute(QStringLiteral("stroke-width"), num(width));
            const QString cap = p.attrs.value(QStringLiteral("strokeLineCap")), join = p.attrs.value(QStringLiteral("strokeLineJoin"));
            if (!cap.isEmpty())
                m_w.writeAttribute(QStringLiteral("stroke-linecap"), cap);
            if (!join.isEmpty())
                m_w.writeAttribute(QStringLiteral("stroke-linejoin"), join);
            if (p.attrs.contains(QStringLiteral("strokeMiterLimit")))
                m_w.writeAttribute(QStringLiteral("stroke-miterlimit"), num(number(p.attrs.value(QStringLiteral("strokeMiterLimit")), 4)));
        }
        if (p.attrs.value(QStringLiteral("fillType")).compare(QLatin1String("evenOdd"), Qt::CaseInsensitive) == 0)
            m_w.writeAttribute(QStringLiteral("fill-rule"), QStringLiteral("evenodd"));
    }
};

} // namespace

QString vectorToSvg(const QString &xml, const std::function<QColor(const QString &)> &color, QString *error)
{
    QXmlStreamReader r(xml);
    Node root;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement()) {
            root = readNode(r);
            break;
        }
    }
    if (r.hasError() && root.tag.isEmpty()) {
        if (error)
            *error = r.errorString();
        return {};
    }
    if (root.tag != QLatin1String("vector")) {
        if (error)
            *error = QStringLiteral("The file is not a vector drawable (its root element is <%1>).").arg(root.tag);
        return {};
    }
    const double vw = number(root.attrs.value(QStringLiteral("viewportWidth")), 24);
    const double vh = number(root.attrs.value(QStringLiteral("viewportHeight")), 24);
    const double w = number(root.attrs.value(QStringLiteral("width")), vw), h = number(root.attrs.value(QStringLiteral("height")), vh);
    QString out;
    QXmlStreamWriter wr(&out);
    SvgWriter svg(color, wr);
    const QString tint = root.attrs.value(QStringLiteral("tint"));
    if (!tint.isEmpty()) {
        svg.tint = svg.colorOf(tint);
        svg.tinted = svg.tint.isValid();
    }
    wr.writeStartElement(QStringLiteral("svg"));
    wr.writeDefaultNamespace(QStringLiteral("http://www.w3.org/2000/svg"));
    wr.writeAttribute(QStringLiteral("width"), num(w));
    wr.writeAttribute(QStringLiteral("height"), num(h));
    wr.writeAttribute(QStringLiteral("viewBox"), QStringLiteral("0 0 %1 %2").arg(num(vw), num(vh)));
    wr.writeStartElement(QStringLiteral("defs"));
    svg.defs(root);
    wr.writeEndElement();
    wr.writeStartElement(QStringLiteral("g"));
    const double alpha = number(root.attrs.value(QStringLiteral("alpha")), 1);
    if (alpha < 1)
        wr.writeAttribute(QStringLiteral("opacity"), num(alpha));
    svg.body(root);
    wr.writeEndElement();
    wr.writeEndElement();
    return out;
}

} // namespace AndroidResources
