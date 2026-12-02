#include "android/ResourceXml.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>

namespace ResourceXml {

namespace {

bool isSpace(QChar c) { return c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\n') || c == QLatin1Char('\r'); }

// At a '<' that starts a comment, processing instruction, CDATA section or DOCTYPE: the index after it (n when it is not
// closed). -1 when `i` starts an ordinary tag.
int skipSpecial(const QString &t, int i)
{
    auto after = [&t](int from, const QString &close) {
        const int at = int(t.indexOf(close, from));
        return at < 0 ? int(t.size()) : at + int(close.size());
    };
    if (t.mid(i, 4) == QLatin1String("<!--"))
        return after(i + 4, QStringLiteral("-->"));
    if (t.mid(i, 9) == QLatin1String("<![CDATA["))
        return after(i + 9, QStringLiteral("]]>"));
    if (t.mid(i, 2) == QLatin1String("<?"))
        return after(i + 2, QStringLiteral("?>"));
    if (t.mid(i, 2) == QLatin1String("<!"))
        return after(i + 2, QStringLiteral(">"));
    return -1;
}

// The '>' that ends the tag starting at `i`, outside quoted attribute values; -1 when there is none.
int tagClose(const QString &t, int i)
{
    QChar quote;
    for (int k = i + 1; k < t.size(); ++k) {
        const QChar c = t.at(k);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
        } else if (c == QLatin1Char('>')) {
            return k;
        }
    }
    return -1;
}

QString nameAt(const QString &t, int i) // the element name after '<' or '</'
{
    int k = i;
    while (k < t.size() && !isSpace(t.at(k)) && t.at(k) != QLatin1Char('>') && t.at(k) != QLatin1Char('/'))
        ++k;
    return t.mid(i, k - i);
}

QList<Attr> attrsOf(const QString &t, int from, int to)
{
    QList<Attr> out;
    static const QRegularExpression re(QStringLiteral("([\\w:.\\-]+)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')"));
    const QString slice = t.mid(from, to - from);
    for (auto it = re.globalMatch(slice); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const int g = m.capturedStart(2) >= 0 ? 2 : 3;
        Attr a;
        a.name = m.captured(1);
        a.value = m.captured(g);
        a.start = from + int(m.capturedStart(0));
        a.end = from + int(m.capturedEnd(0));
        a.valueStart = from + int(m.capturedStart(g));
        a.valueEnd = from + int(m.capturedEnd(g));
        out << a;
    }
    return out;
}

// From just after a start tag: the '<' of its end tag (elements nested inside are skipped); -1 when it is not closed.
int matchingEnd(const QString &t, int from)
{
    int depth = 1;
    int i = from;
    while (i < t.size()) {
        const int lt = int(t.indexOf(QLatin1Char('<'), i));
        if (lt < 0)
            return -1;
        const int special = skipSpecial(t, lt);
        if (special >= 0) {
            i = special;
            continue;
        }
        const int gt = tagClose(t, lt);
        if (gt < 0)
            return -1;
        if (t.at(lt + 1) == QLatin1Char('/')) {
            if (--depth == 0)
                return lt;
        } else if (t.at(gt - 1) != QLatin1Char('/')) {
            ++depth;
        }
        i = gt + 1;
    }
    return -1;
}

QString decodeEntities(const QString &s)
{
    if (!s.contains(QLatin1Char('&')))
        return s;
    static const QHash<QString, QChar> named{{QStringLiteral("lt"), QLatin1Char('<')}, {QStringLiteral("gt"), QLatin1Char('>')},
                                             {QStringLiteral("amp"), QLatin1Char('&')}, {QStringLiteral("quot"), QLatin1Char('"')},
                                             {QStringLiteral("apos"), QLatin1Char('\'')}};
    QString out;
    out.reserve(s.size());
    for (int i = 0; i < s.size(); ++i) {
        const int semi = s.at(i) == QLatin1Char('&') ? int(s.indexOf(QLatin1Char(';'), i)) : -1;
        if (semi < 0 || semi - i > 10) {
            out += s.at(i);
            continue;
        }
        const QString name = s.mid(i + 1, semi - i - 1);
        bool ok = false;
        uint code = 0;
        if (name.startsWith(QLatin1String("#x")) || name.startsWith(QLatin1String("#X")))
            code = name.mid(2).toUInt(&ok, 16);
        else if (name.startsWith(QLatin1Char('#')))
            code = name.mid(1).toUInt(&ok, 10);
        if (ok) {
            const char32_t c = char32_t(code);
            out += QString::fromUcs4(&c, 1);
        } else if (named.contains(name)) {
            out += named.value(name);
        } else {
            out += s.mid(i, semi - i + 1);
        }
        i = semi;
    }
    return out;
}

// Lines after the first get `indent` in front.
QString indented(const QString &xml, const QString &indent, const QString &eol)
{
    QStringList lines = xml.split(QLatin1Char('\n'));
    for (int i = 1; i < lines.size(); ++i)
        lines[i] = indent + lines[i];
    return lines.join(eol);
}

} // namespace

const Attr *Entry::attr(const QString &n) const
{
    for (const Attr &a : attrs)
        if (a.name == n)
            return &a;
    return nullptr;
}

bool Entry::translatable() const
{
    const Attr *a = attr(QStringLiteral("translatable"));
    return !a || a->value.trimmed() != QLatin1String("false");
}

const Entry *File::find(const QString &type, const QString &name) const
{
    for (const Entry &e : entries)
        if (e.type == type && e.name == name)
            return &e;
    return nullptr;
}

QString typeOf(const QString &tag, const QString &itemType)
{
    if (tag == QLatin1String("item"))
        return itemType;
    if (tag == QLatin1String("string-array") || tag == QLatin1String("integer-array"))
        return QStringLiteral("array");
    if (tag == QLatin1String("declare-styleable"))
        return QStringLiteral("styleable");
    static const QStringList same{QStringLiteral("string"), QStringLiteral("plurals"), QStringLiteral("color"), QStringLiteral("dimen"),
                                  QStringLiteral("style"),  QStringLiteral("bool"),    QStringLiteral("integer"), QStringLiteral("fraction"),
                                  QStringLiteral("array"),  QStringLiteral("attr"),    QStringLiteral("id"),      QStringLiteral("drawable")};
    return same.contains(tag) ? tag : QString();
}

QString tagOf(const QString &type)
{
    if (type == QLatin1String("array"))
        return QStringLiteral("string-array");
    if (type == QLatin1String("styleable"))
        return QStringLiteral("declare-styleable");
    return type;
}

File parse(const QString &text)
{
    File f;
    const int n = int(text.size());
    if (text.contains(QLatin1String("\r\n")))
        f.eol = QStringLiteral("\r\n");
    int i = 0;
    while (true) { // the root
        const int lt = int(text.indexOf(QLatin1Char('<'), i));
        if (lt < 0)
            return f;
        const int special = skipSpecial(text, lt);
        if (special >= 0) {
            i = special;
            continue;
        }
        if (nameAt(text, lt + 1) != QLatin1String("resources"))
            return f;
        const int gt = tagClose(text, lt);
        if (gt < 0)
            return f;
        f.valid = true;
        if (text.at(gt - 1) == QLatin1Char('/'))
            return f;
        f.rootOpenEnd = gt + 1;
        i = gt + 1;
        break;
    }
    while (i < n) {
        const int lt = int(text.indexOf(QLatin1Char('<'), i));
        if (lt < 0)
            break;
        const int special = skipSpecial(text, lt);
        if (special >= 0) {
            i = special;
            continue;
        }
        if (text.mid(lt, 2) == QLatin1String("</")) {
            f.rootClose = lt;
            break;
        }
        const int gt = tagClose(text, lt);
        if (gt < 0)
            break;
        Entry e;
        e.tag = nameAt(text, lt + 1);
        e.start = lt;
        e.tagEnd = gt + 1;
        e.selfClosing = text.at(gt - 1) == QLatin1Char('/');
        e.attrs = attrsOf(text, lt + 1 + int(e.tag.size()), e.selfClosing ? gt - 1 : gt);
        if (const Attr *a = e.attr(QStringLiteral("name")))
            e.name = a->value;
        const Attr *itemType = e.attr(QStringLiteral("type"));
        e.type = typeOf(e.tag, itemType ? itemType->value : QString());
        if (e.selfClosing) {
            e.innerStart = e.innerEnd = e.end = gt + 1;
        } else {
            const int close = matchingEnd(text, gt + 1);
            if (close < 0)
                break;
            e.innerStart = gt + 1;
            e.innerEnd = close;
            const int closeGt = tagClose(text, close);
            e.end = closeGt < 0 ? n : closeGt + 1;
            if (e.tag == QLatin1String("plurals") || e.tag.endsWith(QLatin1String("array"))) {
                int k = e.innerStart;
                while (k < e.innerEnd) {
                    const int ilt = int(text.indexOf(QLatin1Char('<'), k));
                    if (ilt < 0 || ilt >= e.innerEnd)
                        break;
                    const int sp = skipSpecial(text, ilt);
                    if (sp >= 0) {
                        k = sp;
                        continue;
                    }
                    const int igt = tagClose(text, ilt);
                    if (igt < 0 || text.at(ilt + 1) == QLatin1Char('/'))
                        break;
                    Item it;
                    it.start = ilt;
                    const QList<Attr> ia = attrsOf(text, ilt + 1, igt);
                    for (const Attr &a : ia)
                        if (a.name == QLatin1String("quantity"))
                            it.quantity = a.value;
                    if (text.at(igt - 1) == QLatin1Char('/')) {
                        it.innerStart = it.innerEnd = it.end = igt + 1;
                    } else {
                        const int iclose = matchingEnd(text, igt + 1);
                        if (iclose < 0)
                            break;
                        it.innerStart = igt + 1;
                        it.innerEnd = iclose;
                        const int icg = tagClose(text, iclose);
                        it.end = icg < 0 ? e.innerEnd : icg + 1;
                    }
                    if (nameAt(text, ilt + 1) == QLatin1String("item"))
                        e.items << it;
                    k = it.end;
                }
            }
        }
        int ls = lt;
        while (ls > 0 && (text.at(ls - 1) == QLatin1Char(' ') || text.at(ls - 1) == QLatin1Char('\t')))
            --ls;
        e.lineStart = (ls == 0 || text.at(ls - 1) == QLatin1Char('\n')) ? ls : lt;
        f.entries << e;
        i = e.end;
    }
    for (const Entry &e : std::as_const(f.entries))
        if (e.lineStart < e.start) {
            f.indent = text.mid(e.lineStart, e.start - e.lineStart);
            break;
        }
    return f;
}

QString escape(const QString &plain)
{
    QString s;
    s.reserve(plain.size() + 8);
    for (int i = 0; i < plain.size(); ++i) {
        const QChar c = plain.at(i);
        switch (c.unicode()) {
        case '\\': s += QLatin1String("\\\\"); break;
        case '\'': s += QLatin1String("\\'"); break;
        case '"': s += QLatin1String("\\\""); break;
        case '\n': s += QLatin1String("\\n"); break;
        case '\t': s += QLatin1String("\\t"); break;
        case '&': s += QLatin1String("&amp;"); break;
        case '<': s += QLatin1String("&lt;"); break;
        case '>': s += QLatin1String("&gt;"); break;
        case '@':
        case '?':
            if (i == 0)
                s += QLatin1Char('\\');
            s += c;
            break;
        default: s += c;
        }
    }
    if (plain.startsWith(QLatin1Char(' ')) || plain.endsWith(QLatin1Char(' ')) || plain.contains(QLatin1String("  ")))
        s = QLatin1Char('"') + s + QLatin1Char('"');
    return s;
}

QString unescape(const QString &raw, bool *markup)
{
    const bool hasMarkup = raw.contains(QLatin1Char('<'));
    if (markup)
        *markup = hasMarkup;
    if (hasMarkup)
        return raw;
    const QString s = decodeEntities(raw);
    QString out;
    out.reserve(s.size());
    bool quoted = false, pendingSpace = false;
    auto put = [&](const QString &c) {
        if (pendingSpace && !out.isEmpty())
            out += QLatin1Char(' ');
        pendingSpace = false;
        out += c;
    };
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\') && i + 1 < s.size()) {
            const QChar e = s.at(++i);
            if (e == QLatin1Char('n'))
                put(QStringLiteral("\n"));
            else if (e == QLatin1Char('t'))
                put(QStringLiteral("\t"));
            else if (e == QLatin1Char('u') && i + 4 < s.size()) {
                bool ok = false;
                const ushort code = s.mid(i + 1, 4).toUShort(&ok, 16);
                if (ok) {
                    put(QString(QChar(code)));
                    i += 4;
                } else {
                    put(QString(e));
                }
            } else
                put(QString(e));
        } else if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (isSpace(c) && !quoted) {
            pendingSpace = true;
        } else {
            put(QString(c));
        }
    }
    return out;
}

