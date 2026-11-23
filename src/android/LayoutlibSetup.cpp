#include "android/LayoutlibSetup.h"

#include "filesystem/ZipExtract.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStorageInfo>
#include <QUrl>

#include <memory>

namespace {

constexpr int kNetworkTimeoutMs = 60000;
const char *const kGoogle = "https://dl.google.com/android/maven2/";
const char *const kCentral = "https://repo1.maven.org/maven2/";

struct Artifact {
    const char *repo;
    const char *path;  // below the repository
    const char *file;  // name in the install folder
    const char *sha1;
    qint64 size;
    const char *unpackTo; // an archive unpacked into this folder (then deleted), or nullptr for a jar kept as it is
};

// Pinned: layoutlib and layoutlib-api go together (Paparazzi pairs them the same way); a newer layoutlib is a new
// version folder.
const char *const kVersion = "17.0.4";

QList<Artifact> artifacts()
{
    const bool win = Platform::osTag() == QLatin1String("win");
    return {
        {kGoogle, "com/android/tools/layoutlib/layoutlib/17.0.4/layoutlib-17.0.4.jar", "layoutlib.jar",
         "8bc4371c8d5a1fa1419fbff937fef5ddcd61741a", 63319925, nullptr},
        win ? Artifact{kGoogle, "com/android/tools/layoutlib/layoutlib-runtime/17.0.4/layoutlib-runtime-17.0.4-win.jar", "runtime.jar",
                       "e91aad036dceee9e17e78664cc0e339e6d48c343", 77392125, "runtime"}
            : Artifact{kGoogle, "com/android/tools/layoutlib/layoutlib-runtime/17.0.4/layoutlib-runtime-17.0.4-linux.jar", "runtime.jar",
                       "20aa2ada60fa749650521ed8775037a803c540b5", 82190774, "runtime"},
        {kGoogle, "com/android/tools/layoutlib/layoutlib-resources/17.0.4/layoutlib-resources-17.0.4.jar", "resources.jar",
         "a38dee7630f96d0875ee4c2441e4242aca38baaf", 36468955, "resources"},
        {kGoogle, "com/android/tools/layoutlib/layoutlib-api/32.5.2/layoutlib-api-32.5.2.jar", "layoutlib-api.jar",
         "8f655b3d30a60639f6ece73c9721caa86966e9ed", 126836, nullptr},
        {kGoogle, "com/android/tools/sdk-common/32.5.2/sdk-common-32.5.2.jar", "sdk-common.jar", "c8a3c71756d8018070193771448d6ab298f87cf7",
         1658317, nullptr},
        {kGoogle, "androidx/compose/animation/animation-tooling-internal/1.13.0/animation-tooling-internal-1.13.0.jar",
         "animation-tooling-internal.jar", "c366b7884f174d6af1f6a1ba6ff00f9c49d2386a", 11567, nullptr},
        {kCentral, "com/google/guava/guava/33.4.0-jre/guava-33.4.0-jre.jar", "guava.jar", "03fcc0a259f724c7de54a6a55ea7e26d3d5c0cac", 3080298,
         nullptr},
        {kCentral, "net/sf/kxml/kxml2/2.3.0/kxml2-2.3.0.jar", "kxml2.jar", "ccbc77a5fd907ef863c29f3596c6f54ffa4e9442", 43858, nullptr},
    };
}

QString replyError(QNetworkReply *r)
{
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return status >= 400 ? QObject::tr("HTTP %1 from %2").arg(status).arg(r->url().host()) : r->errorString();
}

QString marker()
{
    return LayoutlibSetup::root() + QStringLiteral("/complete");
}

} // namespace

QString LayoutlibSetup::version()
{
    return QLatin1String(kVersion);
}

QString LayoutlibSetup::root()
{
    return AppPaths::data(QStringLiteral("layoutlib/") + version());
}

bool LayoutlibSetup::installed()
{
    return QFileInfo::exists(marker());
}

qint64 LayoutlibSetup::downloadSize()
{
    qint64 n = 0;
    for (const Artifact &a : artifacts())
        n += a.size;
    return n;
}

QStringList LayoutlibSetup::classPath()
{
    const QString r = root() + QLatin1Char('/');
    return {r + QStringLiteral("layoutlib.jar"), r + QStringLiteral("layoutlib-api.jar"), r + QStringLiteral("sdk-common.jar"),
            r + QStringLiteral("guava.jar"), r + QStringLiteral("kxml2.jar")};
}

QString LayoutlibSetup::runtimeDir()
{
    return root() + QStringLiteral("/runtime");
}

QString LayoutlibSetup::resourcesDir()
{
    return root() + QStringLiteral("/resources/res");
}

QString LayoutlibSetup::animationToolingJar()
{
    return root() + QStringLiteral("/animation-tooling-internal.jar");
}

