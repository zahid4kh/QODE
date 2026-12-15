// MainWindow's side of the chat's Android tools (group "android", AgentToolsAndroid.cpp): the app and its devices,
// choosing a device or variant (starting an emulator), Run / Stop / Restart and the run's state, the build check and
// Android lint, the device log and a screenshot. Each action answers at once; AgentTools polls the state actions while
// it waits. Answers are short: relative paths, one line per problem or log entry.
#include "MainWindow.h"

#include "android/AppLaunch.h"
#include "android/AndroidBar.h"
#include "android/AndroidCheck.h"
#include "android/AndroidDevices.h"
#include "android/AndroidEmulators.h"
#include "android/AndroidProject.h"
#include "android/AndroidRunner.h"
#include "android/LogcatPanel.h"
#include "debug/DebugSession.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"
#include "tasks/TasksPanel.h"
#include "terminal/ProblemScanner.h"

#include <QBuffer>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>

namespace {

QJsonObject failure(const QString &message)
{
    return QJsonObject{{"error", message}};
}

// "Pixel_9", "Pixel 9", "pixel 9" are one name.
bool sameName(QString a, QString b)
{
    return a.replace(QLatin1Char('_'), QLatin1Char(' ')).compare(b.replace(QLatin1Char('_'), QLatin1Char(' ')), Qt::CaseInsensitive) == 0;
}

const int kMaxProblems = 25;

// Runs adb and waits (the chat's tool thread waits on the answer anyway); stdout, and stderr in *err.
QByteArray adbOutput(const QString &adb, const QStringList &args, int timeoutMs, QByteArray *err = nullptr)
{
    QProcess p;
    Platform::setCommand(&p, adb, args);
    QEventLoop loop;
    QObject::connect(&p, &QProcess::finished, &loop, &QEventLoop::quit);
    QObject::connect(&p, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    p.start();
    loop.exec();
    if (p.state() != QProcess::NotRunning)
        Platform::killTree(&p);
    if (err)
        *err = p.readAllStandardError();
    return p.readAllStandardOutput();
}

// A screenshot for the model: about 1000 pixels on the long side (the text of an app stays readable, the picture costs a
// few hundred tokens). Null when `png` is not a picture.
QImage modelPicture(const QByteArray &png, QSize *full = nullptr)
{
    QImage image;
    image.loadFromData(png, "PNG");
    if (full)
        *full = image.size();
    if (!image.isNull() && qMax(image.width(), image.height()) > 1000)
        image = image.scaled(1000, 1000, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

QByteArray pngBytes(const QImage &image)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png;
}

} // namespace

QJsonObject MainWindow::ideAndroid(const QString &action, const QJsonObject &args)
{
    if (!m_projects->hasProject() || !androidAvailable())
        return failure(QStringLiteral("this project has no Android app module"));
    // One line per problem, errors first, at most kMaxProblems.
    auto problemLines = [this](QList<BuildProblem> list, QJsonObject *o) {
        std::stable_sort(list.begin(), list.end(), [](const BuildProblem &a, const BuildProblem &b) { return a.error && !b.error; });
        QStringList lines;
        for (const BuildProblem &b : std::as_const(list)) {
            if (lines.size() == kMaxProblems)
                break;
            QString where = b.path.isEmpty() ? QString() : ideRelative(b.path);
            if (b.line > 0)
                where += QStringLiteral(":%1").arg(b.line);
            lines << QStringLiteral("%1%2%3%4").arg(where.isEmpty() ? QString() : where + QStringLiteral(": "), b.error ? QString() : QStringLiteral("warning: "),
                                                    b.code.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(b.code), b.message.simplified());
        }
        if (!lines.isEmpty())
            o->insert("problems", lines.join(QLatin1Char('\n')));
        if (list.size() > lines.size())
            o->insert("more", QStringLiteral("%1 more; get_problems lists all").arg(list.size() - lines.size()));
    };

    if (action == QLatin1String("android_resources"))
        return ideAndroidResources(args);
    if (action == QLatin1String("android_status"))
        return ideAndroidStatus();
    if (action == QLatin1String("android_select"))
        return ideAndroidSelect(args.value("device").toString(), args.value("variant").toString());
    if (action == QLatin1String("android_run_state"))
        return ideAndroidRunState(args);
    if (action == QLatin1String("android_screenshot"))
        return ideAndroidScreenshot(args.value("show").toBool());
    if (action == QLatin1String("android_screen"))
        return ideAndroidScreen();
    if (action == QLatin1String("android_launch"))
        return ideAndroidLaunch(args);

    if (action == QLatin1String("android_run")) {
        const QString what = args.value("action").toString();
        if (what == QLatin1String("run") && m_debug->isActive() && m_androidSession)
            return failure(tr("the app is being debugged: stop the debug session first"));
        m_androidAgent.run = QStringLiteral("waiting");
        m_androidAgent.error.clear();
        m_androidAgent.logSeq = -1;
        auto failed = [this](const QString &why) {
            m_androidAgent.run = QStringLiteral("error");
            m_androidAgent.error = why;
        };
        if (what == QLatin1String("stop")) {
            if (m_androidRunner->isRunning())
                m_androidRunner->stop();
            withAndroidTarget(true, [this, failed](const AndroidTarget &t) {
                AndroidDevices::run(this, t.adb, {QStringLiteral("-s"), t.serial, QStringLiteral("shell"), QStringLiteral("am"), QStringLiteral("force-stop"), t.appId},
                                    [this, failed](int code, const QString &out) {
                                        code == 0 ? void(m_androidAgent.run = QStringLiteral("stopped")) : failed(out);
                                        pollAndroidApp();
                                    });
            }, {}, failed);
        } else if (what == QLatin1String("restart")) {
            withAndroidTarget(true, [this, failed](const AndroidTarget &t) {
                if (t.activity.isEmpty())
                    return failed(tr("no launcher activity in the manifest: nothing to start"));
                m_androidAgent.logSeq = logcatPanel()->logcat()->lastSeq();
                AndroidDevices::run(this, t.adb,
                                    {QStringLiteral("-s"), t.serial, QStringLiteral("shell"), QStringLiteral("am"), QStringLiteral("start"), QStringLiteral("-S"),
                                     QStringLiteral("-n"), t.appId + QLatin1Char('/') + t.activity},
                                    [this, failed](int code, const QString &out) {
                                        if (code != 0 || out.contains(QLatin1String("Error")))
                                            failed(tr("could not start it (installed? android_run builds and installs): %1").arg(out.section(QLatin1Char('\n'), -1).trimmed()));
                                        else
                                            m_androidAgent.run = QStringLiteral("restarted");
                                        pollAndroidApp();
                                    });
            }, {}, failed);
        } else {
            withAndroidTarget(true, [this](const AndroidTarget &t) {
                startAndroidRunner(t, m_androidBar->isLive(), false);
                m_androidAgent.run = QStringLiteral("building");
            }, {}, failed);
        }
        return {};
    }

    if (action == QLatin1String("android_check")) {
        const bool lint = args.value("lint").toBool();
        if (lint) {
            if (androidLintRunning())
                return {}; // already running: wait for it
            // Live reload waiting for a change is no build: lint may run beside it.
            const bool liveIdle = m_androidRunner->isLive() && m_androidRunner->state() == AndroidRunner::State::Watching;
            if (androidBuildBusy() && !liveIdle)
                return QJsonObject{{"busy", true}};
            runAndroidLint();
            return androidLintRunning() ? QJsonObject() : failure(tr("Android lint could not be started"));
        }
        // Live reload builds after each change anyway: its build is the check (a second Gradle build would wait for it).
        if (m_androidRunner->isLive()) {
            m_androidAgent.checkAsked = QDateTime::currentMSecsSinceEpoch();
            return {};
        }
        if (androidBuildBusy())
            return QJsonObject{{"busy", true}};
        const QString root = m_projects->root();
        const AndroidProject p = AndroidProject::detect(root);
        const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
        if (!m && !p.modules().isEmpty())
            m = &p.modules().first();
        const QString variant = m ? m->variantLike(p.pickVariant(SettingsManager::instance().androidVariant())) : QString();
        if (variant.isEmpty())
            return failure(tr("no Android module with a build variant found"));
        m_androidAgent.checkAsked = 0;
        m_androidAgent.checkReason.clear();
        m_androidCheckTimer->stop();
        applyAndroidEnvironment(root);
        m_androidCheck->check(root, m->path, variant, m->isApp());
        return {};
    }

    if (action == QLatin1String("android_check_state")) {
        QJsonObject o;
        if (args.value("lint").toBool()) {
            if (androidLintRunning())
                return QJsonObject{{"running", true}};
            const QList<BuildProblem> found = androidLintProblems();
            const int errors = int(std::count_if(found.cbegin(), found.cend(), [](const BuildProblem &b) { return b.error; }));
            problemLines(found, &o);
            o.insert("summary", found.isEmpty() ? tr("lint found nothing") : tr("lint: %1 errors, %2 warnings").arg(errors).arg(found.size() - errors));
            return o;
        }
        if (m_androidAgent.checkAsked > 0) { // the live build's result
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const AndroidRunner::State st = m_androidRunner->state();
            const bool building = st == AndroidRunner::State::Building || st == AndroidRunner::State::Installing;
            // Gradle notices a change after a moment: until a build began after the question, wait (at most 4 s).
            const bool notYet = m_androidAgent.buildStarted < m_androidAgent.checkAsked && now - m_androidAgent.checkAsked < 4000;
            if (m_androidRunner->isLive() && (building || notYet))
                return QJsonObject{{"running", true}};
            QList<BuildProblem> found;
            for (const auto &[from, b] : m_tasks->problemsBySource())
                if (from == m_androidRunner && b.error)
                    found << b;
            problemLines(found, &o);
            o.insert("summary", found.isEmpty() ? (m_androidAgent.run == QLatin1String("failed") ? tr("live reload's build failed") : tr("it compiles (live reload's build)"))
                                                : tr("%1 errors (live reload's build)").arg(found.size()));
            if (found.isEmpty() && m_androidAgent.run == QLatin1String("failed"))
                o.insert("output", m_androidAgent.tail.mid(qMax(0, int(m_androidAgent.tail.size()) - 20)).join(QLatin1Char('\n')));
            return o;
        }
        if (m_androidCheck->isRunning())
            return QJsonObject{{"running", true}};
        if (!m_androidAgent.checkReason.isEmpty())
            return failure(tr("Gradle could not compile: %1").arg(m_androidAgent.checkReason));
        const QList<BuildProblem> &found = m_androidCheck->problems();
        problemLines(found, &o);
        o.insert("summary", found.isEmpty() ? tr("it compiles") : tr("%1 errors").arg(found.size()));
        return o;
    }

    if (action == QLatin1String("logcat")) {
        if (androidDeviceSerial().isEmpty())
            return failure(tr("no device in use: the log follows the Android bar's device (android_status lists them)"));
        LogcatView *view = logcatPanel()->logcat();
        pollAndroidApp(); // the app's current pid
        QString err;
        const QStringList lines = view->recent(args.value("query").toString(), qBound(1, args.value("lines").toInt(60), 300), 0, &err);
        if (!err.isEmpty())
            return failure(tr("query: %1").arg(err));
        if (lines.isEmpty())
            return QJsonObject{{"summary", tr("no matching lines")},
                               {"note", m_androidBar->appRunning() ? tr("the app runs; nothing matched") : tr("the app is not running")}};
        return QJsonObject{{"log", lines.join(QLatin1Char('\n'))}, {"summary", tr("%n line(s)", nullptr, int(lines.size()))}};
    }
    return failure(QStringLiteral("unknown Android action '%1'").arg(action));
}

QJsonObject MainWindow::ideAndroidStatus() const
{
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m)
        return failure(QStringLiteral("no Android app module"));
    const QString variant = m->variantLike(p.pickVariant(SettingsManager::instance().androidVariant()));
    QJsonObject o{{"module", m->path}, {"variant", variant}, {"app_id", m->applicationIdOf(variant)}, {"live_reload", m_androidBar->isLive()}};
    if (p.variants().size() > 1)
        o.insert("variants", p.variants().join(QStringLiteral(", ")));
    if (const AndroidProject::Activity *a = m->manifest.launcher())
        o.insert("activity", a->name);
    else
        o.insert("activity", QStringLiteral("none (Run only installs)"));
    // What android_launch can start: the exported activities with the links their filters take, and the navigation's
    // deep-link patterns.
    QStringList launchable;
    const QString appId = m->applicationIdOf(variant);
    for (const AndroidProject::Activity &a : m->manifest.activities) {
        if (!a.isExported() || !a.enabled || launchable.size() >= 15)
            continue;
        const QStringList uris = AppLaunch::exampleUris(a, appId, 3);
        launchable << AppLaunch::shortName(a.name, m->effectiveNamespace()) + (a.launcher ? QStringLiteral(" (launcher)") : QString())
                          + (uris.isEmpty() ? QString() : QStringLiteral(" · links: ") + uris.join(QStringLiteral(", ")));
    }
    if (!launchable.isEmpty())
        o.insert("activities", launchable.join(QLatin1Char('\n')));
    const QStringList nav = AppLaunch::navDeepLinks(*m, appId).mid(0, 10);
    if (!nav.isEmpty())
        o.insert("deep_links", nav.join(QStringLiteral(", ")));
    const QString inUse = androidDeviceSerial();
    QStringList devices, running;
    for (const AndroidDevices::Device &d : m_androidDevices->devices()) {
        const QString state = d.booting ? QStringLiteral("booting") : d.online() ? QStringLiteral("ready") : d.state;
        devices << QStringLiteral("%1 · %2 · %3%4").arg(d.serial, d.label(), state, d.serial == inUse ? QStringLiteral(" · in use") : QString());
        if (!d.avd.isEmpty())
            running << d.avd;
    }
    o.insert("devices", devices.isEmpty() ? QStringLiteral("none connected") : devices.join(QLatin1Char('\n')));
    QStringList avds;
    for (const QString &avd : m_androidEmulators->avds())
        if (!running.contains(avd))
            avds << avd;
    if (!avds.isEmpty())
        o.insert("emulators", avds.join(QStringLiteral(", ")));
    else if (running.isEmpty() && m_androidEmulators->listed() && m_androidEmulators->avds().isEmpty())
        o.insert("emulators", QStringLiteral("none exist: ask the user to create one (Android bar's device menu > Emulators > New Emulator…)"));
    o.insert("app_running", m_androidBar->appRunning());
    QString run;
    switch (m_androidRunner->state()) {
    case AndroidRunner::State::Building: run = QStringLiteral("building"); break;
    case AndroidRunner::State::Installing: run = QStringLiteral("installing"); break;
    case AndroidRunner::State::Watching: run = QStringLiteral("live reload watching"); break;
    case AndroidRunner::State::Idle: run = m_androidAgent.run.isEmpty() ? QStringLiteral("idle") : QStringLiteral("idle (last: %1)").arg(m_androidAgent.run); break;
    }
    o.insert("run", run);
    o.insert("summary", QStringLiteral("%1 (%2) · %3").arg(m->applicationIdOf(variant), variant, inUse.isEmpty() ? QStringLiteral("no device") : inUse));
    return o;
}

// The device `device` (serial, AVD or model name) as the one in use; an emulator that is not running is started:
// {"starting": true} until Android has started on it (ask again). `variant`: the bar's variant.
QJsonObject MainWindow::ideAndroidSelect(const QString &device, const QString &variant)
{
    if (!variant.isEmpty()) {
        const AndroidProject p = AndroidProject::detect(m_projects->root());
        if (!p.variants().contains(variant))
            return failure(tr("no variant %1; there are: %2").arg(variant, p.variants().join(QStringLiteral(", "))));
        if (variant != SettingsManager::instance().androidVariant())
            setAndroidVariant(variant);
    }
    if (device.isEmpty())
        return {};
    m_androidDevices->refresh(); // QODE may be in the background, where the list is not kept up to date
    for (const AndroidDevices::Device &d : m_androidDevices->devices()) {
        if (d.serial != device && !sameName(d.avd, device) && !sameName(d.label(), device) && !sameName(d.model, device))
            continue;
        if (d.booting || (d.emulator && d.state == QLatin1String("offline")))
            return QJsonObject{{"starting", true}};
        if (!d.online())
            return failure(d.state == QLatin1String("unauthorized") ? tr("%1: USB debugging is not allowed yet; the user must accept the prompt on the device").arg(d.label())
                           : d.state == QLatin1String("no permissions")
                               ? tr("%1 is not ready (%2). %3").arg(d.label(), d.detail, Platform::androidNoPermissionsHint()).trimmed()
                               : tr("%1 is not ready (%2)").arg(d.label(), d.detail));
        m_androidPendingAvd.clear();
        SettingsManager::instance().setAndroidDevice(d.serial);
        m_androidBar->setDevice(d.serial);
        updateAndroidLogcat();
        return QJsonObject{{"serial", d.serial}};
    }
    for (const QString &avd : m_androidEmulators->avds()) {
        if (!sameName(avd, device))
            continue;
        if (m_androidAgent.emulatorFailed.startsWith(avd + QLatin1Char('\n')))
            return failure(tr("the %1 emulator did not start: %2").arg(avd, std::exchange(m_androidAgent.emulatorFailed, QString()).section(QLatin1Char('\n'), 1)));
        if (!m_androidEmulators->isStarting(avd)) {
            m_androidAgent.emulatorFailed.clear();
            startAndroidEmulator(avd);
            if (!m_androidEmulators->isStarting(avd) && !m_androidAgent.emulatorFailed.isEmpty())
                return failure(tr("the %1 emulator did not start: %2").arg(avd, std::exchange(m_androidAgent.emulatorFailed, QString()).section(QLatin1Char('\n'), 1)));
        }
        return QJsonObject{{"starting", true}};
    }
    QStringList known;
    for (const AndroidDevices::Device &d : m_androidDevices->devices())
        known << d.serial;
    known << m_androidEmulators->avds();
    return failure(tr("no device or emulator named %1; known: %2").arg(device, known.isEmpty() ? tr("none") : known.join(QStringLiteral(", "))));
}

QJsonObject MainWindow::ideAndroidRunState(const QJsonObject &args) const
{
    const LogcatView *view = m_logcatPanel ? m_logcatPanel->logcat() : nullptr;
    if (args.value("crashed").toBool())
        return QJsonObject{{"crashed", view && m_androidAgent.logSeq >= 0 && view->crashedAfter(m_androidAgent.logSeq)}};
    const QString state = m_androidAgent.run;
    if (state == QLatin1String("error"))
        return failure(m_androidAgent.error);
    QJsonObject o{{"state", state}};
    const AndroidRunner::Options &opt = m_androidRunner->options();
    if (state == QLatin1String("failed")) {
        QStringList lines;
        int count = 0;
        for (const auto &[from, b] : m_tasks->problemsBySource()) {
            if (from != m_androidRunner || !b.error)
                continue;
            if (++count <= kMaxProblems)
                lines << QStringLiteral("%1:%2: %3").arg(ideRelative(b.path)).arg(b.line).arg(b.message.simplified());
        }
        if (!lines.isEmpty())
            o.insert("problems", lines.join(QLatin1Char('\n')));
        else // not a compile error (Gradle, adb install): Gradle's last words
            o.insert("output", m_androidAgent.tail.mid(qMax(0, int(m_androidAgent.tail.size()) - 20)).join(QLatin1Char('\n')));
        o.insert("summary", count > 0 ? tr("build failed: %1 errors").arg(count) : tr("build failed"));
        return o;
    }
    if (state == QLatin1String("started") || state == QLatin1String("restarted") || state == QLatin1String("installed")) {
        o.insert("app_id", opt.component.section(QLatin1Char('/'), 0, 0));
        if (m_androidRunner->isLive())
            o.insert("live_reload", tr("on: saved changes rebuild and restart the app"));
        bool crashed = false;
        if (args.value("log").toBool() && view && m_androidAgent.logSeq >= 0) {
            crashed = view->crashedAfter(m_androidAgent.logSeq);
            // The crash on its own (first 20 lines + every "Caused by"): the warnings before it can fill the log's 20.
            if (crashed) {
                const QStringList trace = view->recent(QStringLiteral("is:crash"), 1, m_androidAgent.logSeq, nullptr);
                if (!trace.isEmpty())
                    o.insert("crash", trace.first());
            }
            QStringList lines = view->recent(QStringLiteral("level:W"), 20, m_androidAgent.logSeq, nullptr);
            if (o.contains("crash"))
                lines.removeAll(o.value("crash").toString());
            if (!lines.isEmpty())
                o.insert("log", lines.join(QLatin1Char('\n')));
        }
        o.insert("crashed", crashed);
        o.insert("summary", crashed ? tr("started, then crashed") : state == QLatin1String("installed") ? tr("installed (no launcher activity)") : tr("%1 %2").arg(state, opt.component.section(QLatin1Char('/'), 0, 0)));
        return o;
    }
    o.insert("summary", state);
    return o;
}

QJsonObject MainWindow::ideAndroidScreenshot(bool show)
{
    const QString serial = androidDeviceSerial();
    if (serial.isEmpty())
        return failure(tr("no device in use (android_status lists them)"));
    QByteArray err;
    const QByteArray data = AndroidDevices::screenshotPng(
        adbOutput(m_androidDevices->adb(), {QStringLiteral("-s"), serial, QStringLiteral("exec-out"), QStringLiteral("screencap"), QStringLiteral("-p")}, 20000, &err));
    QSize full;
    const QImage image = modelPicture(data, &full);
    if (image.isNull())
        return failure(tr("adb gave no picture: %1").arg(Platform::decodeOutput(err).trimmed()));
    // Shown to the user too: the full picture in the media panel, kept with the device menu's screenshots.
    QString shown;
    if (show) {
        const QString file = androidScreenshotFile(serial);
        QFile f(file);
        if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size()) {
            f.close();
            pruneAndroidScreenshots();
            showMedia(file);
            shown = QStringLiteral("in QODE's media panel");
        } else {
            shown = tr("no: could not write %1").arg(file);
        }
    }
    const QByteArray png = pngBytes(image);
    QJsonObject r{{"device", serial},
                  {"picture", QStringLiteral("%1x%2 (screen %3x%4)").arg(image.width()).arg(image.height()).arg(full.width()).arg(full.height())},
                  {"image", QJsonObject{{"mimeType", "image/png"}, {"data", QString::fromLatin1(png.toBase64())}}},
                  {"summary", tr("screenshot of %1").arg(serial)}};
    if (show)
        r.insert("shown", shown);
    return r;
}

