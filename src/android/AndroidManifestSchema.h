#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// What may be written in an AndroidManifest.xml (Qt Core), for completion. The attributes, their documentation and
// values come from the SDK platform the module compiles against, as Android Studio reads them:
//
//   <sdk>/platforms/android-N/data/res/values/attrs_manifest.xml   declare-styleable AndroidManifestActivity … (one per
//                                                                    element), <attr> definitions with enum / flag values
//   <sdk>/platforms/android-N/data/api-versions.xml                  android/Manifest$permission fields (since / removed)
//   <sdk>/platforms/android-N/data/{features,categories,activity_actions,broadcast_actions,service_actions}.txt
//
// Which element may hold which is a table of QODE's own (the platform's files do not say). Without a platform there
// are elements only.
namespace AndroidManifestSchema {

struct Attribute {
    QString name;    // without "android:"
    QString format;  // "boolean", "reference|string", "enum" …
    QString doc;     // plain text
    QStringList values; // enum / flag names
    bool flags = false; // values combine with '|'
};

struct Value {
    QString name;
    QString detail; // "API 33", the format
    bool deprecated = false;
};

// The platform folder with the manifest data for a compileSdk ("36", "36.1"), else the newest one that has it; "" when
// the SDK has none.
QString platformDir(const QString &sdk, const QString &compileSdk);

QStringList children(const QString &element); // elements an element may contain ("manifest" → application, uses-permission …)
// The attributes of an element; `parent` tells <queries>' <package> / <intent> / <provider> from the others.
QList<Attribute> attributes(const QString &platformDir, const QString &element, const QString &parent);
// What an attribute's value may be: permission names for <uses-permission android:name>, features, intent actions and
// categories, an attribute's enum / flag names, true / false.
QList<Value> values(const QString &platformDir, const QString &element, const QString &parent, const QString &attribute);

// Where the caret is, from the text in front of the word being typed (the whole file up to there).
struct Where {
    enum Kind { None, Element, Attribute, Value } kind = None;
    QString element; // the tag being written (Attribute, Value) / the new tag's parent (Element)
    QString parent;  // the element around `element` (Attribute, Value)
    QString attribute;  // without "android:" (Value)
    QString typed;      // what is typed before the word: "uses-" of a tag, "android.permission." of a value
    bool prefixed = false; // Attribute: "android:" is typed already
    QStringList present;   // Attribute: the tag's attributes so far (without prefix)
};
Where whereIn(const QString &textBefore);

} // namespace AndroidManifestSchema
