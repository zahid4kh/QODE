#pragma once

#include <QList>
#include <QString>

// Android lint's findings (Qt Core), read from the reports AGP's lint<Variant> task writes for a module:
//
//   <module>/build/reports/lint-results-<variant>.sarif   (SARIF 2.1: AGP 7+ writes it by default)
//   <module>/build/reports/lint-results-<variant>.xml     (lint's own XML: the fallback for builds without SARIF)
//
// The report is written before lint fails the build on an error (abortOnError), so a failed lint run still has one.
// Lines and columns are 1-based; SARIF's endColumn is one past the last character, and so is `endColumn` here.
namespace AndroidLint {

struct Edit {
    QString path;
    int startLine = 0, startColumn = 0, endLine = 0, endColumn = 0; // 1-based, end exclusive
    QString text;
};

// A fix lint offers ("Delete label", "Change to 1.19.1"): edits to apply together.
struct Fix {
    QString description;
    QList<Edit> edits;
};

struct Issue {
    enum Severity { Error, Warning, Information };
    QString id;          // "UnusedResources"
    QString path;        // absolute, '/' separators
    int line = 0, column = 0, endLine = 0, endColumn = 0; // 0 when the report has none
    Severity severity = Warning;
    QString message;
    QString summary;     // the check's one-line name ("Unused resources")
    QString explanation; // the check's description (plain text)
    QString category;    // "Correctness", "Performance", …
    QString url;         // more about the check, when given
    QList<Fix> fixes;
};

// The reports of a module's variant (the files above; they need not exist).
QString sarifReport(const QString &moduleDir, const QString &variant);
QString xmlReport(const QString &moduleDir, const QString &variant);

// Reads the newer of the two reports. Findings in files that do not exist (a library's lint.jar with a broken base
// URI) are left out. `stamp`: the report's time (ms since the epoch), 0 when there is none.
QList<Issue> read(const QString &moduleDir, const QString &variant, qint64 *stamp = nullptr, QString *error = nullptr);

QList<Issue> parseSarif(const QByteArray &json, QString *error = nullptr);
// `root` resolves relative locations (the XML report's are relative to the module folder in some AGP versions).
QList<Issue> parseXml(const QByteArray &xml, const QString &root, QString *error = nullptr);

// Suppression, by file type: Kotlin / Java "@SuppressLint", XML "tools:ignore", Gradle / TOML "noinspection" comments.
enum class Suppress { None, Annotation, ToolsIgnore, Comment };
Suppress suppressionFor(const QString &path);
// A change to a text: replace `length` characters at `position` (offsets in the text it was made for).
struct Change {
    int position = 0, length = 0;
    QString text;
};
// What suppresses the issue where lint looks for it (`line` / `column` 1-based), or nothing when no place was found:
// - Kotlin / Java: @SuppressLint("Id") above the declaration around the line (merged into one already there), and
//   the android.annotation.SuppressLint import;
// - XML: tools:ignore="Id" on the element around the position (merged), and xmlns:tools on the root element;
// - Gradle / TOML: a "//noinspection Id" / "#noinspection Id" line above (merged).
QList<Change> suppression(const QString &path, const QString &text, int line, int column, const QString &id);
// `text` with the changes made (they must not overlap).
QString applied(QString text, QList<Change> changes);

} // namespace AndroidLint
