#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// What the dependency manager knows about well-known libraries and Gradle plugins: the plugins a library needs
// (Hilt → the Hilt and KSP plugins, kotlinx-serialization → the Kotlin serialization plugin, Firebase → Google services),
// the companions that come with it (Hilt's and Room's compilers under ksp), the configuration it belongs in (test
// libraries, debug tooling, annotation processors) and the build-classpath artifacts that are really plugins. Qt Core only.
namespace DependencyRecipes {

enum class Repo { Unknown, MavenCentral, Google, JitPack, PluginPortal };
QString repoName(Repo repo); // "Maven Central", "Google", "JitPack", "Gradle Plugin Portal"

struct Plugin {
    QString id;          // "com.google.devtools.ksp"
    QString alias;       // catalog alias: "ksp"
    QString versionFrom; // "kotlin": the project's Kotlin version; "library": the version of the library that needs it; "": its own
    Repo repo = Repo::PluginPortal;
    QString keywords;    // extra search words
    QString configBlock; // a top-level block the plugin needs in the module ("room"), removed with it
    QString configText;  // that block, Kotlin DSL ("room {\n    schemaDirectory(\"$projectDir/schemas\")\n}")
    QString configGroovy;
    QString note;        // shown after adding it
    QString description;
    bool isValid() const { return !id.isEmpty(); }
};

struct Companion {
    QString group, artifact, configuration;
    bool checked = true; // offered ticked
    QString why;
};

struct Recipe {
    QString configuration;   // where the library belongs; "" = implementation
    QStringList plugins;     // plugin ids the module must apply
    QList<Companion> companions;
    QString note;            // shown before adding (Firebase: google-services.json)
    QString pluginInstead;   // a build-classpath artifact: the plugin id to add instead
    bool desugaring = false; // needs isCoreLibraryDesugaringEnabled in compileOptions
};

// What is known about group:artifact (empty recipe for an unknown library). `hasKsp` / `hasKapt`: the module already
// applies those plugins (picks the configuration of an unknown annotation processor).
Recipe recipeFor(const QString &group, const QString &artifact, bool hasKsp = false, bool hasKapt = false);
// Well-known plugins, for search and for the catalog alias / version source of a plugin being added.
const QList<Plugin> &knownPlugins();
Plugin plugin(const QString &id); // a known one, or one with only the id, a derived alias and no version source
QString pluginAlias(const QString &id);
// Kotlin's `kotlin("android")` notation → "org.jetbrains.kotlin.android".
QString kotlinPluginId(const QString &shortName);
// Well-known libraries, first in search results when their words match (Maven Central's search has no popularity order).
struct Popular {
    QString group, artifact, keywords, description;
};
const QList<Popular> &popularLibraries();
// A Kotlin Multiplatform platform variant (…-android, …-jvm, …-iosarm64, …-desktop): hidden in search results.
bool isPlatformVariant(const QString &artifact);

} // namespace DependencyRecipes
