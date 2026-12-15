#pragma once

#include "jvm/JvmTools.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// What an Android build declares, read from its build files only (Qt Core, nothing runs, nothing is written):
// settings.gradle(.kts), the modules' build.gradle(.kts), the version catalogs (gradle/*.versions.toml),
// gradle.properties, and the convention plugins of buildSrc / build-logic / included builds.
//
// Kotlin DSL and Groovy are both read, with their comments and strings respected:
//   plugins:    id("com.android.application") / id 'com.android.application' / apply plugin: '…' /
//               alias(libs.plugins.android.application) (through the catalog), and convention plugins whose id ends
//               in android.application / android-library … (nowinandroid style)
//   AGP:        `version "9.5.1"` on the plugin (settings or root build), the catalog's plugin or
//               com.android.tools.build:gradle library, buildscript classpath, resolutionStrategy useModule
//   SDK levels: compileSdk = 37 / compileSdk 37 / compileSdkVersion(37) / compileSdkVersion "android-37" /
//               compileSdk { version = release(36) { minorApiLevel = 1 } } / compileSdkPreview = "Baklava" /
//               compileSdkExtension; the same for minSdk / targetSdk
//   values:     literals, libs.versions.x.get().toInt(), "$name" / ${name}, property("x"), providers.gradleProperty,
//               extra["x"] / rootProject.ext.x / ext { x = 1 }, and constants (`const val X = 35`) in buildSrc or
//               build-logic.
//   variants:   buildTypes { … } (debug and release always exist; getByName / create / register / maybeCreate / named,
//               Groovy `staging { }`) and productFlavors { … } with flavorDimensions / dimension, combined the way AGP
//               names variants (freeStagingDebug). Variant filters (beforeVariants / variantFilter) are not read.
//   manifest:   src/main/AndroidManifest.xml (or sourceSets' manifest.srcFile): activities, the launcher activity
//               (MAIN + LAUNCHER, else LEANBACK_LAUNCHER), permissions and <application>'s attributes.
class AndroidProject
{
public:
    enum class Kind { Application, Library, Test, DynamicFeature, KmpLibrary };

    struct BuildType {
        QString name;
        JvmTools::Found where;               // the declaration (value: the name); empty for an implicit debug / release
        JvmTools::Found applicationIdSuffix; // ".debug"
        bool debuggable = false;             // debug by default, else isDebuggable = true / debuggable true
        // R8: isMinifyEnabled = true / minifyEnabled true, or AGP 9.3's optimization { enable = true }.
        bool minify = false;
        bool optimizationBlock = false;      // an optimization { } block (the new DSL) in the build type
        QStringList packageScope;            // optimization { packageScope = setOf("androidx.**") }: R8 touches only these
        qsizetype bodyFrom = -1, bodyTo = -1; // offsets of its '{' and '}' in the module's build file; -1: implicit
        // Whether R8 renames / removes the class `qualifiedName` ("com.app.User") in this build type.
        bool shrinks(const QString &qualifiedName) const;
    };
    struct Flavor {
        QString name, dimension;
        JvmTools::Found where;
        JvmTools::Found applicationId, applicationIdSuffix;
    };
    // An <intent-filter>'s <data> element: one URI part each in most manifests (Android combines a filter's schemes,
    // hosts and paths with each other).
    struct IntentData {
        QString scheme, host, port, path, pathPrefix, pathPattern, mimeType;
    };
    struct IntentFilter {
        QStringList actions, categories;
        QList<IntentData> data;
        bool autoVerify = false; // android:autoVerify="true": an App Link
        int line = 0;
    };
    struct Activity {
        QString name; // fully qualified (".MainActivity" resolved against the namespace)
        int line = 0;
        bool alias = false;    // <activity-alias>
        bool launcher = false; // MAIN + LAUNCHER (or LEANBACK_LAUNCHER)
        int exported = -1;     // android:exported: 1 true, 0 false, -1 not written
        bool enabled = true;   // android:enabled
        QList<IntentFilter> filters;
        // Whether other apps (and adb's am start) may start it: android:exported, else true when it has an intent filter
        // (the rule before API 31, which makes AGP require the attribute there).
        bool isExported() const { return exported >= 0 ? exported == 1 : !filters.isEmpty(); }
    };
    struct Manifest {
        QString file;    // the main manifest (it may not exist)
        QString package; // its package attribute (projects from before AGP's namespace)
        QList<Activity> activities;
        QStringList permissions;               // uses-permission / uses-permission-sdk-23
        QHash<QString, QString> application;   // <application>'s attributes without their prefix: label, icon, theme …
        int applicationLine = 0;
        const Activity *launcher() const;      // the activity a tap on the app icon starts; null when there is none
    };

