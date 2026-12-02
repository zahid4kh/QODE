#pragma once

#include "app/NetworkManager.h"

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QThread> // full type for the QPointer member (Qt 6.4)

#include <atomic>

class QNetworkReply;

// What the Compose Preview panel renders with, downloaded once on the user's click into QODE's data folder
// (<data>/layoutlib/<version>): layoutlib (the Android framework built for the desktop JVM, Apache 2.0), its native
// runtime for this OS with fonts and ICU data, the framework's resources, and the small libraries the renderer needs
// (layoutlib-api, sdk-common, Guava, kxml2, Compose's animation-tooling-internal). Every file is pinned to a version and
// checked against its SHA-1; the two archives are unpacked on a worker thread. About 180 MB to download, 340 MB on
// disk. Android Studio bundles the same files.
class LayoutlibSetup : public QObject
{
    Q_OBJECT
public:
    static QString version();            // "17.0.4"
    static QString root();               // <data>/layoutlib/<version>
    static bool installed();             // complete (the marker file written last)
    static qint64 downloadSize();        // bytes, for the question before downloading
    static QStringList classPath();      // the jars the renderer runs with (layoutlib first)
    static QString runtimeDir();         // build.prop, data/fonts, data/<os>/lib64 …
    static QString resourcesDir();       // the framework's res/ folder
    static QString animationToolingJar(); // goes on the module's side of the class path (ui-tooling links to it)
    // Older versions left by an earlier QODE (removed after a new one is complete).
    static QStringList obsolete();

    explicit LayoutlibSetup(QObject *parent = nullptr);
    ~LayoutlibSetup() override;

    void start();
    void cancel();
    bool isRunning() const { return m_active; }

signals:
    void stageChanged(const QString &text);
    void progress(qint64 done, qint64 total); // over the whole download; total 0 = busy, -1 = nothing in progress
    void finished();
    void failed(const QString &error);

private:
    void next();
    void unpack();
    void abort(const QString &error);
    QString workDir() const;

    NetworkManager m_net;
    QPointer<QNetworkReply> m_reply;
    QPointer<QThread> m_thread;
    QFile m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha1};
    int m_index = 0;
    qint64 m_doneBytes = 0;
    bool m_active = false;
    std::atomic_bool m_cancelUnpack{false};
};
