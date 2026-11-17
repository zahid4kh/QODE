#include "android/AndroidSdk.h"

#include "platform/Platform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QVersionNumber>

#include <algorithm>

namespace {

// `sdk.dir` of a local.properties, unescaped (Android Studio writes C\:\\Users\\…).
QString localPropertiesSdk(const QString &projectRoot)
{
    QFile f(projectRoot + QStringLiteral("/local.properties"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression re(QStringLiteral(R"(^\s*sdk\.dir\s*[=:]\s*(.*?)\s*$)"));
    for (const QString &line : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
        const auto m = re.match(line);
        if (!m.hasMatch())
            continue;
        QString out;
        const QString v = m.captured(1);
        for (int i = 0; i < v.size(); ++i) {
            if (v.at(i) == QLatin1Char('\\') && i + 1 < v.size())
                ++i;
            out += v.at(i);
        }
        return out;
    }
    return {};
}

// The SDK the newest Android Studio settings folder records ($USER_HOME$/Android/Sdk), empty when none does.
QString androidStudioSdk()
{
    const QString base = Platform::androidStudioConfigRoot();
    if (base.isEmpty())
        return {};
    struct Folder {
        QVersionNumber version;
        QString path;
    };
    QList<Folder> folders;
    static const QRegularExpression name(QStringLiteral(R"(^AndroidStudio(?:Preview)?(\d+(?:\.\d+)*)$)"));
    for (const QString &d : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const auto m = name.match(d);
        if (m.hasMatch())
            folders.append({QVersionNumber::fromString(m.captured(1)), base + QLatin1Char('/') + d});
    }
    std::sort(folders.begin(), folders.end(), [](const Folder &a, const Folder &b) { return a.version > b.version; });
    static const QRegularExpression value(QStringLiteral(R"re(name="androidSdkAbsolutePath"\s+value="([^"]+)")re"));
    for (const Folder &f : std::as_const(folders)) {
        QFile file(f.path + QStringLiteral("/options/android.sdk.path.xml"));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const auto m = value.match(QString::fromUtf8(file.readAll()));
        if (!m.hasMatch())
            continue;
        QString path = m.captured(1);
        path.replace(QStringLiteral("$USER_HOME$"), QDir::homePath());
        return QDir::fromNativeSeparators(path);
    }
    return {};
}

} // namespace

QString AndroidSdk::root(const QString &projectRoot)
{
    QStringList candidates;
    if (!projectRoot.isEmpty())
        candidates << localPropertiesSdk(projectRoot);
    candidates << qEnvironmentVariable("ANDROID_HOME") << qEnvironmentVariable("ANDROID_SDK_ROOT") << androidStudioSdk();
    candidates << Platform::androidSdkDirs();
    for (const QString &c : std::as_const(candidates))
        if (!c.isEmpty() && QFileInfo(c).isDir())
            return QDir::cleanPath(QDir::fromNativeSeparators(c));
    return {};
}

QString AndroidSdk::propertiesValue(const QString &path)
{
    QString out = QDir::toNativeSeparators(path);
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char(':'), QStringLiteral("\\:"));
    return out;
}
