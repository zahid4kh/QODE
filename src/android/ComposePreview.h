#pragma once

#include <QList>
#include <QString>

// Compose previews (Qt Core): the @Preview functions of a Kotlin file, and what an app needs to show one on a device.
//
// QODE cannot draw a preview in the editor (Android Studio renders them with layoutlib, which is not available outside
// it). It runs one on the device instead, as Android Studio's "Run preview" does: ui-tooling's PreviewActivity (in
// debug builds through `debugImplementation(ui-tooling)`) calls the function by reflection:
//
//   am start -n <appId>/androidx.compose.ui.tooling.PreviewActivity --es composable <pkg>.<FileKt>.<function>
//            [--es parameterProviderClassName <provider>]
namespace ComposePreview {

inline constexpr char kActivity[] = "androidx.compose.ui.tooling.PreviewActivity";

struct Entry {
    int line = 0;      // 0-based line of the function
    QString cls;       // the JVM class that holds it: <pkg>.<FileKt> (top level) or <pkg>.<Outer>$<Inner>
    QString function;  // its name
    QString provider;  // a @PreviewParameter provider's class (JVM name), "" without one
    QString composable() const { return cls + QLatin1Char('.') + function; }
};
// Functions annotated @Preview (also the multipreview annotations @PreviewLightDark, @PreviewScreenSizes … and
// annotation classes of the same file annotated with @Preview), one entry per function. Sorted by line.
QList<Entry> find(const QString &path, const QString &text);

// How a module's build declares ui-tooling, which holds PreviewActivity.
struct Tooling {
    bool declared = false;
    QString configuration; // "debugImplementation", "implementation" …
    bool inBuildType(const QString &buildType) const; // whether that build type's APK has it
};
// From the module's build file (string coordinates, or a libs.<alias> of the root's version catalog).
Tooling tooling(const QString &root, const QString &buildFile);

// The build file with `debugImplementation(ui-tooling)` added to its dependencies (through the catalog when the build
// uses one, the catalog then in `catalogText`). Empty with `error` set when QODE cannot add it (no Compose BOM to take
// the version from, no dependencies block).
struct Addition {
    QString buildText, catalogText, line, error;
};
Addition addTooling(const QString &root, const QString &buildFile);

} // namespace ComposePreview
