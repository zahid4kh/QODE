#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class AndroidProject;

// The resources of an Android build's modules (Qt Core, read from disk, nothing is written), for completion, Go to
// Definition and colour swatches in the editor. Each module's source sets are read: <module>/src/<set>/res/<folder>/…
//
//   values*/*.xml   string, plurals, color, dimen, style, bool, integer, fraction, array (string-array, integer-array),
//                   attr, declare-styleable (R.styleable.X and X_attr), id, drawable, <item type="…">
//   other folders   one resource per file, named after the file: drawable, mipmap, layout, font, raw, xml, menu,
//                   anim, animator, color (state lists), navigation, transition, interpolator
//   ids             "@+id/name" in the XML files of the other folders (layouts, menus, navigation graphs)
//
// Folders set in sourceSets { res.srcDirs } and libraries' resources (AndroidX, Material) are not read, nor the
// platform's own (android.R / @android:).
namespace AndroidResources {

struct Item {
    QString type;   // the R class: "string", "drawable", "id", "style", "styleable", "attr" …
    QString name;   // as declared: "app_name", "Theme.MyApp" (its R field: field(name))
    QString file;   // absolute, '/' separators
    int line = 0;   // 1-based (1 for a file resource)
    QString folder; // "values", "values-de", "drawable-night-xxhdpi"
    QString value;  // values items: the text on one line, shortened; a style's parent; "" for file resources
};

// Every resource of the project's Android modules. Cached per project; a file is read again when its time or size
// changes, and the folders are looked at again at most every 1.5 s.
QList<Item> all(const AndroidProject &project);
// The next all() looks at the folders at once (after QODE wrote a resource file).
void invalidate(const QString &projectRoot);
// The types that exist, sorted ("color", "drawable", "string" …).
QStringList types(const QList<Item> &items);
// The R field of a name: '.', '-' and ':' become '_' ("Theme.MyApp" → "Theme_MyApp").
QString field(const QString &name);
// The declarations of R.<type>.<name> (name as written in code or XML; compared by its R field).
QList<Item> find(const QList<Item> &items, const QString &type, const QString &name);

// What is being completed, from the text in front of the word being typed.
//   Kotlin / Java:  "R." → Types; "R.string." → Names of "string" (not android.R)
//   XML:            "@" → Types (inserted as "string/"); "@string/", "@+id/" → Names; "?attr/", "?" → Names of "attr";
//                   "@style/Theme." → Names starting with "Theme." (dotted = "Theme.")
struct Context {
    enum Kind { None, Types, Names } kind = None;
    QString type;
    QString dotted; // the part of a dotted name typed before the word (XML styles)
    bool xml = false;
};
Context contextOf(const QString &beforeWord, bool xml);

// A reference under the caret (`column` 0-based): R.string.app_name, @string/app_name, @+id/x, ?attr/x. Empty type when
// there is none (android.R / @android: included).
struct Ref {
    QString type, name;
    int start = 0, end = 0; // its columns in the line
};
Ref refAt(const QString &lineText, int column, bool xml);

// A colour literal: #RGB, #ARGB, #RRGGBB, #AARRGGBB (Android: alpha first). Invalid when it is none.
QColor parseHex(const QString &text);
// The colour a value means: a literal, @color/x (followed through other references), @android:color/black / white /
// transparent. Invalid when it cannot be told (?attr, a state list).
QColor resolveColor(const QList<Item> &items, const QString &value);
// `color` written the way `original` was: XML "#RRGGBB" / "#AARRGGBB" (upper case if the original was), Compose
// "0xFFRRGGBB" (always with alpha), a named Compose colour (Color.Red) as "Color(0xFF…)".
QString colorText(const QString &original, const QColor &color);

// Colour literals in a resource XML file (#… in text and attribute values) or a Kotlin file (Color(0xFF…), Color.Red …).
struct ColorSpan {
    int line = 0, start = 0, end = 0; // 0-based line, columns [start, end)
    QColor color;
};
QList<ColorSpan> colorSpans(const QString &text, bool kotlin);

// A VectorDrawable file (res/drawable*/ or mipmap*/ with a <vector> root).
bool isVectorDrawable(const QString &path, const QString &text);
// The same drawing as SVG: paths, groups (rotation, pivot, scale, translation), clip paths, fill / stroke colours and
// alphas, fillType, line caps and joins, linear and radial gradients (aapt:attr), the vector's tint and alpha.
// `color` resolves references (@color/x); a theme attribute (?attr/…) that cannot be resolved is drawn mid grey.
// Empty with `error` set when the XML is not a vector.
QString vectorToSvg(const QString &xml, const std::function<QColor(const QString &)> &color, QString *error = nullptr);

} // namespace AndroidResources
