#include "android/AndroidSdkInstaller.h"

#include "android/AndroidSdk.h"
#include "filesystem/ZipExtract.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>
#include <QUrl>
#include <QVersionNumber>
#include <QXmlStreamReader>

#include <algorithm>
#include <memory>

namespace {
constexpr int kNetworkTimeoutMs = 30000;
const char *const kRepository = "https://dl.google.com/android/repository/";

QString replyError(QNetworkReply *r)
{
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return status >= 400 ? QObject::tr("HTTP %1 from %2").arg(status).arg(r->url().host()) : r->errorString();
}

// The manifest's names for this machine.
QString hostOs()
{
    return Platform::osTag() == QLatin1String("win") ? QStringLiteral("windows") : QStringLiteral("linux");
}

QString hostArch()
{
    const QString cpu = QSysInfo::currentCpuArchitecture();
    if (cpu == QLatin1String("x86_64"))
        return QStringLiteral("x64");
    if (cpu.startsWith(QLatin1String("arm64")) || cpu == QLatin1String("aarch64"))
        return QStringLiteral("aarch64");
    return cpu;
}

struct Archive {
    QString url, sha1, os, arch;
    qint64 size = 0;
};

struct RemotePackage {
    QString path, channel;
    QList<Archive> archives;
};

// <remotePackage path="…"> with its <channelRef ref="channel-N"/> and <archives>; channel ids mapped to their names
// (<channel id="channel-0">stable</channel>).
QList<RemotePackage> parseManifest(const QByteArray &xml)
{
    QList<RemotePackage> out;
    QHash<QString, QString> channels;
    QXmlStreamReader r(xml);
    RemotePackage pkg;
    Archive archive;
    bool inPackage = false, inArchive = false;
    while (!r.atEnd()) {
        r.readNext();
        const QString name = r.name().toString();
        if (r.isStartElement()) {
            if (name == QLatin1String("channel")) {
                const QString id = r.attributes().value(QLatin1String("id")).toString();
                channels.insert(id, r.readElementText().trimmed());
            } else if (name == QLatin1String("remotePackage")) {
                pkg = RemotePackage();
                pkg.path = r.attributes().value(QLatin1String("path")).toString();
                inPackage = true;
            } else if (inPackage && name == QLatin1String("channelRef")) {
                pkg.channel = r.attributes().value(QLatin1String("ref")).toString();
            } else if (inPackage && name == QLatin1String("archive")) {
                archive = Archive();
                inArchive = true;
            } else if (inArchive && name == QLatin1String("size")) {
                archive.size = r.readElementText().trimmed().toLongLong();
            } else if (inArchive && name == QLatin1String("checksum")) {
                const QString type = r.attributes().value(QLatin1String("type")).toString();
                const QString value = r.readElementText().trimmed().toLower();
                if (type.isEmpty() || type == QLatin1String("sha1"))
                    archive.sha1 = value;
            } else if (inArchive && name == QLatin1String("url")) {
                archive.url = r.readElementText().trimmed();
            } else if (inArchive && name == QLatin1String("host-os")) {
                archive.os = r.readElementText().trimmed();
            } else if (inArchive && name == QLatin1String("host-arch")) {
                archive.arch = r.readElementText().trimmed();
            }
        } else if (r.isEndElement()) {
            if (name == QLatin1String("archive") && inArchive) {
                pkg.archives << archive;
                inArchive = false;
            } else if (name == QLatin1String("remotePackage") && inPackage) {
                out << pkg;
                inPackage = false;
            }
        }
    }
    for (RemotePackage &p : out)
        p.channel = channels.value(p.channel, p.channel.isEmpty() ? QStringLiteral("stable") : p.channel);
    return out;
}

// The newest stable package under `prefix` ("platforms;android-", "build-tools;") whose rest is a plain version
// (no "-rc1", "-ext15", codenames).
QString newestStable(const QList<RemotePackage> &all, const QString &prefix)
{
    static const QRegularExpression plain(QStringLiteral(R"(^\d+(\.\d+)*$)"));
    QString best;
    QVersionNumber bestVersion;
    for (const RemotePackage &p : all) {
        if (p.channel != QLatin1String("stable") || !p.path.startsWith(prefix))
            continue;
        const QString rest = p.path.mid(prefix.size());
        if (!plain.match(rest).hasMatch())
            continue;
        const QVersionNumber v = QVersionNumber::fromString(rest);
        if (best.isEmpty() || v > bestVersion) {
            best = p.path;
            bestVersion = v;
        }
    }
    return best;
}

QString sdkmanagerIn(const QString &dir)
{
    for (const QString &name : {QStringLiteral("sdkmanager"), QStringLiteral("sdkmanager.bat")})
        if (QFileInfo(dir + QStringLiteral("/bin/") + name).isFile())
            return dir + QStringLiteral("/bin/") + name;
    return {};
}

void recordDownload(const QString &path)
{
    QStringList all = AndroidSdkInstaller::downloaded();
    if (std::any_of(all.cbegin(), all.cend(), [&path](const QString &p) { return Platform::samePath(p, path); }))
        return;
    all << path;
    QDir().mkpath(QFileInfo(AndroidSdkInstaller::recordFile()).absolutePath());
    QSaveFile file(AndroidSdkInstaller::recordFile());
    if (file.open(QIODevice::WriteOnly)) {
        file.write(all.join(QLatin1Char('\n')).toUtf8() + '\n');
        file.commit();
    }
}

} // namespace

