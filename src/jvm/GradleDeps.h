#pragma once

#include "jvm/DependencyRecipes.h"

#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

// Reading and editing what a Gradle module declares: the libraries of its `dependencies { }`, the plugins of its
// `plugins { }`, the version catalog (gradle/libs.versions.toml) entries behind `libs.` accessors, the root build's
// `apply false` plugin declarations and the repositories in settings.gradle(.kts). Edits keep the style the build already
// uses (catalog or coordinates, version.ref or inline versions, group/name or module, Kotlin or Groovy DSL) and are text
// splices: comments, order and formatting stay. Qt Core only; the caller writes the files.
namespace GradleDeps {

using DependencyRecipes::Repo;

// One declaration in a build file.
struct Entry {
    enum Kind { Library, Platform, Bundle, Project, Files, Plugin };
    Kind kind = Library;
    QString configuration;  // implementation, ksp, debugImplementation …; "" for plugins
    QString notation;       // the statement as written (one line, trimmed)
    QString group, artifact; // a plugin's id is in `group`
    QString version;        // literal or from the catalog; "" when a platform (BOM) manages it or none is given
    QString alias;          // the catalog alias ("androidx-core-ktx"), "" for coordinates
    QString versionRef;     // the catalog [versions] key it uses, if any
    QString file;
    int start = 0, end = 0; // the statement's lines, [start, end) including the final newline
    int line = 0;           // 1-based
    bool applyFalse = false; // plugins { id("x") version "v" apply false }
    QString id() const { return kind == Plugin ? group : group + QLatin1Char(':') + artifact; }
};

// One line of the version catalog.
struct CatalogItem {
    QString section;  // "versions", "libraries", "plugins", "bundles"
    QString key;      // alias or version key
    QString group, artifact, id; // libraries: group / artifact; plugins: id
    QString version;  // literal (a version.ref resolved)
    QString versionRef;
    int start = 0, end = 0; // the line, including its newline
};

QString catalogPath(const QString &root);                 // "" when the project has none
QList<CatalogItem> parseCatalog(const QString &text);
QString accessorOf(const QString &alias);                  // "androidx-core-ktx" → "androidx.core.ktx"
// Every Gradle build script of the project (root, modules up to three folders deep), settings files excluded.
QStringList buildScripts(const QString &root);
QString settingsFile(const QString &root);                 // settings.gradle(.kts), "" when there is none
QString rootBuildFile(const QString &root);                // build.gradle(.kts) of the root, "" when there is none

// The declarations of a build file (its top-level dependencies { } and plugins { }), with catalog aliases resolved.
QList<Entry> entries(const QString &buildFile, const QString &text, const QString &catalogText);
bool applies(const QList<Entry> &entries, const QString &pluginId); // the module applies the plugin (not `apply false`)

// A set of edits over several files, read once and written together by the caller.
class Session
{
public:
    explicit Session(const QString &root);

    QString root() const { return m_root; }
    QString text(const QString &path);              // the edited text (read from disk the first time)
    void setText(const QString &path, const QString &text);
    QList<QPair<QString, QString>> changes() const; // files whose text changed: path, new text
    QStringList summary;                            // what was done, one line per edit
    QStringList notes;                              // things the user must still do

    QList<Entry> entries(const QString &buildFile);
    bool useCatalogByDefault(const QString &buildFile); // the module refers to libs.<alias>

    // Adds group:artifact (version "" = managed by a platform / BOM of the module). `platform` wraps it in platform(...).
    bool addLibrary(const QString &buildFile, const QString &group, const QString &artifact, const QString &version,
                    const QString &configuration, bool useCatalog, bool platform, QString *error);
    // Applies a plugin to the module (and declares it `apply false` in the root build when the project does that).
    // `version` is used when the plugin's version does not come from Kotlin or from a library added in this session.
    bool addPlugin(const QString &buildFile, const DependencyRecipes::Plugin &plugin, const QString &version, bool useCatalog,
                   QString *error);
    // Makes the repository available to the module's dependencies (or, with `plugins`, to plugin resolution).
    void ensureRepository(const QString &buildFile, Repo repo, bool plugins);
    void enableDesugaring(const QString &buildFile); // compileOptions { isCoreLibraryDesugaringEnabled = true }
    // Removes the declaration, then what only it used: the catalog entry and its version key, a plugin's root
    // `apply false` line and configuration block.
    bool remove(const Entry &entry, QString *error);

    // The project's Kotlin version and its catalog [versions] key ("" when it is written inline).
    QPair<QString, QString> kotlinVersion();

private:
    QString catalogText();
    void setCatalogText(const QString &text);
    QString versionKeyFor(const QString &group, const QString &artifact, const QString &version, const QString &preferred);
    QString uniqueAlias(const QString &wanted, const QString &section);
    bool referenced(const QString &accessorPrefix, const QString &accessor, const QString &skipFile, int skipStart, int skipEnd);
    void dropCatalogItem(const QString &section, const QString &key);
    void dropVersionIfUnused(const QString &key);

    QString m_root;
    QString m_catalog;
    QHash<QString, QString> m_texts, m_original;
    QStringList m_order;
    QHash<QString, QString> m_groupKeys; // group + version → [versions] key used in this session
};

// Low-level helpers (also used by the tests).
// The block `name { … }` found at brace depth `depth` within [from, to): offsets of '{' and its '}', or (-1, -1).
QPair<int, int> findBlock(const QString &text, const QString &name, int from = 0, int to = -1, int depth = 0);
// Inserts `line` (no indentation) as the last statement of the block whose braces are at (open, close).
void appendToBlock(QString &text, int open, int close, const QString &line);

} // namespace GradleDeps