QJsonObject MainWindow::ideAndroidScreen()
{
    const QString serial = androidDeviceSerial();
    if (serial.isEmpty())
        return failure(tr("no device in use (android_status lists them)"));
    // One shell for both: the resumed activity and the focused window (a crash or ANR dialog is a window, not an activity).
    const QString out = Platform::decodeOutput(adbOutput(
        m_androidDevices->adb(),
        {QStringLiteral("-s"), serial, QStringLiteral("shell"),
         QStringLiteral("dumpsys activity activities | grep -E 'ResumedActivity'; dumpsys window | grep -E 'mCurrentFocus='")},
        10000));
    const AndroidDevices::Screen screen = AndroidDevices::parseScreen(out);
    QJsonObject o;
    if (!screen.activity.isEmpty())
        o.insert("resumed_activity", screen.activity);
    if (!screen.window.isEmpty())
        o.insert("focused_window", screen.window);
    return o;
}

void MainWindow::captureAndroidCrashScreen(qint64 seq)
{
    const QString serial = androidDeviceSerial();
    if (serial.isEmpty() || !m_androidDevices)
        return;
    m_androidCrashScreen = AndroidCrashScreen{seq, {}, {}, {}};
    const QString adb = m_androidDevices->adb();
    // Both at once, right away: a crash dialog or the launcher is on screen now, the user may click Fix much later.
    AndroidDevices::run(this, adb,
                        {QStringLiteral("-s"), serial, QStringLiteral("shell"),
                         QStringLiteral("dumpsys activity activities | grep -E 'ResumedActivity'; dumpsys window | grep -E 'mCurrentFocus='")},
                        [this, seq](int code, const QString &out) {
                            if (code != 0 || m_androidCrashScreen.seq != seq)
                                return;
                            const AndroidDevices::Screen screen = AndroidDevices::parseScreen(out);
                            m_androidCrashScreen.activity = screen.activity;
                            m_androidCrashScreen.window = screen.window;
                        },
                        10000);
    auto *p = new QProcess(this);
    Platform::setCommand(p, adb, {QStringLiteral("-s"), serial, QStringLiteral("exec-out"), QStringLiteral("screencap"), QStringLiteral("-p")});
    connect(p, &QProcess::finished, this, [this, p, seq] {
        const QImage image = modelPicture(AndroidDevices::screenshotPng(p->readAllStandardOutput()));
        if (!image.isNull() && m_androidCrashScreen.seq == seq)
            m_androidCrashScreen.png = pngBytes(image);
        p->deleteLater();
    });
    connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            p->deleteLater();
    });
    QTimer::singleShot(20000, p, [p] {
        if (p->state() != QProcess::NotRunning)
            Platform::killTree(p);
    });
    p->start();
}
