#pragma once

#include "terminal/ProblemScanner.h"

#include <QList>
#include <QObject>
#include <QString>

class QProcess;
class QTimer;

// The Android build check (Qt Core): compiles a module's Kotlin and Java the way the build does, in a Gradle process of
// its own that nobody sees, and reads the compiler's errors:
//
//   gradlew --console=plain --continue :app:compileDebugJavaWithJavac :app:processDebugResources
//
// compile…JavaWithJavac depends on compile…Kotlin and the R class; process…Resources (application modules) merges the
// manifest and links the resources, so AAPT's and the manifest merger's errors come too. With a warm Gradle daemon and
// the configuration cache an incremental check takes about a second.
//
// MainWindow runs it after a save in an Android module (never while a build of the user's runs). It is the truth the
// Kotlin language server cannot be for Android code: R and new resources, errors in files that are not open, and the
// Compose compiler's own checks. Only errors are kept: Kotlin's incremental compile re-reports every error after a failed
// build, but prints warnings only for the files it compiled again, so warnings would come and go between saves.
class AndroidCheck : public QObject
{
    Q_OBJECT
public:
    explicit AndroidCheck(QObject *parent = nullptr);
    ~AndroidCheck() override;

    void setResourceResolver(ProblemScanner::ResourceResolver resolver) { m_resolver = std::move(resolver); }
    // Starts a check; one that is running is stopped first (a newer save makes its result stale). `extraArgs` go to
    // Gradle before the tasks (the Compose preview's init script, its properties and task).
    void check(const QString &root, const QString &module, const QString &variant, bool application, const QStringList &extraArgs = {});
    void cancel();
    bool isRunning() const { return m_proc != nullptr; }
    QString module() const { return m_module; }
    // The errors of the last finished check (cleared when a check starts for another project).
    const QList<BuildProblem> &problems() const { return m_problems; }
    // ":app:compileDebugJavaWithJavac" (+ ":app:processDebugResources" for an application module)
    static QStringList tasksOf(const QString &module, const QString &variant, bool application);

signals:
    void started();
    // The check ended: `compiled` when the build went through; `failedToRun` when Gradle itself failed before compiling
    // (a broken build script, no JDK), then `reason` is Gradle's first words about it.
    void finished(bool compiled, bool failedToRun, const QString &reason);

private:
    QProcess *m_proc = nullptr;
    QTimer *m_timeout;
    ProblemScanner m_scanner;
    ProblemScanner::ResourceResolver m_resolver;
    QList<BuildProblem> m_problems, m_found;
    QString m_root, m_module, m_output;
    QByteArray m_pending;
};
