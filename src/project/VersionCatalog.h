#pragma once

#include <QList>
#include <QString>

// Reads a Gradle version catalog (gradle/libs.versions.toml) and answers "libs.<a>.<b>." completions in build scripts,
// the way Gradle generates the type-safe accessors: `kotlin-stdlib` becomes libs.kotlin.stdlib, and the catalog's
// [versions] / [bundles] / [plugins] sections live under libs.versions / libs.bundles / libs.plugins.
// Pure Qt Core: no GUI, no server.
class VersionCatalog
{
public:
    struct Entry {
        QString label;  // the next accessor segment, e.g. "stdlib"
        QString detail; // library coordinates + version, version number, plugin id ...; "…" for a group
        bool group = false; // more segments follow (libs.kotlin.<more>)
    };

    // `beforeWord` is the line text in front of the identifier being typed (it must end with the dot after `libs`, or
    // after a segment: "implementation(libs.kotlin."). The catalog is the gradle/libs.versions.toml found next to
    // `scriptPath` or in one of its parent folders. Empty when the text is not a catalog accessor or no catalog exists.
    static QList<Entry> complete(const QString &scriptPath, const QString &beforeWord);

    // One catalog entry, for code that reads a build (Qt Core only, cached by the file's size and time).
    struct Item {
        QString accessor;      // "android.application" (the alias with '-' / '_' as '.')
        QString id;            // [plugins]: the plugin id; [libraries]: group:name; [versions]: the key
        QString version;       // the version number (a version.ref resolved); empty when there is none
        int line = 0;          // 1-based line of the entry; 0 when not found
        int versionLine = 0;   // 1-based line holding the number: the [versions] entry a version.ref names, else `line`
        bool isValid() const { return line > 0; }
    };
    // gradle/<name>.versions.toml next to `path` (a file or a folder) or in one of its parents; "" when there is none.
    // "libs" is Gradle's default catalog; other names are catalogs a settings file creates from gradle/<name>.versions.toml.
    static QString fileFor(const QString &path, const QString &name = QStringLiteral("libs"));
    // The entry for an accessor as a build script writes it after libs.plugins. / libs. / libs.versions.
    // ("android.application", "androidx.core.ktx", "agp"); `-`, `_` and `.` count as the same separator.
    static Item plugin(const QString &toml, const QString &accessor);
    static Item library(const QString &toml, const QString &accessor);
    static Item version(const QString &toml, const QString &accessor);
    static QList<Item> plugins(const QString &toml);
    static QList<Item> libraries(const QString &toml);

    // True for the files whose `libs.` accessors the catalog serves: *.gradle and *.gradle.kts.
    static bool isBuildScript(const QString &path);
};
