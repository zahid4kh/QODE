#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// The Android SDK on this machine (Qt Core only): where it is, what is installed, and its tools. Nothing is written.
class AndroidSdk
{
public:
    // The SDK folder, empty when there is none. In this order, the first folder that exists: `sdk.dir` in the
    // project's local.properties (when projectRoot is given), ANDROID_HOME, ANDROID_SDK_ROOT, the SDK Android Studio
    // records (its newest settings folder's options/android.sdk.path.xml), then Android Studio's default install folder
    // (Platform::androidSdkDirs). `source` receives where it came from ("local.properties", "ANDROID_HOME", …).
    static QString root(const QString &projectRoot = QString(), QString *source = nullptr);

    // `path` written as a local.properties value, the way Android Studio writes it: '\' and ':' escaped
    // (C\:\\Users\\me\\AppData\\Local\\Android\\Sdk on Windows; a Unix path stays as it is).
    static QString propertiesValue(const QString &path);

    struct Package {
        QString path;    // sdkmanager's name: "platforms;android-37.0", "build-tools;36.0.0", "platform-tools"
        QString name;    // "Android SDK Platform 37.0"
        QString version; // "37.0.1", "36.1.0 rc1"
        QString folder;  // absolute folder
        bool obsolete = false;
    };
    // The installed packages: each folder with a package.xml (or, for packages unpacked by hand, a source.properties),
    // sorted by path. Read from disk on every call (a few dozen small files).
    static QList<Package> packages(const QString &sdk);
    // Whether `path` is installed. A platform matches with or without its ".0" (android-37 = android-37.0).
    static bool hasPackage(const QList<Package> &installed, const QString &path);

    // A tool's file, "" when it is not installed: "adb" and "emulator" (.exe on Windows), "sdkmanager" and "avdmanager"
    // (.bat on Windows; from cmdline-tools/latest, else the newest cmdline-tools/<version>, else the old tools/bin).
    static QString tool(const QString &sdk, const QString &name);
    // Whether the SDK licence was accepted (licenses/android-sdk-license exists): sdkmanager and Gradle install packages
    // only then.
    static bool licencesAccepted(const QString &sdk);
};
