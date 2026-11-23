#pragma once

#include <QList>
#include <QString>

// Editing Android values files (res/values*/…xml) as text (Qt Core). The file is scanned for the children of
// <resources> with their exact offsets, and every change is a small splice of that text: comments, order, blank lines,
// attribute quoting and the rest of the file stay as the user wrote them. Nothing here reads or writes files; the caller
// applies the edits to an open document (undo) or to the file (FileManager::writeText).
namespace ResourceXml {

// Replace [start, start + length) with `text`. Offsets are in the text that was scanned.
struct Edit {
    int start = 0;
    int length = 0;
    QString text;
};

struct Attr {
    QString name, value;   // value as written (entities not decoded)
    int start = 0;         // the attribute's first character (its name)
    int end = 0;           // one past its closing quote
    int valueStart = 0, valueEnd = 0;
};

// A child of a plurals / string-array / integer-array / array.
struct Item {
    QString quantity;      // plurals: zero, one, two, few, many, other
    int start = 0, end = 0;
    int innerStart = 0, innerEnd = 0;
};

struct Entry {
    QString tag;           // string, plurals, color, item, string-array …
    QString type;          // its R class: string, plurals, color, array … ("" when not a resource)
    QString name;
    QList<Attr> attrs;
    int start = 0, end = 0;          // the element, from '<' to one past '>'
    int tagEnd = 0;                  // one past the '>' of the start tag
    bool selfClosing = false;        // <string name="x"/>
    int innerStart = 0, innerEnd = 0; // its content (empty for a self-closing element)
    int lineStart = 0;               // where its line starts, when only white space is in front of it (else = start)
    QList<Item> items;

    const Attr *attr(const QString &name) const;
    bool translatable() const; // translatable="false" says no
};

struct File {
    bool valid = false;      // a <resources> root was found
    int rootOpenEnd = -1;    // one past the '>' of <resources …> (or -1 for <resources/>)
    int rootClose = -1;      // the '<' of </resources>
    QString indent = QStringLiteral("    ");
    QString eol = QStringLiteral("\n");
    QList<Entry> entries;

    const Entry *find(const QString &type, const QString &name) const;
};

File parse(const QString &text);

// The R class of a values element ("string-array" → "array", <item type="id"> → "id").
QString typeOf(const QString &tag, const QString &itemType);
// The element a new resource of an R class is written as.
QString tagOf(const QString &type);

// Android string text (aapt2's rules) from what the user typed: \ ' " escaped, new lines as \n, tabs as \t, & < > as
// entities, a leading @ or ? escaped, and the whole text in double quotes when white space at its ends or runs of spaces
// must survive.
QString escape(const QString &plain);
// What a string resource's content means: entities decoded, \n \t \uXXXX \' \" \\ \@ \? resolved, double quotes
// dropped (their white space kept), other white space runs collapsed and the ends trimmed. `markup` is set when the
// content has elements (<b>, <xliff:g>) or CDATA: then the raw content is returned unchanged.
QString unescape(const QString &raw, bool *markup = nullptr);
// The content of a colour, dimen, bool or integer: entities decoded, trimmed.
QString plainValue(const QString &raw);
// & < > " escaped for an attribute value.
QString attrEscape(const QString &value);

// The edits. All return an empty list when there is nothing to do.
// The content of `e` (a self-closing element is opened).
QList<Edit> setInner(const QString &text, const Entry &e, const QString &inner);
// One item's content.
QList<Edit> setItem(const Item &item, const QString &inner);
// One item of a plurals / array, with its line when it stands alone on it.
QList<Edit> removeItem(const QString &text, const Item &item);
// A new <item quantity="…"> in a plurals (after its last item, else as its only content).
QList<Edit> addItem(const QString &text, const File &f, const Entry &plurals, const QString &quantity, const QString &inner);
// An attribute: added before the end of the start tag, changed in place, or removed (empty `value`, with the space in
// front of it).
QList<Edit> setAttr(const QString &text, const Entry &e, const QString &name, const QString &value);
// The whole element; with its line and line break when it stands on lines of its own.
QList<Edit> remove(const QString &text, const Entry &e);
// A new element, written as `xml` (a whole element, one or more lines, without the first line's indent). It goes after
// the last element of the same tag (else the last element, else into the empty <resources>).
QList<Edit> add(const QString &text, const File &f, const QString &tag, const QString &xml);
// `<tag name="name"…>inner</tag>` with `extra` attributes ("translatable=\"false\"") and the file's indent for
// multi-line content (plurals).
QString element(const QString &tag, const QString &name, const QString &inner, const QString &extra = QString());
// A plurals element with one item per quantity (values already escaped).
QString pluralsElement(const File &f, const QString &name, const QList<QPair<QString, QString>> &items);
// A new values file holding `elements` (each a whole element).
QString newFile(const QStringList &elements);

// `text` with the edits applied (they must not overlap).
QString apply(const QString &text, QList<Edit> edits);

} // namespace ResourceXml