QString plainValue(const QString &raw) { return decodeEntities(raw).trimmed(); }

QString attrEscape(const QString &value)
{
    QString s = value;
    s.replace(QLatin1Char('&'), QLatin1String("&amp;"));
    s.replace(QLatin1Char('<'), QLatin1String("&lt;"));
    s.replace(QLatin1Char('>'), QLatin1String("&gt;"));
    s.replace(QLatin1Char('"'), QLatin1String("&quot;"));
    return s;
}

QList<Edit> setInner(const QString &text, const Entry &e, const QString &inner)
{
    if (!e.selfClosing) {
        if (text.mid(e.innerStart, e.innerEnd - e.innerStart) == inner)
            return {};
        return {{e.innerStart, e.innerEnd - e.innerStart, inner}};
    }
    // <string name="x"/> → <string name="x">inner</string>: from after the last attribute to the end of the tag
    const int from = e.attrs.isEmpty() ? e.start + 1 + int(e.tag.size()) : e.attrs.last().end;
    return {{from, e.tagEnd - from, QLatin1Char('>') + inner + QStringLiteral("</") + e.tag + QLatin1Char('>')}};
}

QList<Edit> setItem(const Item &item, const QString &inner)
{
    if (item.innerStart == item.innerEnd && item.end == item.innerEnd) // <item …/>: not written by Android tools
        return {};
    return {{item.innerStart, item.innerEnd - item.innerStart, inner}};
}