    struct Module {
        QString path;      // Gradle path, ":app" (":" for the root project)
        QString dir;       // absolute folder
        QString buildFile; // its build.gradle.kts / build.gradle
        Kind kind = Kind::Application;
        JvmTools::Found plugin;    // where the Android plugin is applied (value: the plugin id or alias)
        JvmTools::Found namespace_, applicationId;
        JvmTools::Found compileSdk; // "37", "36.1", or a preview codename ("Baklava")
        int compileSdkExtension = 0;
        JvmTools::Found minSdk, targetSdk;
        JvmTools::Found buildTools; // buildToolsVersion, when set
        JvmTools::Found ndk;        // ndkVersion, when set
        bool compose = false;       // buildFeatures { compose = true } or the Compose compiler plugin
        bool composeFeature = false;  // buildFeatures { compose = true } in the module's own build file
        bool composeCompiler = false; // org.jetbrains.kotlin.plugin.compose (or a *.compose convention plugin) applied
        bool conventionPlugin = false; // the Android plugin comes from a convention plugin (it may apply more)
        QList<BuildType> buildTypes;   // debug, release, then the build's own, in declaration order
        QList<Flavor> flavors;
        QStringList dimensions;        // flavorDimensions in order (plus any a flavor names that the list lacks)
        Manifest manifest;
        bool isApp() const { return kind == Kind::Application; }
        QString kindName() const;   // "application", "library", …
        // Variant names as AGP makes them: every flavor combination (dimension order) × build type, "freeStagingDebug";
        // just the build types without flavors.
        QStringList variants() const;
        // The installed application id of a variant: the flavor's applicationId, else defaultConfig's, else the namespace
        // (else the manifest's package), plus the flavors' and the build type's applicationIdSuffix. "" when unknown.
        QString applicationIdOf(const QString &variant) const;
        const BuildType *buildTypeOf(const QString &variant) const;
        // `wanted` if the module has that variant, else its own first debug variant (a module without the flavors of the
        // main one), else its first.
        QString variantLike(const QString &wanted) const;
        // The namespace for names in the manifest: namespace, else the manifest's package.
        QString effectiveNamespace() const;
        // The build types that run R8 (release builds with minify / optimization on).
        QList<const BuildType *> shrinkingBuildTypes() const;
        // Where QODE writes keep rules: an existing src/main/keepRules/*.keep file, else proguard-rules.pro when the
        // build file names it (the legacy DSL), else src/main/keepRules/rules.keep (AGP 9.3 reads that folder with either
        // DSL). The file may not exist yet.
        QString keepRulesFile() const;
        // Every rule file of the module that exists: src/<set>/keepRules/*.keep and the module's *.pro files.
        QStringList ruleFiles() const;
    };

    // A Gradle module of the build without an Android plugin (a plain Kotlin / Java library next to the app).
    struct GradleModule {
        QString path, dir, buildFile;
    };

    // Cached until one of the files it read changes (or appears).
    static AndroidProject detect(const QString &root);
    // The `android { … }` block's closing brace in a module build file (strings and // comments skipped): the offset of
    // the "}", -1 when there is no such block.
    static int androidBlockEnd(const QString &text);
    // False when detect(root) would read the build again (a file it read changed, or it never ran): stats only.
    static bool isFresh(const QString &root);

    bool isValid() const { return !m_modules.isEmpty(); }
    QString root() const { return m_root; }
    const QList<Module> &modules() const { return m_modules; }
    // The build's other modules (settings' include(…) and sub-folders with a build file), the root project excluded.
    const QList<GradleModule> &otherModules() const { return m_otherModules; }
    // The module QODE shows in the status bar: the first application module, else the first one.
    const Module *mainModule() const;
    // The application module named `wanted` (a Gradle path), else the main module if it is an application, else the
    // first application module; null when there is none.
    const Module *appModule(const QString &wanted) const;
    // The deepest module whose folder holds `path` (the root project holds every file); null when none does.
    const Module *moduleOf(const QString &path) const;
    // AAPT's made-up location of a resource error, "<namespace>.<module>-<set>-<n>" + "/values/values.xml" + line, as the
    // source file and line: merged values files through AGP's blame logs (build/intermediates/merged_res_blame_folder),
    // a source set's files ("…-main-41:/layout/x.xml") under src/<set>/res. False when it cannot be found.
    bool resourceSource(const QString &id, const QString &file, int line, QString *path, int *outLine) const;
    // The Android Gradle plugin version and where its number is written; empty when not found.
    const JvmTools::Found &agp() const { return m_agp; }

    // The variants QODE offers: those of the application modules (the main module's order first), else of all
    // modules; {"debug", "release"} for a build that declares none.
    QStringList variants() const;
    // `wanted` when the build has that variant, else "debug" when it has that, else its first variant.
    QString pickVariant(const QString &wanted) const;
    // A variant's Gradle task: task("assemble", "freeDebug") = "assembleFreeDebug", task("compile", "debug", "Kotlin") =
    // "compileDebugKotlin", task("test", "debug", "UnitTest") = "testDebugUnitTest".
    static QString task(const QString &verb, const QString &variant, const QString &suffix = QString());
    // Problems between the modules' Compose setup and the Kotlin version (Kotlin 2 needs the Compose compiler plugin).
    QStringList composeProblems(const QString &kotlinVersion) const;

    // The SDK packages the modules need (compileSdk platforms, build-tools and NDK when the build pins them), each once,
    // as sdkmanager names them: "platforms;android-37.0", "build-tools;36.0.0", "ndk;27.0.12077973".
    QStringList sdkPackages() const;

    // The platform package of a compileSdk: "platforms;android-37.0" for 37 (the SDK names platforms from API 37 on with
    // their minor level), "android-36", "android-36.1", "android-35-ext13", "android-Baklava".
    static QString platformPackage(const QString &compileSdk, int extension = 0);

private:
    QString m_root;
    QList<Module> m_modules;
    QList<GradleModule> m_otherModules;
    JvmTools::Found m_agp;
    friend class AndroidProjectReader;
};

// Which AGP works with which Gradle, JDK and API level (developer.android.com/build/releases/about-agp, checked
// November 2026 for AGP 9.5). Versions newer than the table get the newest row.
namespace Agp {
QString minGradle(const QString &agp); // "9.6.0" for AGP 9.5; "" when unknown (very old releases)
int minJava(const QString &agp);       // 17 for AGP 8 and newer, 11 for AGP 7, 8 before
// The oldest AGP that supports compileSdk / targetSdk `api` ("9.1.1" for API 37, "8.13.0" for 36.1); "" for API 32 and
// lower, which every AGP of the table supports, and for previews.
QString minForApi(const QString &api);
} // namespace Agp