QString AndroidSdkInstaller::defaultRoot()
{
    return AppPaths::isPortable() ? AppPaths::data(QStringLiteral("android-sdk")) : Platform::androidSdkDefaultDir();
}

QString AndroidSdkInstaller::recordFile()
{
    return AppPaths::data(QStringLiteral("downloaded-android-sdk.txt"));
}

QStringList AndroidSdkInstaller::downloaded()
{
    QStringList out;
    QFile file(recordFile());
    if (!file.open(QIODevice::ReadOnly))
        return out;
    for (const QByteArray &line : file.readAll().split('\n')) {
        const QString path = QDir::fromNativeSeparators(QString::fromUtf8(line).trimmed());
        if (!path.isEmpty() && QFileInfo(path).isDir()
            && std::none_of(out.cbegin(), out.cend(), [&path](const QString &p) { return Platform::samePath(p, path); }))
            out << path;
    }
    return out;
}

AndroidSdkInstaller::AndroidSdkInstaller(QObject *parent) : QObject(parent)
{
    m_net.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

AndroidSdkInstaller::~AndroidSdkInstaller()
{
    if (m_active)
        cancel();
    if (m_thread)
        m_thread->wait(); // it reads m_cancelUnpack
}

QString AndroidSdkInstaller::workDir() const
{
    return m_root + QStringLiteral("/.qode-download");
}

void AndroidSdkInstaller::start(const QString &sdkRoot)
{
    if (m_active)
        return;
    m_root = QDir::cleanPath(QDir::fromNativeSeparators(sdkRoot));
    m_latestPlatform.clear();
    m_latestBuildTools.clear();
    m_cancelUnpack = false;
    m_active = true;
    m_createdRoot = !QFileInfo::exists(m_root);
    Platform::removeTree(workDir()); // leftovers of an interrupted run
    if (!QDir().mkpath(workDir())) {
        abort(tr("Could not create %1").arg(QDir::toNativeSeparators(workDir())));
        return;
    }
    readManifest();
}

void AndroidSdkInstaller::cancel()
{
    if (!m_active)
        return;
    m_cancelUnpack = true;
    abort(tr("Cancelled"));
}

void AndroidSdkInstaller::abort(const QString &error)
{
    m_active = false;
    m_cancelUnpack = true;
    if (m_reply)
        m_reply->abort();
    m_file.close();
    Platform::removeTree(workDir());
    if (m_createdRoot && QDir(m_root).isEmpty()) // the folder QODE made for nothing
        QDir().rmdir(m_root);
    emit progress(-1, 0);
    emit failed(error);
}

QNetworkReply *AndroidSdkInstaller::get(const QUrl &url)
{
    QNetworkRequest req(url);
    req.setTransferTimeout(kNetworkTimeoutMs);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QODE"));
    m_reply = m_net.get(req);
    return m_reply;
}

void AndroidSdkInstaller::readManifest()
{
    emit stageChanged(tr("Reading Google's SDK repository…"));
    emit progress(0, 0);
    QNetworkReply *r = get(QUrl(QLatin1String(kRepository) + QStringLiteral("repository2-3.xml")));
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater();
        if (!m_active)
            return;
        if (r->error() != QNetworkReply::NoError) {
            abort(tr("Could not read the SDK repository at dl.google.com: %1").arg(replyError(r)));
            return;
        }
        const QList<RemotePackage> all = parseManifest(r->readAll());
        m_latestPlatform = newestStable(all, QStringLiteral("platforms;android-"));
        m_latestBuildTools = newestStable(all, QStringLiteral("build-tools;"));
        if (!AndroidSdk::tool(m_root, QStringLiteral("sdkmanager")).isEmpty()) { // already set up
            Platform::removeTree(workDir());
            m_active = false;
            emit progress(-1, 0);
            emit finished(m_root);
            return;
        }
        const auto tools = std::find_if(all.cbegin(), all.cend(), [](const RemotePackage &p) { return p.path == QLatin1String("cmdline-tools;latest"); });
        const Archive *pick = nullptr;
        if (tools != all.cend())
            for (const Archive &a : tools->archives)
                if (a.os == hostOs() && (a.arch.isEmpty() || a.arch == hostArch()) && (!pick || !a.arch.isEmpty()))
                    pick = &a; // an archive for this exact CPU wins over one for any CPU
        static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{40}$"));
        static const QRegularExpression safeName(QStringLiteral(R"(^[\w.-]+\.zip$)"));
        if (!pick || !hex.match(pick->sha1).hasMatch() || !safeName.match(pick->url).hasMatch()) {
            abort(tr("Google's SDK repository lists no Command-line Tools for %1 / %2.").arg(hostOs(), hostArch()));
            return;
        }
        m_url = QLatin1String(kRepository) + pick->url;
        m_name = pick->url;
        m_size = pick->size;
        m_expectedHash = pick->sha1;
        const QStorageInfo disk(workDir());
        const qint64 need = qMax<qint64>(m_size, 50LL << 20) * 3; // archive + unpacked copy + slack
        if (disk.isValid() && disk.bytesAvailable() < need) {
            abort(tr("Not enough free disk space: about %1 are needed, %2 available.")
                      .arg(QLocale().formattedDataSize(need), QLocale().formattedDataSize(disk.bytesAvailable())));
            return;
        }
        download();
    });
}