QList<Edit> removeItem(const QString &text, const Item &item)
{
    Entry e;
    e.start = item.start;
    e.end = item.end;
    int ls = item.start;
    while (ls > 0 && (text.at(ls - 1) == QLatin1Char(' ') || text.at(ls - 1) == QLatin1Char('\t')))
        --ls;
    e.lineStart = (ls == 0 || text.at(ls - 1) == QLatin1Char('\n')) ? ls : item.start;
    return remove(text, e);
}

QList<Edit> addItem(const QString &text, const File &f, const Entry &plurals, const QString &quantity, const QString &inner)
{
    const QString item = QStringLiteral("<item quantity=\"%1\">%2</item>").arg(quantity, inner);
    if (plurals.selfClosing)
        return {};
    if (!plurals.items.isEmpty()) {
        const Item &last = plurals.items.last();
        int ls = last.start;
        while (ls > 0 && (text.at(ls - 1) == QLatin1Char(' ') || text.at(ls - 1) == QLatin1Char('\t')))
            --ls;
        const QString indent = text.mid(ls, last.start - ls);
        return {{last.end, 0, f.eol + indent + item}};
    }
    const QString outer = text.mid(plurals.lineStart, plurals.start - plurals.lineStart);
    return {{plurals.innerStart, plurals.innerEnd - plurals.innerStart, f.eol + outer + f.indent + item + f.eol + outer}};
}

