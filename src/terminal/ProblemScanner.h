#pragma once

#include <QSet>
#include <QString>
#include <QStringDecoder>
#include <QStringList>

#include <functional>

// An error or warning a compiler printed in the terminal, with the file it points at (existing on disk).
struct BuildProblem {
    QString path;
    int line = 0, column = 0; // 1-based; 0 when the output gives none (linker errors)
    bool error = true;        // else a warning
    QString message;
    QString code;   // the check's id when the tool names one (Android lint's "UnusedResources")
    QString detail; // more about it for the tooltip (lint's explanation)
};

// Reads a shell's raw output line by line (escape sequences removed) and picks out compiler diagnostics:
// gcc / clang / javac / mypy "path:line[:col]: error|warning: message", MSVC / tsc / C# "path(line[,col]): error C2065:
// message", rustc's "error: ..." followed by "--> path:line:col", ld's "file.cpp:(.text+0x1a): undefined reference to ...",
// "CMake Error at CMakeLists.txt:12 (...)", Kotlin's "e: file:///abs/X.kt:12:5 message" (Gradle, Maven; also build scripts'
// "…/build.gradle.kts:15:9: message" and KSP's "e: [ksp] /abs/X.kt:12: message") and Maven's "[ERROR] /abs/X.java:[12,5]
// message". Android builds: the manifest merger's "/abs/AndroidManifest.xml:14:9-24:20 Error:" with the message on the
// next line, AGP's "ERROR: /abs/file:14:9-25:20: AAPT: error: message" and R8's "ERROR: /abs/rules.keep:15:1: R8: message",
// and AAPT's resource linking errors "<namespace>.app-main-41:/layout/x.xml:5: error: message", whose made-up location
// the resource resolver maps to the source file. Gradle's "* Where: Build file '/abs/build.gradle' line: 12" gives a
// problem with the first lines of the "* What went wrong:" block that follows. Paths may be Windows ones (C:\…, C:/…,
// /C:/…). Relative paths are looked up in make's "Entering directory" folder, then in the folders the terminal supplies.
class ProblemScanner
{
public:
    void setFolders(std::function<QStringList()> provider) { m_folders = std::move(provider); }
    // AAPT's "<id>:/<folder>/<file>" locations (merged resources) → the source file and line; false when unknown.
    using ResourceResolver = std::function<bool(const QString &id, const QString &file, int line, QString *path, int *outLine)>;
    void setResourceResolver(ResourceResolver resolver) { m_resources = std::move(resolver); }
    // Feeds output; returns the problems completed by it (each one once until reset()).
    QList<BuildProblem> feed(const QByteArray &data);
    void reset(); // a new command starts

private:
    void scanLine(const QString &line, QList<BuildProblem> *out);
    QString resolve(const QString &raw) const;
    void add(BuildProblem p, QList<BuildProblem> *out);

    std::function<QStringList()> m_folders;
    ResourceResolver m_resources;
    QStringDecoder m_decoder{QStringDecoder::Utf8};
    QString m_partial;      // text after the last line break
    QString m_makeDir;      // make's current "Entering directory"
    QString m_rustMessage;  // "error[E0425]: ..." waiting for its "--> path:line:col"
    bool m_rustError = true;
    BuildProblem m_cmake;   // "CMake Error at ..." waiting for its message on a following line
    bool m_cmakePending = false;
    BuildProblem m_manifest; // the manifest merger's location line, waiting for its message
    bool m_manifestPending = false;
    BuildProblem m_where;    // Gradle's "* Where: Build file … line: N", waiting for "* What went wrong:"
    int m_whereState = 0;    // 0 none, 1 location known, 2 inside "What went wrong" (message lines follow)
    QStringList m_whereText;
    QSet<QString> m_located; // path:line of the problems found (a Where block repeats a script error)
    QSet<QString> m_seen;
};
