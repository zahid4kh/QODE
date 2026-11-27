#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// The build size report (Qt Core): what an APK or AAB is made of, and what changed since the previous build.
//
//  - Categories: code (classes*.dex), native libraries (lib/<abi>/*.so), resources (res/, resources.arsc /
//    resources.pb), assets, other (manifest, META-INF, kotlin/), an AAB's bundle metadata. Each with its bytes in the file
//    (compressed, as stored) and unpacked.
//  - Libraries: every class of the dex files (DexSize) put to the dependency it came from: the class names in a shrunk
//    build are decoded with the build's mapping.txt (Retrace, checked against the dex's pg-map-id), then looked up in
//    the jars of the variant's runtime libraries, which AGP lists with their paths in the lint model it writes for
//    every release build (<module>/build/intermediates/lint_vital_report_lint_model/<variant>/…/<variant>-artifact-
//    libraries.xml), else found in Gradle's module cache from outputs/sdk-dependencies/<variant>/sdkDependencies.txt.
//    A library's .so files (an AAR's jni/ folder) count for it too. Classes of no library are the project's own code
//    (packages of its modules) or grouped by package.
//  - Resources by type, native libraries by ABI, the largest files.
//
// Reports are kept per project, module, variant and format in QODE's cache (android/size/), the current and the one
// before it, so the report of a new build shows what each row gained or lost.
namespace BuildSize {

struct Row {
    QString key;     // stable across builds: "code", "androidx.compose.ui:ui-android", "res/drawable", "arm64-v8a/libx.so"
    QString label;   // shown
    QString detail;  // "2.13.2 · 412 classes · 2,310 methods"
    QString version; // libraries: the version in this build
    qint64 size = 0; // bytes in the file (compressed as stored)
    qint64 raw = 0;  // unpacked
    int classes = 0, methods = 0;
};

struct Report {
    QString file, error;
    bool bundle = false;
    qint64 fileSize = 0;
    qint64 builtAt = 0;      // the file's time, ms since the epoch
    QList<Row> categories;   // keys: code, native, resources, assets, other, metadata (AAB)
    QList<Row> libraries;    // biggest first; dex + native per dependency
    QList<Row> resources;    // res/<type>, resources.arsc
    QList<Row> natives;      // <abi>/<lib>.so
    QList<Row> largest;      // the 30 largest entries
    int dexFiles = 0, methods = 0, classes = 0;
    QString mappingNote;     // "names decoded with mapping.txt" / why not
    QString librariesNote;   // where the library list came from, or why classes could not be matched
    bool isValid() const { return error.isEmpty() && fileSize > 0; }
};

struct Inputs {
    QString file;            // .apk or .aab
    QString moduleDir;       // the app module (build/ is read for the mapping and the library list)
    QString variant;         // "release", "freeRelease"
    QStringList ownPackages; // the project's packages (module namespaces): their classes are "your code"
    QString gradleHome;      // ~/.gradle (GRADLE_USER_HOME)
};

// The module folder and variant of a build output: <module>/build/outputs/apk/<flavor>/<type>/x.apk → "flavorType",
// …/apk/<variant>/x.apk, …/bundle/<variant>/x.aab. False for a file elsewhere.
bool locate(const QString &file, QString *moduleDir, QString *variant);

// Blocking (reads every dex and the libraries' jars): call it from a worker thread.
Report analyze(const Inputs &inputs);

QJsonObject toJson(const Report &report);
Report fromJson(const QJsonObject &o);

// The report kept for `report`'s file before it (the build before this one), and remembers `report` as the current
// one; an empty Report when there is none. `key`: project / module / variant / format.
Report rememberAndPrevious(const QString &key, const Report &report);
QString storeKey(const QString &root, const QString &module, const QString &variant, bool bundle);

// "4.2 MB", "812 KB", "+310 KB", "−1.1 MB"
QString sizeText(qint64 bytes);
QString deltaText(qint64 delta);

// The report as Markdown (for Copy as Text): summary, categories, libraries with changes.
QString markdown(const Report &report, const Report &previous);

} // namespace BuildSize
