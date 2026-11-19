#pragma once

#include "app/NetworkManager.h"
#include <QCryptographicHash>
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QThread> // full type for the QPointer member (Qt 6.4)

#include <atomic>

class QNetworkReply;

// Sets up an Android SDK where there is none, the way Android Studio's first start does, minus the IDE: reads Google's
// SDK repository manifest (dl.google.com/android/repository/repository2-3.xml) -> downloads the Command-line Tools
// archive for this OS ("cmdline-tools;latest") -> checks its SHA-1 against the manifest -> unpacks it (ZipExtract, on a
// worker thread) into <sdk>/cmdline-tools/latest. Everything else (platform-tools, a platform, build-tools) is then
// installed by sdkmanager in the terminal, where the user reads and accepts the licences. Asynchronous; writes only
// below the SDK folder, and records what it created for Help > QODE's Files (QodeFiles).
class AndroidSdkInstaller : public QObject
{
    Q_OBJECT
public:
    // Platform::androidSdkDefaultDir (portable QODE: <data>/android-sdk).
    static QString defaultRoot();
    // What QODE created that is still there, from <data>/downloaded-android-sdk.txt: the whole SDK folder when QODE made
    // it, else only the cmdline-tools/latest folder it added to an SDK that was already there.
    static QStringList downloaded();
    static QString recordFile();

    explicit AndroidSdkInstaller(QObject *parent = nullptr);
    ~AndroidSdkInstaller() override;

    void start(const QString &sdkRoot = defaultRoot());
    void cancel();
    bool isRunning() const { return m_active; }

    // From the manifest, once finished: the newest stable platform ("platforms;android-37.0") and build-tools
    // ("build-tools;37.0.0"), for the first sdkmanager run. Empty when the manifest had none.
    QString latestPlatform() const { return m_latestPlatform; }
    QString latestBuildTools() const { return m_latestBuildTools; }

signals:
    void stageChanged(const QString &text);
    void progress(qint64 done, qint64 total); // total 0 = busy, -1 = nothing in progress
    void finished(const QString &sdkRoot);
    void failed(const QString &error);

private:
    QNetworkReply *get(const QUrl &url);
    void readManifest();
    void download();
    void extract();
    void finalize();
    void abort(const QString &error);
    QString workDir() const;

    NetworkManager m_net;
    QPointer<QNetworkReply> m_reply;
    QPointer<QThread> m_thread;
    QFile m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha1};
    QString m_root, m_url, m_name, m_expectedHash, m_latestPlatform, m_latestBuildTools;
    qint64 m_size = 0;
    bool m_active = false;
    bool m_createdRoot = false;
    std::atomic_bool m_cancelUnpack{false};
};