QStringList LayoutlibSetup::obsolete()
{
    QStringList out;
    const QDir dir(AppPaths::data(QStringLiteral("layoutlib")));
    for (const QString &v : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (v != version())
            out << dir.filePath(v);
    return out;
}

LayoutlibSetup::LayoutlibSetup(QObject *parent)
    : QObject(parent)
{
}

LayoutlibSetup::~LayoutlibSetup()
{
    m_cancelUnpack = true;
    if (m_reply)
        m_reply->abort();
    if (m_thread)
        m_thread->wait();
}

QString LayoutlibSetup::workDir() const
{
    return root() + QStringLiteral(".download");
}

void LayoutlibSetup::start()
{
    if (m_active)
        return;
    m_active = true;
    m_cancelUnpack = false;
    m_index = 0;
    m_doneBytes = 0;
    Platform::removeTree(workDir()); // leftovers of an interrupted download
    if (!QDir().mkpath(workDir())) {
        abort(tr("Could not create %1").arg(QDir::toNativeSeparators(workDir())));
        return;
    }
    const QStorageInfo disk(workDir());
    const qint64 need = downloadSize() * 3; // the downloads, the unpacked copies and slack
    if (disk.isValid() && disk.bytesAvailable() < need) {
        abort(tr("Not enough free disk space: about %1 are needed, %2 available.")
                  .arg(QLocale().formattedDataSize(need), QLocale().formattedDataSize(disk.bytesAvailable())));
        return;
    }
    next();
}

void LayoutlibSetup::cancel()
{
    if (m_active)
        abort(tr("Cancelled"));
}

void LayoutlibSetup::abort(const QString &error)
{
    m_active = false;
    m_cancelUnpack = true;
    if (m_reply)
        m_reply->abort();
    m_file.close();
    if (!m_thread) // an unpack still running removes the folder when it ends
        Platform::removeTree(workDir());
    emit progress(-1, 0);
    emit failed(error);
}

void LayoutlibSetup::next()
{
    const QList<Artifact> all = artifacts();
    if (m_index >= all.size()) {
        unpack();
        return;
    }
    const Artifact a = all.at(m_index);
    emit stageChanged(tr("Downloading %1 (%2 of %3)…").arg(QLatin1String(a.file)).arg(m_index + 1).arg(all.size()));
    m_file.setFileName(workDir() + QLatin1Char('/') + QLatin1String(a.file));
    if (!m_file.open(QIODevice::WriteOnly)) {
        abort(tr("Could not write %1: %2").arg(QDir::toNativeSeparators(m_file.fileName()), m_file.errorString()));
        return;
    }
    m_hash.reset();
    QNetworkRequest req(QUrl(QLatin1String(a.repo) + QLatin1String(a.path)));
    req.setTransferTimeout(kNetworkTimeoutMs);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QODE"));
    QNetworkReply *r = m_net.get(req);
    m_reply = r;
    const qint64 total = downloadSize();
    connect(r, &QNetworkReply::readyRead, this, [this, r] {
        if (!m_active || r->error() != QNetworkReply::NoError)
            return;
        const QByteArray chunk = r->readAll();
        m_hash.addData(chunk);
        if (m_file.write(chunk) != chunk.size())
            abort(tr("Could not write the download: %1").arg(m_file.errorString()));
    });
    connect(r, &QNetworkReply::downloadProgress, this, [this, total](qint64 done, qint64) {
        if (m_active)
            emit progress(m_doneBytes + done, total);
    });
    connect(r, &QNetworkReply::finished, this, [this, r, a] {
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
            abort(tr("Downloading %1 failed: %2").arg(QLatin1String(a.file), replyError(r)));
            return;
        }
        if (QString::fromLatin1(m_hash.result().toHex()) != QLatin1String(a.sha1)) {
            abort(tr("%1 did not download correctly (checksum mismatch). Try again.").arg(QLatin1String(a.file)));
            return;
        }
        m_doneBytes += a.size;
        ++m_index;
        next();
    });
}

void LayoutlibSetup::unpack()
{
    emit stageChanged(tr("Unpacking…"));
    emit progress(0, 0);
    struct Job {
        QString zip, dir;
    };
    QList<Job> jobs;
    for (const Artifact &a : artifacts())
        if (a.unpackTo)
            jobs << Job{workDir() + QLatin1Char('/') + QLatin1String(a.file), workDir() + QLatin1Char('/') + QLatin1String(a.unpackTo)};
    struct Result {
        bool ok = true;
        QString error;
    };
    auto result = std::make_shared<Result>();
    std::atomic_bool *cancel = &m_cancelUnpack;
    QThread *thread = QThread::create([result, jobs, cancel] {
        for (const Job &j : jobs) {
            QDir().mkpath(j.dir);
            if (!ZipExtract::extract(j.zip, j.dir, &result->error, [cancel](qint64, qint64) { return !cancel->load(); })) {
                result->ok = false;
                return;
            }
            QFile::remove(j.zip);
        }
    });
    m_thread = thread;
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, result] {
        if (!m_active) {
            Platform::removeTree(workDir());
            return;
        }
        if (!result->ok) {
            abort(tr("Unpacking failed: %1").arg(result->error));
            return;
        }
        // The download folder becomes the version folder; the marker says it is complete.
        Platform::removeTree(root());
        if (!QDir().rename(workDir(), root())) {
            abort(tr("Could not move the files to %1").arg(QDir::toNativeSeparators(root())));
            return;
        }
        QSaveFile done(marker());
        if (done.open(QIODevice::WriteOnly)) {
            done.write(QByteArray("layoutlib ") + kVersion + '\n');
            done.commit();
        }
        for (const QString &old : obsolete())
            Platform::removeTree(old);
        m_active = false;
        emit progress(-1, 0);
        emit finished();
    });
    thread->start();
}
