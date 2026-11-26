#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;

// A signed release build (Generate Signed Bundle / APK…), in a Gradle process of QODE's own (Qt Core):
//
//   gradlew --console=plain --init-script <signing> :app:bundleRelease        (or assemble<Variant> for an APK)
//
// The signing init script (signingInitScript(), in AppPaths::cache("android")) gives the chosen build type a signing
// config in `androidComponents.finalizeDsl`, after the build script ran, so it replaces the build's own signingConfig
// and no file of the project changes. It reads the keystore, alias and passwords from QODE_SIGNING_* variables of the
// Gradle process: nothing secret is on a command line (`ps` shows command lines to every user).
// Android Studio's wizard passes AGP's android.injected.signing.* properties with -P instead; AGP 9.5 does not read
// those from ORG_GRADLE_PROJECT_* variables (tried), and an init script cannot add -P properties.
class SignedBuild : public QObject
{
    Q_OBJECT
public:
    struct Options {
        QString root, module, variant; // ":app", "freeRelease"
        QString buildType;             // the variant's build type: "release"
        bool bundle = true;            // AAB (bundle<Variant>), else APK (assemble<Variant>)
        QString storeFile, storePassword, keyAlias, keyPassword;
        QStringList initScripts;       // more --init-script files (task timings)
    };

    explicit SignedBuild(QObject *parent = nullptr);
    ~SignedBuild() override;

    void start(const Options &options);
    void stop();
    bool isRunning() const { return m_proc != nullptr; }
    const Options &options() const { return m_options; }
    qint64 startedAt() const { return m_started; } // ms since the epoch

    // Gradle's arguments (no secrets in them).
    static QStringList arguments(const Options &options);
    // The environment entries that hand the key to the init script ("QODE_SIGNING_STORE_FILE=…").
    static QStringList environment(const Options &options);
    // ~/.cache/QODE-AGENTIC/android/qode-signing.init.gradle, written when missing or outdated.
    static QString signingInitScript();

signals:
    void started();
    void line(const QString &line);
    void finished(bool ok);

private:
    QProcess *m_proc = nullptr;
    Options m_options;
    QByteArray m_pending;
    qint64 m_started = 0;
    bool m_success = false;
};
