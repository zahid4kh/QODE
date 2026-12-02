#pragma once

#include <QObject>
#include <QString>

class QProcess;

// Builds an Android app and puts it on a device (Qt Core): the Android bar's Run, Debug and live reload. One Gradle
// process that QODE starts itself (not in the terminal), so it can be stopped, restarted and followed:
//
//   gradlew --console=plain [--continuous] --init-script <deploy> --init-script <events> -Pqode.deploy.…=… :app:qodeDeploy
//
// The deploy init script (deployInitScript(), in AppPaths::cache("android")) registers `qodeDeploy` in the app module:
// it depends on assemble<Variant>, then installs the APK(s) the build wrote (output-metadata.json) with
// `adb install -r -t --user current` and starts the launcher activity with `am start -S [-D]`. Gradle's own
// install<Variant> installs for every user on the device (a work profile, Samsung's Secure Folder: a second copy of the
// app); Android Studio installs for the current user only, and so does this.
//
// Live reload (`live`): Gradle's continuous build. After the first deploy Gradle waits for a change to any input of
// the build (Kotlin / Java sources, resources, the manifest, assets) and runs the build again: each save that changes
// the app rebuilds it incrementally, reinstalls it and starts it again. Code is not swapped into the running app
// (Android Studio's Apply Changes and Live Edit need its own agent on the device): the app restarts.
class AndroidRunner : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Building, Installing, Watching };

    struct Options {
        QString root;      // the Gradle build
        QString module;    // ":app"
        QString variant;   // "freeDebug"
        QString serial;    // the device (ANDROID_SERIAL too)
        QString adb;
        QString apkDir;    // <module>/build/outputs/apk/<flavors>/<buildType>
        QString component; // "<appId>/<activity>"; "" = install only
        QStringList initScripts; // more --init-script files (task timings)
        bool live = false;
        bool waitForDebugger = false; // am start -D
        QString composable; // a Compose preview to show: component is then <appId>/<ComposePreview::kActivity>
        QString provider;   // its @PreviewParameter provider class
    };

    explicit AndroidRunner(QObject *parent = nullptr);
    ~AndroidRunner() override;

    void start(const Options &options); // stops a running build first
    void stop();
    bool isRunning() const { return m_proc != nullptr; }
    bool isLive() const { return m_proc && m_options.live; }
    State state() const { return m_state; }
    const Options &options() const { return m_options; }

    // The Gradle arguments of `options` (for a command line: AndroidProject's run configurations).
    static QStringList arguments(const Options &options);
    // ~/.cache/QODE-AGENTIC/android/qode-deploy.init.gradle, written when missing or outdated.
    static QString deployInitScript();

signals:
    void output(const QString &text);  // what Gradle and adb print, as it comes
    void line(const QString &line);    // the same, one complete line at a time
    void stateChanged();
    void buildStarted(bool afterChange); // a build begins: the first (false), or one after a saved change in live mode
    void buildFinished(bool failed);
    void appStarted();                 // `am start` went through
    void finished();                   // the process ended (stopped, or a one-shot run is done)

private:
    void setState(State s);
    void onLine(const QString &line);

    QProcess *m_proc = nullptr;
    Options m_options;
    State m_state = State::Idle;
    QByteArray m_pending;
    bool m_failed = false;
};
