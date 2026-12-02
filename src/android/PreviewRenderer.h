#pragma once

#include "android/ComposePreview.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QRect>
#include <QSize>
#include <QStringList>

class QProcess;
class QTimer;

// Draws Compose previews (Qt Core). A helper process of QODE's own (resources/compose-preview/QodePreview.java,
// compiled with a JDK 21's javac into the cache folder the first time) runs layoutlib, which inflates ui-tooling's
// ComposeViewAdapter with the preview function's name: the module's compiled code runs on the desktop JVM against the
// Android framework, the frame is written to a PNG. The process stays up between renders (the libraries stay loaded:
// about 200 ms a render once warm) and quits after a few idle minutes.
//
// The module's classes, libraries and resource folders come from QODE's Gradle init script (qodePreviewInfo, see
// MainWindow's Compose preview half) as a JSON object, given with setProject().
class PreviewRenderer : public QObject
{
    Q_OBJECT
public:
    struct Request {
        QString key;          // the caller's name for this rendering (a later request with the same key replaces a queued one)
        QString composable;   // <pkg>.<FileKt>.<function>
        QString provider;     // a @PreviewParameter provider class, "" without one
        int providerIndex = 0;
        ComposePreview::Config config;
        QString out;          // the PNG to write
    };
    struct View { // a composable's box in the image, from ui-tooling's source information
        QRect rect;
        QString file;
        int line = 0, depth = 0;
    };
    struct Frame {
        QString cls, method, file;
        int line = 0;
    };
    struct Error {
        QString message;
        QList<Frame> frames;
    };
    struct Result {
        QString key;
        bool ok = false;
        QString image;        // the PNG, "" when nothing was drawn
        QSize size;
        QList<View> views;
        QList<Error> errors;
        int count = 1;        // values of the provider
        int ms = 0;
    };

    explicit PreviewRenderer(QObject *parent = nullptr);
    ~PreviewRenderer() override;

    // A JDK 21 or newer (layoutlib's classes are Java 21) with javac; "" when none is installed.
    static QString findJdk();

    // The module to render from; sent before the next render when it changed.
    void setProject(const QJsonObject &project);
    void render(const Request &request);
    void cancelQueued();
    void stop();
    bool isBusy() const;

signals:
    void rendered(const PreviewRenderer::Result &result);
    // The helper could not start (no JDK, javac failed, layoutlib missing or broken): no render happens until the next
    // request.
    void failed(const QString &message);
    void stateChanged(const QString &text); // "Starting the renderer…", "" when idle

private:
    void ensureStarted();
    void compileHelper();
    void launch();
    void send(const QJsonObject &o);
    void sendNext();
    void onLine(const QByteArray &line);
    void failAll(const QString &message);
    QString helperDir() const;

    QProcess *m_proc = nullptr;
    QProcess *m_javac = nullptr;
    QTimer *m_idle, *m_watchdog;
    QString m_jdk;
    QJsonObject m_project;
    bool m_projectSent = false, m_ready = false;
    QList<Request> m_queue;
    Request m_current;
    bool m_busy = false;
    QByteArray m_stdout;
    QStringList m_stderr; // the last lines, for a crash report
};
