#pragma once

#include "gradle/GradleEvents.h"

#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

// Project > Gradle Build Doctor… and the chat's gradle_doctor: what makes a Gradle build slower than it needs to be,
// read from gradle.properties (the project's and the user's), the build scripts (kapt where KSP would do) and the
// builds QODE ran (GradleEvents::history: configuration time, the slowest tasks, tasks that run again although nothing
// changed). Qt Core only; reading the files is gather(), the rest is pure.
namespace BuildDoctor {

struct Finding {
    enum Level { Warning, Tip, Info };
    QString id;      // stable: "configuration-cache", "jvmargs", "kapt:app/build.gradle.kts", "rerun:<task>", "slowest" …
    Level level = Tip;
    QString title;   // one line
    QString detail;  // a few sentences: what was found, why it costs time, what the fix does
    QString file;    // where to look ("" none); line 1-based, 0 = the file
    int line = 0;
    QString property, value; // a safe fix: this line in the project's gradle.properties
    QString prompt;          // a fix that needs code changes: what to ask the QODE chat
};

struct BuildFile {
    QString path, text;
};

struct Inputs {
    QString root;
    QString propsFile, propsText;         // <root>/gradle.properties (may not exist)
    QString userPropsFile, userPropsText; // $GRADLE_USER_HOME/gradle.properties: its values win
    QString gradleVersion;                // from the wrapper; "" unknown
    QList<BuildFile> buildFiles;          // build.gradle(.kts) files of the build, settings first
    QString catalogText;                  // gradle/libs.versions.toml
    int modules = 1;                      // build files with a project in them
    bool android = false;
    QList<GradleEvents::Build> history;   // oldest first
};

Inputs gather(const QString &root, const QString &gradleUserHome);
QList<Finding> examine(const Inputs &in);

// A gradle.properties value: the last `key=value` / `key: value` / `key value` line (comments and continuation lines
// handled). `found` false when the key is not set.
QString property(const QString &text, const QString &key, bool *found = nullptr, int *line = nullptr);
// The edit that sets key=value: that line replaced in place, else a line appended. `start` / `length` in `text`.
struct Edit {
    int start = 0, length = 0;
    QString text;
};
Edit setProperty(const QString &text, const QString &key, const QString &value);
// -Xmx in a JVM argument line in MB (512 for "-Xmx512m", 4096 for "-Xmx4g"); 0 when none.
int xmxMb(const QString &jvmArgs);
// `jvmArgs` with its -Xmx set to `mb` (added in front when it has none).
QString withXmx(const QString &jvmArgs, int mb);

// Short text for the chat (one line per finding: level, title, then the detail).
QString report(const QList<Finding> &findings, int builds);

} // namespace BuildDoctor