QList<Edit> setAttr(const QString &text, const Entry &e, const QString &name, const QString &value)
{
    if (const Attr *a = e.attr(name)) {
        if (value.isEmpty()) {
            int from = a->start;
            while (from > 0 && isSpace(text.at(from - 1)))
                --from;
            return {{from, a->end - from, QString()}};
        }
        const QString v = attrEscape(value);
        if (a->value == v)
            return {};
        return {{a->valueStart, a->valueEnd - a->valueStart, v}};
    }
    if (value.isEmpty())
        return {};
    const int at = e.attrs.isEmpty() ? e.start + 1 + int(e.tag.size()) : e.attrs.last().end;
    return {{at, 0, QStringLiteral(" %1=\"%2\"").arg(name, attrEscape(value))}};
}

QList<Edit> remove(const QString &text, const Entry &e)
{
    const bool ownStart = e.lineStart < e.start || e.start == 0 || text.at(e.start - 1) == QLatin1Char('\n');
    int j = e.end;
    while (j < text.size() && (text.at(j) == QLatin1Char(' ') || text.at(j) == QLatin1Char('\t')))
        ++j;
    const bool ownEnd = j == text.size() || text.at(j) == QLatin1Char('\n') || text.at(j) == QLatin1Char('\r');
    if (!ownStart || !ownEnd)
        return {{e.start, e.end - e.start, QString()}};
    if (j < text.size() && text.at(j) == QLatin1Char('\r'))
        ++j;
    if (j < text.size() && text.at(j) == QLatin1Char('\n'))
        ++j;
    return {{e.lineStart, j - e.lineStart, QString()}};
}

