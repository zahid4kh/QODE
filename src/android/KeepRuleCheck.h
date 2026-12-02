#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// Code that finds classes or members by name, which R8 cannot see (Qt Core): in a release build with R8 on, the class
// or its fields are renamed or removed and the call fails at run time while the debug build works. Each use names the
// keep rule that prevents it. Detection is by known call shapes, not type analysis:
//   Gson      fromJson(json, User::class.java) / fromJson<User>() / User.class / TypeToken<List<User>>
//             (only in a file that imports com.google.gson)
//   Moshi     adapter(User::class.java) / adapter<User>() (com.squareup.moshi; classes with
//             @JsonClass(generateAdapter = true) are skipped by the caller: codegen ships its rules)
//   Firebase  getValue(User::class.java) / getValue<User>() / toObject(…) / toObjects(…) (a file mentioning firebase)
// Reflection with constant names is not reported: R8 rewrites Class.forName("com.app.Plugin") and
// X::class.java.getDeclaredField("level") / getMethod("bump") to the new names itself (tried with AGP 9.5.1: the classes
// were renamed and the calls worked). Names built at run time cannot be checked here; a crash they cause is decoded in
// Logcat with the rule to add (Retrace::suggestedRule).
// kotlinx.serialization, Room, Retrofit's interfaces and Hilt ship their own rules and are not reported.
namespace KeepRuleCheck {

enum class Kind {
    Fields, // read / written by field name: keep the class's constructors and field names
    Members,// Firebase: fields, getters and setters by name
    Class,  // found by name: keep the class and its constructors
    Method, // a member found by name
    Field,
};

struct Use {
    int start = 0, length = 0; // the class name (or the string) in the text
    QString library;           // "Gson", "Moshi", "Firebase"
    QString className;         // as written: "User", "Outer.Inner", "com.app.User"
    QString member;            // Method / Field: its name
    Kind kind = Kind::Fields;
};

// Every use in the text (`kotlin` false: Java). Comments are skipped; std types (List, String, Map …) are not reported.
QList<Use> find(const QString &text, bool kotlin);

// `name` as written in a file → its qualified name: already qualified ("com.app.User") as it is; an import
// (`import com.app.model.User`), else the file's package; a nested name "Outer.Inner" → "pkg.Outer$Inner".
QString qualify(const QString &text, const QString &name);

// The rule for a use of the class `qualified`.
QString rule(const Use &use, const QString &qualified);

// Whether the rule files' text keeps `qualified` already: a -keep* rule whose class name (with ProGuard's * ** ?
// wildcards, comma lists, ! negations ignored) matches it. Comments are skipped.
bool covered(const QString &rulesText, const QString &qualified);

// The class name patterns of a -keep* line ("-keep class com.app.** { *; }" → {"com.app.**"}); empty for other lines.
QStringList keptPatterns(const QString &ruleLine);
// ProGuard's class name wildcards: ** any characters, * any but '.', ? one character but '.'.
bool matches(const QString &pattern, const QString &qualified);

// Rules in a rule file (.keep / .pro) that switch R8 off for far more than needed: a -keep* rule whose class pattern has
// a wildcard and keeps classes whole ({ *; } or no member list) over many of the app's classes (`appClasses`, qualified)
// or over a whole library ("com.google.**"), and the global options -dontshrink / -dontobfuscate / -dontoptimize /
// -ignorewarnings. Comments are skipped; -keepnames / allowobfuscation / allowshrinking rules are not reported.
struct BroadRule {
    int start = 0, length = 0; // the line's text (without indentation)
    QString message;
    int kept = 0;              // app classes it keeps
};
QList<BroadRule> broadRules(const QString &rulesText, const QStringList &appClasses);

// Whether the declaration of class `simpleName` in `text` carries an annotation that makes a rule unneeded: @Keep, and
// for Moshi @JsonClass(generateAdapter = true). False when the text does not declare it.
bool keptByAnnotation(const QString &text, const QString &simpleName, const QString &library);

} // namespace KeepRuleCheck
