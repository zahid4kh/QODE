#pragma once

#include "jvm/JvmTools.h"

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
class AndroidProject
{
public:
    enum class Kind { Application, Library, Test, DynamicFeature, KmpLibrary };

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
        bool isApp() const { return kind == Kind::Application; }
        QString kindName() const;   // "application", "library", …
    };

    // Cached until one of the files it read changes (or appears).
    static AndroidProject detect(const QString &root);

    bool isValid() const { return !m_modules.isEmpty(); }
    QString root() const { return m_root; }
    const QList<Module> &modules() const { return m_modules; }
    // The module QODE shows in the status bar: the first application module, else the first one.
    const Module *mainModule() const;
    // The Android Gradle plugin version and where its number is written; empty when not found.
    const JvmTools::Found &agp() const { return m_agp; }

    // The SDK packages the modules need (compileSdk platforms, build-tools and NDK when the build pins them), each once,
    // as sdkmanager names them: "platforms;android-37.0", "build-tools;36.0.0", "ndk;27.0.12077973".
    QStringList sdkPackages() const;

    // The platform package of a compileSdk: "platforms;android-37.0" for 37 (the SDK names platforms from API 37 on with
    // their minor level), "android-36", "android-36.1", "android-35-ext13", "android-Baklava".
    static QString platformPackage(const QString &compileSdk, int extension = 0);

private:
    QString m_root;
    QList<Module> m_modules;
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