QList<Edit> add(const QString &text, const File &f, const QString &tag, const QString &xml)
{
    if (!f.valid || f.rootOpenEnd < 0)
        return {};
    const QString body = indented(xml, f.indent, f.eol);
    const Entry *anchor = nullptr;
    for (const Entry &e : f.entries)
        if (e.tag == tag)
            anchor = &e;
    if (!anchor && !f.entries.isEmpty())
        anchor = &f.entries.last();
    if (anchor)
        return {{anchor->end, 0, f.eol + f.indent + body}};
    const int close = f.rootClose >= 0 ? f.rootClose : int(text.size());
    if (text.mid(f.rootOpenEnd, close - f.rootOpenEnd).trimmed().isEmpty()) // empty <resources>: one element on its own line
        return {{f.rootOpenEnd, close - f.rootOpenEnd, f.eol + f.indent + body + f.eol}};
    return {{f.rootOpenEnd, 0, f.eol + f.indent + body}};
}

QString element(const QString &tag, const QString &name, const QString &inner, const QString &extra)
{
    return QStringLiteral("<%1 name=\"%2\"%3>%4</%1>").arg(tag, attrEscape(name), extra.isEmpty() ? QString() : QLatin1Char(' ') + extra, inner);
}

QString pluralsElement(const File &f, const QString &name, const QList<QPair<QString, QString>> &items)
{
    QStringList lines{QStringLiteral("<plurals name=\"%1\">").arg(attrEscape(name))};
    for (const auto &q : items)
        lines << f.indent + QStringLiteral("<item quantity=\"%1\">%2</item>").arg(q.first, q.second);
    lines << QStringLiteral("</plurals>");
    return lines.join(QLatin1Char('\n'));
}

QString newFile(const QStringList &elements)
{
    QString out = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n");
    for (const QString &e : elements)
        out += QStringLiteral("    ") + indented(e, QStringLiteral("    "), QStringLiteral("\n")) + QLatin1Char('\n');
    out += QStringLiteral("</resources>\n");
    return out;
}

QString apply(const QString &text, QList<Edit> edits)
{
    std::sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.start > b.start; });
    QString out = text;
    for (const Edit &e : edits)
        out.replace(e.start, e.length, e.text);
    return out;
}

} // namespace ResourceXml
