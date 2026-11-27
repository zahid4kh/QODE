#pragma once

#include <QHash>
#include <QList>
#include <QString>

#include <memory>

// Stack traces of an R8-shrunk release build turned back into the source names (Qt Core), the way R8's retrace does it,
// from the build's mapping.txt:
//
//   com.app.data.User -> a.b:                                      a class (renamed or not)
//   # {"id":"sourceFile","fileName":"User.kt"}
//       4:11:void <init>(java.lang.String,int):3:3 -> <init>       a method: obfuscated line range, original line(s)
//       35:68:java.lang.Object handle(Purchase):123:123 -> a       several lines with the same range: inlined frames,
//       35:68:void com.app.Other.caller():17 -> a                  the innermost first, then its callers
//
// Only the class lines are kept in memory (with their offset in the file); a class's member lines are read from the file
// when a frame needs them, so a 15 MB mapping costs about a megabyte. Loaded files are shared and cached by path, size
// and time.
class Retrace
{
public:
    // The mapping at `path`, parsed once per version of the file; null when it cannot be read.
    static std::shared_ptr<const Retrace> load(const QString &path);

    // The trace with obfuscated class, method and line numbers replaced: "at a.b.c(SourceFile:12)" →
    // "at com.app.data.User.load(User.kt:40)", inlined frames expanded, class names in exception lines ("Caused by: a.b:
    // …") replaced. Unchanged (and `changed` false) when no class of the trace was renamed by this mapping: a debug
    // build's trace, or one of another app; also when the trace names another map id than this mapping's (another build).
    QString decode(const QString &trace, bool *changed = nullptr) const;

    // The keep rule that prevents a crash typical of R8 in an (already decoded) trace: ClassNotFoundException,
    // NoSuchMethodException, NoSuchFieldException, Gson's "Unable to invoke no-args constructor" / "Abstract classes
    // can't be instantiated"; "" when the trace shows none of them. java.* / android.* / kotlin.* classes are skipped.
    static QString suggestedRule(const QString &decodedTrace);

    // The source name of the class the build calls `obfuscated` ("a.b" → "com.app.data.User"); "" when the mapping does
    // not list it (a class R8 kept under its name is listed with that name).
    QString originalClass(const QString &obfuscated) const { return m_byObf.value(obfuscated).original; }

    QString path() const { return m_path; }
    // The mapping's id ("# pg_map_id: 4378b41"): R8 writes it into the frames of the build ("r8-map-id-4378b41…:18").
    QString mapId() const { return m_mapId; }
    // The map id a trace's frames name ("" when they name none).
    static QString mapIdOf(const QString &trace);

private:
    struct ClassInfo {
        QString original;
        QString sourceFile;
        qint64 offset = 0; // of the first line after the class line
    };
    struct Member {
        int obfStart = -1, obfEnd = -1; // -1: no range
        QString name;                   // "load" or "com.app.Other.caller" (inlined from another class)
        int origStart = 0, origEnd = 0; // 0: no line information
        QString obfName;
    };
    QList<Member> members(const ClassInfo &c) const;
    QString sourceOf(const QString &originalClass) const;
    QStringList decodeFrame(const QString &indent /* "\tat " */, const QString &cls, const QString &method, int line) const;

    QString m_path, m_mapId;
    QHash<QString, ClassInfo> m_byObf;     // obfuscated name → class
    QHash<QString, QString> m_sourceByName; // original name → source file
    QHash<QString, QString> m_extByPackage; // package → ".kt" / ".java" of its files (for classes without a file line)
};
