#pragma once

#include "android/AndroidProject.h"
#include "android/ResourceXml.h"

#include <QList>
#include <QString>
#include <QStringList>

// Release build setup of an Android module (Qt Core): the edits that turn R8 on for a build type, the files a release
// build wrote, and what R8 reported. Nothing here writes a file: the edits are text splices the caller applies.
namespace ReleaseConfig {

// The edits to the module's build file (`text`, its current content) that make `buildType` run R8:
// - `newDsl` (AGP 9.3 and newer): `optimization { enable = true }` (code and resource shrinking, the default rules);
// - else the legacy lines: isMinifyEnabled = true, isShrinkResources = true and proguardFiles(…, "proguard-rules.pro")
//   (Groovy: minifyEnabled true …).
// An existing `false` is turned to `true`; a missing build type block, or buildTypes block, is added. Empty with
// `error` set when the file has no android { } block.
QList<ResourceXml::Edit> enableShrinking(const QString &text, bool kotlinDsl, const AndroidProject::BuildType *buildType,
                                         const QString &buildTypeName, bool newDsl, QString *error);

// Signing kept in the build ("Save Signing in Build…"): the edits to the module's build file that add a "release"
// signing config read from the project's keystore.properties (git-ignored), and that make `buildType` use it when that
// file exists (a checkout without it, CI, still builds, unsigned). Empty with `error` set when the build file already
// declares signingConfigs or has no android { } block.
QList<ResourceXml::Edit> signingEdits(const QString &text, bool kotlinDsl, const AndroidProject::BuildType *buildType,
                                      const QString &buildTypeName, QString *error);
// keystore.properties' text: storeFile (with '/' separators), storePassword, keyAlias, keyPassword, escaped for
// java.util.Properties (ISO-8859-1 with \uXXXX escapes).
QString keystoreProperties(const QString &storeFile, const QString &storePassword, const QString &keyAlias, const QString &keyPassword);
// What to append to .gitignore (`existing`, "" when there is none) so it ignores keystore.properties; "" when it does.
QString gitignoreAddition(const QString &existing);

// The offset of the '}' matching the '{' at `open` (strings and comments skipped); -1 when unbalanced.
int closingBrace(const QString &text, int open);

// The signed files a build of `variant` wrote: bundle → <module>/build/outputs/bundle/<variant>/*.aab, else the APKs in
// `apkDir`. Newest first.
QStringList outputs(const QString &moduleDir, const QString &variant, const QString &apkDir, bool bundle);

// R8's files for `variant`: build/outputs/mapping/<variant>/.
struct R8Report {
    QString dir;
    QString mapping, usage;      // paths ("" when missing)
    int removedClasses = 0;      // usage.txt: classes removed as a whole
    int removedMembers = 0;      // … and fields / methods removed from the classes kept
    QStringList missingRules;    // missing_rules.txt's rules (-dontwarn …), when it was written after `since`
};
// `since` (ms since the epoch): missing_rules.txt counts only when the build that started then wrote it; 0: any.
R8Report r8Report(const QString &moduleDir, const QString &variant, qint64 since);

// The rules of `rules` that `existing` (a rule file's text) lacks, one per line, with a comment line naming QODE's
// reason before them; "" when all are there. The text ends with a newline and starts with one when `existing` does not
// end with one.
QString rulesToAppend(const QString &existing, const QStringList &rules, const QString &comment);

// "4.2 MB", "812 KB".
QString sizeText(qint64 bytes);

} // namespace ReleaseConfig
