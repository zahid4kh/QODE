#pragma once

#include <QString>

// The Android SDK on this machine (Qt Core only). Finding it is all this does for now; the package inventory and
// sdkmanager come with the SDK dialog.
class AndroidSdk
{
public:
    // The SDK folder, empty when there is none. In this order, the first folder that exists: `sdk.dir` in the
    // project's local.properties (when projectRoot is given), ANDROID_HOME, ANDROID_SDK_ROOT, the SDK Android Studio
    // records (its newest settings folder's options/android.sdk.path.xml), then Android Studio's default install folder
    // (Platform::androidSdkDirs).
    static QString root(const QString &projectRoot = QString());

    // `path` written as a local.properties value, the way Android Studio writes it: '\' and ':' escaped
    // (C\:\\Users\\me\\AppData\\Local\\Android\\Sdk on Windows; a Unix path stays as it is).
    static QString propertiesValue(const QString &path);
};
