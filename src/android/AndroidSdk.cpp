#include "android/AndroidSdk.h"

#include "platform/Platform.h"
#include "editor/TextEncoding.h"
#include "settings/SettingsManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QVersionNumber>

#include <algorithm>

namespace {

// `sdk.dir` of a local.properties, unescaped (Android Studio writes C\:\\Users\\…).
QString readLocalPropertiesSdk(const QString &projectRoot)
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

QString readSmall(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return TextEncoding::decode(f.read(256 * 1024)).text;
}

// A package.xml: <localPackage path="…" obsolete="…">, <display-name>, <revision><major/><minor/><micro/><preview/>.
bool readPackageXml(const QString &dir, AndroidSdk::Package *out)
{
    const QString xml = readSmall(dir + QStringLiteral("/package.xml"));
    static const QRegularExpression local(QStringLiteral(R"re(<localPackage\s+path="([^"]+)"(?:\s+obsolete="(\w+)")?)re"));
    const auto m = local.match(xml);
    if (!m.hasMatch())
        return false;
    out->path = m.captured(1);
    out->obsolete = m.captured(2) == QLatin1String("true");
    const qsizetype at = m.capturedEnd();
    static const QRegularExpression name(QStringLiteral(R"(<display-name>\s*([^<]*?)\s*</display-name>)"));
    out->name = name.match(xml, at).captured(1);
    static const QRegularExpression revision(QStringLiteral(R"(<revision>(.*?)</revision>)"), QRegularExpression::DotMatchesEverythingOption);
    const QString rev = revision.match(xml, at).captured(1);
    auto part = [&rev](const char *tag) {
        const QRegularExpression re(QStringLiteral("<%1>\\s*(\\d+)\\s*</%1>").arg(QLatin1String(tag)));
        return re.match(rev).captured(1);
    };
    QStringList parts;
    for (const char *t : {"major", "minor", "micro"}) {
        const QString v = part(t);
        if (v.isEmpty())
            break;
        parts << v;
    }
    out->version = parts.join(QLatin1Char('.'));
    const QString preview = part("preview");
    if (!preview.isEmpty())
        out->version += QStringLiteral(" rc") + preview;
    return true;
}

// A package unpacked by hand has only source.properties (Pkg.Revision, Pkg.Desc, Pkg.Path in newer ones).
bool readSourceProperties(const QString &sdk, const QString &dir, AndroidSdk::Package *out)
{
    const QString props = readSmall(dir + QStringLiteral("/source.properties"));
    if (props.isEmpty())
        return false;
    auto value = [&props](const char *key) {
        const QRegularExpression re(QStringLiteral(R"(^\s*%1\s*=\s*(.*?)\s*$)").arg(QRegularExpression::escape(QLatin1String(key))),
                                    QRegularExpression::MultilineOption);
        return re.match(props).captured(1);
    };
    out->path = value("Pkg.Path");
    if (out->path.isEmpty())
        out->path = QDir(sdk).relativeFilePath(dir).replace(QLatin1Char('/'), QLatin1Char(';'));
    out->name = value("Pkg.Desc");
    if (out->name.isEmpty())
        out->name = out->path;
    out->version = value("Pkg.Revision");
    return true;
}

// Folders of an SDK that never hold packages. Android Studio keeps its material icons in icons/ (22 000 folders, read
// in 600 ms and seconds with a cold disk cache: on the UI thread at every project open), emulator skins in skins/ and
// downloadable fonts in fonts/.
bool skippedTopFolder(const QString &name)
{
    static const QStringList names{QStringLiteral("licenses"), QStringLiteral(".temp"), QStringLiteral(".downloadIntermediates"),
                                   QStringLiteral("icons"),    QStringLiteral("skins"), QStringLiteral("fonts")};
    return names.contains(name);
}

// A folder of packages has a few dozen at most (platforms, build-tools, system-images): one with more is something else.
constexpr int kMaxPackageFolders = 256;

// `walked`: the folders looked at, with their modification times: a package installed or removed changes its parent's,
// one updated its own (package.xml replaced), so they tell whether the result still holds.
void collect(const QString &sdk, const QString &dir, int depth, QList<AndroidSdk::Package> *out, QList<QPair<QString, qint64>> *walked)
{
    walked->append({dir, QFileInfo(dir).lastModified().toMSecsSinceEpoch()});
    AndroidSdk::Package p;
    if (readPackageXml(dir, &p) || (depth > 0 && readSourceProperties(sdk, dir, &p))) {
        p.folder = dir;
        out->append(p);
        return; // a package's own sub-folders are its content
    }
    if (depth >= 4)
        return;
    const QStringList subs = QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    if (depth > 0 && subs.size() > kMaxPackageFolders)
        return;
    for (const QString &d : subs) {
        if (depth == 0 && skippedTopFolder(d))
            continue;
        collect(sdk, dir + QLatin1Char('/') + d, depth + 1, out, walked);
    }
}

// "platforms;android-37.0" and "platforms;android-37" name the same platform.
QString platformKey(const QString &path)
{
    if (path.startsWith(QLatin1String("platforms;android-")) && path.endsWith(QLatin1String(".0")))
        return path.left(path.size() - 2);
    return path;
}

} // namespace

QString AndroidSdk::root(const QString &projectRoot, QString *source)
{
    QList<QPair<QString, QString>> candidates;
    if (!projectRoot.isEmpty())
        candidates.append({readLocalPropertiesSdk(projectRoot), QStringLiteral("local.properties")});
    const SettingsManager &settings = SettingsManager::instance();
    candidates.append({settings.androidSdk(), settings.androidSdkIsProjects() ? QStringLiteral("QODE (project)") : QStringLiteral("QODE")});
    candidates.append({originalEnvironment("ANDROID_HOME"), QStringLiteral("ANDROID_HOME")});
    candidates.append({originalEnvironment("ANDROID_SDK_ROOT"), QStringLiteral("ANDROID_SDK_ROOT")});
    candidates.append({androidStudioSdk(), QStringLiteral("Android Studio")});
    for (const QString &d : Platform::androidSdkDirs())
        candidates.append({d, QStringLiteral("default folder")});
    for (const auto &c : std::as_const(candidates))
        if (!c.first.isEmpty() && QFileInfo(c.first).isDir()) {
            if (source)
                *source = c.second;
            return QDir::cleanPath(QDir::fromNativeSeparators(c.first));
        }
    return {};
}

QString AndroidSdk::localPropertiesSdk(const QString &projectRoot)
{
    return projectRoot.isEmpty() ? QString() : readLocalPropertiesSdk(projectRoot);
}

bool AndroidSdk::gradleSeesSource(const QString &source)
{
    return source == QLatin1String("local.properties") || source == QLatin1String("ANDROID_HOME") || source == QLatin1String("ANDROID_SDK_ROOT");
}

QString AndroidSdk::originalEnvironment(const char *name)
{
    static const QString home = qEnvironmentVariable("ANDROID_HOME");
    static const QString sdkRoot = qEnvironmentVariable("ANDROID_SDK_ROOT");
    if (qstrcmp(name, "ANDROID_HOME") == 0)
        return home;
    if (qstrcmp(name, "ANDROID_SDK_ROOT") == 0)
        return sdkRoot;
    return qEnvironmentVariable(name);
}

void AndroidSdk::exportRoot(const QString &sdk)
{
    const QString home = originalEnvironment("ANDROID_HOME"), sdkRoot = originalEnvironment("ANDROID_SDK_ROOT");
    auto put = [](const char *name, const QString &value) {
        if (value.isEmpty())
            qunsetenv(name);
        else
            qputenv(name, value.toLocal8Bit());
    };
    if (sdk.isEmpty()) {
        put("ANDROID_HOME", home);
        put("ANDROID_SDK_ROOT", sdkRoot);
        return;
    }
    const QString native = QDir::toNativeSeparators(sdk);
    put("ANDROID_HOME", native);
    put("ANDROID_SDK_ROOT", sdkRoot.isEmpty() ? QString() : native);
}

QString AndroidSdk::propertiesValue(const QString &path)
{
    QString out = QDir::toNativeSeparators(path);
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char(':'), QStringLiteral("\\:"));
    return out;
}

QList<AndroidSdk::Package> AndroidSdk::packages(const QString &sdk)
{
    if (sdk.isEmpty() || !QFileInfo(sdk).isDir())
        return {};
    // Kept per SDK while no listed folder changed (a few dozen stats instead of reading every package.xml): the
    // status bar asks on every build-file save and project open.
    struct Cached {
        QList<QPair<QString, qint64>> walked;
        QList<Package> packages;
    };
    static QHash<QString, Cached> cache;
    const auto it = cache.constFind(sdk);
    if (it != cache.cend()) {
        const bool same = std::all_of(it->walked.cbegin(), it->walked.cend(), [](const QPair<QString, qint64> &w) {
            return QFileInfo(w.first).lastModified().toMSecsSinceEpoch() == w.second;
        });
        if (same)
            return it->packages;
    }
    Cached c;
    collect(sdk, sdk, 0, &c.packages, &c.walked);
    std::sort(c.packages.begin(), c.packages.end(), [](const Package &a, const Package &b) { return a.path < b.path; });
    cache.insert(sdk, c);
    return c.packages;
}

bool AndroidSdk::hasPackage(const QList<Package> &installed, const QString &path)
{
    const QString key = platformKey(path);
    for (const Package &p : installed)
        if (platformKey(p.path) == key)
            return true;
    return false;
}

QString AndroidSdk::tool(const QString &sdk, const QString &name)
{
    if (sdk.isEmpty())
        return {};
    QStringList dirs;
    if (name == QLatin1String("adb")) {
        dirs << sdk + QStringLiteral("/platform-tools");
    } else if (name == QLatin1String("emulator")) {
        dirs << sdk + QStringLiteral("/emulator");
    } else {
        dirs << sdk + QStringLiteral("/cmdline-tools/latest/bin");
        QStringList versions = QDir(sdk + QStringLiteral("/cmdline-tools")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        versions.removeAll(QStringLiteral("latest"));
        std::sort(versions.begin(), versions.end(), [](const QString &a, const QString &b) {
            return QVersionNumber::fromString(a) > QVersionNumber::fromString(b);
        });
        for (const QString &v : std::as_const(versions))
            dirs << sdk + QStringLiteral("/cmdline-tools/") + v + QStringLiteral("/bin");
        dirs << sdk + QStringLiteral("/tools/bin");
    }
    // adb / adb.exe; sdkmanager / sdkmanager.bat. Only the file this OS runs exists in its SDK.
    const QStringList suffixes = {Platform::exeSuffix(), QStringLiteral(".bat"), QString()};
    for (const QString &d : std::as_const(dirs))
        for (const QString &s : suffixes) {
            const QFileInfo fi(d + QLatin1Char('/') + name + s);
            if (fi.isFile())
                return fi.absoluteFilePath();
        }
    return {};
}

bool AndroidSdk::licencesAccepted(const QString &sdk)
{
    return !sdk.isEmpty() && QFileInfo::exists(sdk + QStringLiteral("/licenses/android-sdk-license"));
}
