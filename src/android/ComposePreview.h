#pragma once

#include <QList>
#include <QString>

// Compose previews (Qt Core): the @Preview functions of a Kotlin file with the configurations their annotations ask for,
// and what an app needs to show one. QODE draws them in the Compose Preview panel (layoutlib, see PreviewRenderer) and
// runs one on the device, as Android Studio's "Run preview" does: ui-tooling's PreviewActivity (in debug builds through
// `debugImplementation(ui-tooling)`) calls the function by reflection:
//
//   am start -n <appId>/androidx.compose.ui.tooling.PreviewActivity --es composable <pkg>.<FileKt>.<function>
//            [--es parameterProviderClassName <provider>]
namespace ComposePreview {

inline constexpr char kActivity[] = "androidx.compose.ui.tooling.PreviewActivity";

// One rendering of a preview: what a @Preview annotation (or one of a multipreview's) sets.
struct Config {
    QString name;               // @Preview(name = …), a multipreview's label ("Dark", "150%"); "" for a plain @Preview
    QString group;
    int widthDp = -1, heightDp = -1;      // the preview's own size; -1 = as big as its content
    int screenWidthDp = 411, screenHeightDp = 891, dpi = 420; // the device (Devices.PHONE at 420 dpi by default)
    bool fill = false;          // showSystemUi or a device of a multipreview: the whole screen
    bool showBackground = false;
    QString background;         // "#AARRGGBB" from backgroundColor; "" = white
    int uiMode = 0;             // android.content.res.Configuration bits (UI_MODE_NIGHT_YES = 0x20)
    double fontScale = 1.0;
    QString locale;             // "fr", "pt-rBR", "" = default
    QString label() const;      // "Dark · 150% · fr" for a heading
    bool operator==(const Config &o) const;
};

struct Entry {
    int line = 0;      // 0-based line of the function
    QString cls;       // the JVM class that holds it: <pkg>.<FileKt> (top level) or <pkg>.<Outer>$<Inner>
    QString function;  // its name
    QString provider;  // a @PreviewParameter provider's class (JVM name), "" without one
    QList<Config> configs; // one per rendering, at least one
    QString composable() const { return cls + QLatin1Char('.') + function; }
};
// Functions annotated @Preview (also the multipreview annotations @PreviewLightDark, @PreviewScreenSizes … and
// annotation classes of the same file annotated with @Preview), one entry per function. Sorted by line.
QList<Entry> find(const QString &path, const QString &text);

// The arguments of one @Preview(…) (the text between its parentheses) applied to `base`; `device` strings ("spec:…",
// "id:pixel_5", Devices.TABLET) set the screen. Exposed for tests.
Config parseConfig(const QString &arguments, Config base = {});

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