void AndroidSdkInstaller::download()
{
    emit stageChanged(tr("Downloading %1…").arg(m_name));
    m_file.setFileName(workDir() + QLatin1Char('/') + m_name);
    if (!m_file.open(QIODevice::WriteOnly)) {
        abort(tr("Could not write %1: %2").arg(QDir::toNativeSeparators(m_file.fileName()), m_file.errorString()));
        return;
    }
    m_hash.reset();
    QNetworkReply *r = get(QUrl(m_url));
    connect(r, &QNetworkReply::readyRead, this, [this, r] {
        if (!m_active || r->error() != QNetworkReply::NoError)
            return;
        const QByteArray chunk = r->readAll();
        m_hash.addData(chunk);
        if (m_file.write(chunk) != chunk.size())
            abort(tr("Could not write the download: %1").arg(m_file.errorString()));
    });
    connect(r, &QNetworkReply::downloadProgress, this, [this](qint64 done, qint64 total) {
        if (m_active)
            emit progress(done, total > 0 ? total : m_size);
    });
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater();
        if (!m_active)
            return;
        if (r->error() == QNetworkReply::NoError) {
            const QByteArray rest = r->readAll();
            m_hash.addData(rest);
            m_file.write(rest);
        }
        m_file.close();
        if (r->error() != QNetworkReply::NoError) {
            abort(tr("Download failed: %1").arg(replyError(r)));
            return;
        }
        emit stageChanged(tr("Verifying checksum…"));
        if (QString::fromLatin1(m_hash.result().toHex()) != m_expectedHash) {
            abort(tr("The downloaded file is corrupt (checksum mismatch). Try again."));
            return;
        }
        extract();
    });
}

void AndroidSdkInstaller::extract()
{
    emit stageChanged(tr("Unpacking…"));
    emit progress(0, 0);
    struct Result {
        bool ok = false;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const QString zip = m_file.fileName(), out = workDir() + QStringLiteral("/unpacked");
    std::atomic_bool *cancel = &m_cancelUnpack;
    QThread *thread = QThread::create([result, zip, out, cancel] {
        QDir().mkpath(out);
        result->ok = ZipExtract::extract(zip, out, &result->error, [cancel](qint64, qint64) { return !cancel->load(); });
    });
    // The thread only touches its own copies and the atomic flag, and the destructor waits for it.
    m_thread = thread;
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, result] {
        if (!m_active)
            return;
        if (!result->ok) {
            abort(tr("Unpacking failed: %1").arg(result->error));
            return;
        }
        finalize();
    });
    thread->start();
}

void AndroidSdkInstaller::finalize()
{
    emit stageChanged(tr("Setting up…"));
    const QString top = workDir() + QStringLiteral("/unpacked/cmdline-tools"); // the archive holds one folder
    if (sdkmanagerIn(top).isEmpty()) {
        abort(tr("The archive does not have the expected layout (no cmdline-tools/bin/sdkmanager)."));
        return;
    }
    const QString target = m_root + QStringLiteral("/cmdline-tools/latest");
    if (QFileInfo::exists(target)) {
        abort(tr("%1 already exists but holds no sdkmanager. Move it away, then try again.").arg(QDir::toNativeSeparators(target)));
        return;
    }
    QDir().mkpath(m_root + QStringLiteral("/cmdline-tools"));
    if (!QDir().rename(top, target)) {
        abort(tr("Could not move the Command-line Tools to %1").arg(QDir::toNativeSeparators(target)));
        return;
    }
    Platform::removeTree(workDir());
    recordDownload(m_createdRoot ? m_root : target);
    m_active = false;
    emit progress(-1, 0);
    emit finished(m_root);
}
