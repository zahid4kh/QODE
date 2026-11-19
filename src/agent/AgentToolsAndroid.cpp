// The "android" tool group (only in projects with an Android app module): the app's state and devices, Run / Stop /
// Restart on a device, the build check and Android lint, the device log and a screenshot of the device. Window side:
// MainWindowIdeAndroid.cpp. Answers are kept short: errors and the app's own log lines, not Gradle's output.
#include "AgentToolHelpers.h"

namespace agent {

namespace {
const QStringList kRunActions{"run", "stop", "restart"};
const QStringList kTerminal{"failed", "started", "installed", "stopped", "restarted"};
} // namespace

ToolResult AgentTools::androidTool(const QString &action, const QJsonObject &a)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    auto ide = [this](const QString &what, const QJsonObject &args = {}) { return m_hooks.ide(what, args); };
    // The summary stays in the answer: for a check or a run it is the result ("it compiles", "build failed: 2 errors").
    auto answer = [](const QJsonObject &r) {
        if (r.contains("error"))
            return fail(r.value("error").toString());
        return success(r, r.value("summary").toString());
    };

    if (action == QLatin1String("android_run")) {
        const QString what = str(a, "action").isEmpty() ? QStringLiteral("run") : str(a, "action");
        if (!kRunActions.contains(what))
            return fail(QStringLiteral("action is one of: run, stop, restart"));
        if (!str(a, "device").isEmpty() || !str(a, "variant").isEmpty()) {
            QJsonObject r = ide(QStringLiteral("android_select"), QJsonObject{{"device", str(a, "device")}, {"variant", str(a, "variant")}});
            if (r.contains("error"))
                return fail(r.value("error").toString());
            if (r.value("starting").toBool()) { // an emulator: wait until Android has started on it
                const bool up = waitUntil([&] {
                    r = ide(QStringLiteral("android_select"), QJsonObject{{"device", str(a, "device")}});
                    return r.contains("error") || !r.value("starting").toBool();
                }, 240000, m_cancelled, 1000);
                if (r.contains("error"))
                    return fail(r.value("error").toString());
                if (!up)
                    return fail(m_cancelled ? QStringLiteral("stopped waiting for the emulator") : QStringLiteral("the emulator did not start within 4 minutes"));
            }
        }
        flushEdits();
        QJsonObject r = ide(QStringLiteral("android_run"), QJsonObject{{"action", what}});
        if (r.contains("error"))
            return fail(r.value("error").toString());
        const int seconds = qBound(10, a.value("wait_seconds").toInt(600), 1800);
        const bool done = waitUntil([&] {
            r = ide(QStringLiteral("android_run_state"));
            return r.contains("error") || kTerminal.contains(r.value("state").toString());
        }, seconds * 1000, m_cancelled, 500);
        if (!done) {
            r.insert("note", m_cancelled ? QStringLiteral("stopped waiting; the build goes on (android_status shows it)")
                                         : QStringLiteral("not done after %1 s; android_status shows how it goes").arg(seconds));
            return answer(r);
        }
        const QString state = r.value("state").toString();
        if (state == QLatin1String("failed")) { // a failure, so the model does not tell the user the app runs
            r.insert("error", QStringLiteral("build failed: the app was not installed or started"));
            ToolResult out = success(r, r.value("summary").toString());
            out.ok = false;
            return out;
        }
        // Started: the first seconds of the app's own log show a crash at start-up.
        if (state == QLatin1String("started") || state == QLatin1String("restarted")) {
            if (waitUntil([&] { return ide(QStringLiteral("android_run_state"), QJsonObject{{"crashed", true}}).value("crashed").toBool(); },
                          3000, m_cancelled))
                waitUntil([] { return false; }, 800, m_cancelled); // the rest of the stack trace
            r = ide(QStringLiteral("android_run_state"), QJsonObject{{"log", true}});
        }
        return answer(r);
    }

    if (action == QLatin1String("android_check")) {
        const bool lint = a.value("lint").toBool();
        flushEdits();
        // A build of the user's (Run, live reload, Gradle in the terminal) first: two Gradle builds of one project wait
        // for each other anyway.
        QJsonObject r;
        const bool free = waitUntil([&] {
            r = ide(QStringLiteral("android_check"), QJsonObject{{"lint", lint}});
            return !r.value("busy").toBool();
        }, 300000, m_cancelled, 1000);
        if (!free)
            return fail(m_cancelled ? QStringLiteral("cancelled") : QStringLiteral("a build of the user's is still running after 5 minutes"));
        if (r.contains("error"))
            return fail(r.value("error").toString());
        const int seconds = qBound(10, a.value("wait_seconds").toInt(lint ? 900 : 300), 1800);
        const bool done = waitUntil([&] {
            r = ide(QStringLiteral("android_check_state"), QJsonObject{{"lint", lint}});
            return !r.value("running").toBool();
        }, seconds * 1000, m_cancelled, 500);
        r.remove("running");
        if (!done)
            r.insert("note", m_cancelled ? QStringLiteral("stopped waiting; it goes on in QODE") : QStringLiteral("still running after %1 s").arg(seconds));
        return answer(r);
    }

    if (action == QLatin1String("logcat"))
        return answer(ide(QStringLiteral("logcat"), QJsonObject{{"query", str(a, "query")}, {"lines", qBound(1, a.value("lines").toInt(60), 300)}}));

    if (action == QLatin1String("android_screenshot")) {
        QJsonObject r = ide(QStringLiteral("android_screenshot"), QJsonObject{{"show", a.value("show").toBool()}});
        if (r.contains("error"))
            return fail(r.value("error").toString());
        ToolResult out = success(QJsonObject{}, QString());
        out.images.append(r.take("image").toObject());
        const QString summary = r.take("summary").toString();
        out.response = r;
        out.summary = summary;
        return out;
    }

    QJsonObject status = ide(action); // android_status: its fields say it all
    const QString summary = status.take("summary").toString();
    return status.contains("error") ? fail(status.value("error").toString()) : success(status, summary);
}

void AgentTools::registerAndroidTools()
{
    m_groupText.insert(QStringLiteral("android"),
                       QStringLiteral("Android app\n"
                                      "- QODE builds, installs and runs the app with Gradle and adb: use android_run, android_check, logcat and "
                                      "android_screenshot, not run_command with gradlew / adb (QODE's own build would wait on yours).\n"
                                      "- After edits, android_check compiles the app (errors only). The Kotlin language server does not know new "
                                      "resources or R and misreads some Compose code: trust android_check over get_diagnostics there.\n"
                                      "- After a change the user should see, android_run, then android_screenshot; on a crash read logcat (is:crash)."));
    auto add2 = [this](Spec s) {
        s.group = QStringLiteral("android");
        add(std::move(s));
    };
    add2({"android_status", "The app (module, variant, app id), the devices (serial, name, state), emulators that can start, whether the app "
                            "runs, live reload, and the last run's state.",
          makeSchema({}), Risk::ReadOnly, [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_status"), a); },
          [](const QJsonObject &) { return QStringLiteral("Look at the Android app and devices"); }, {}});
    add2({"android_run", "Build, install and start the app on a device (the Android bar's Run), or stop / restart the installed app. Waits: "
                         "answers with the build errors, or the app's errors in its first seconds. With live reload on, saved changes then "
                         "rebuild and restart it by themselves. The user approves it.",
          withEnum(makeSchema({{"action", "string", "run (default), stop or restart.", false},
                               {"device", "string", "Serial or emulator (AVD) name; a stopped emulator is started. Default: the bar's.", false},
                               {"variant", "string", "Build variant (changes the bar's). Default: the bar's.", false},
                               {"wait_seconds", "integer", "Default 600.", false}}),
                   "action", kRunActions),
          Risk::Dangerous, [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_run"), a); },
          [](const QJsonObject &a) {
              const QString what = str(a, "action");
              const QString on = str(a, "device").isEmpty() ? QString() : QStringLiteral(" on %1").arg(str(a, "device"));
              return (what == QLatin1String("stop") ? QStringLiteral("Stop the app") : what == QLatin1String("restart") ? QStringLiteral("Restart the app")
                                                                                                                      : QStringLiteral("Run the app")) + on;
          },
          [](const QJsonObject &a) {
              const QString what = str(a, "action");
              const QString on = str(a, "device").isEmpty() ? QStringLiteral("the device in use") : str(a, "device");
              return what == QLatin1String("stop") ? QStringLiteral("Stop the app on %1.").arg(on)
                     : what == QLatin1String("restart") ? QStringLiteral("Restart the installed app on %1.").arg(on)
                                                        : QStringLiteral("Build the app, install it on %1 and start it.").arg(on);
          }});
    add2({"android_check", "Compile the app now as its build does (Kotlin, Java, Compose, resources, manifest) and list the errors. lint: run "
                           "Android lint instead (slow) and list its findings, which get_problems then has too.",
          makeSchema({{"lint", "boolean", "Run Android lint.", false}, {"wait_seconds", "integer", "Default 300, lint 900.", false}}),
          Risk::ReadOnly, [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_check"), a); },
          [](const QJsonObject &a) { return a.value("lint").toBool() ? QStringLiteral("Run Android lint") : QStringLiteral("Check the Android build"); }, {}});
    add2({"logcat", "The device log's newest entries as \"time level tag: message\", the app's only unless the query names a package. "
                    "Query: tag:X message:Y level:W package:mine pid:N is:crash is:anr, -tag:X excludes, plain words. Default: level:I.",
          makeSchema({{"query", "string", "Filter.", false}, {"lines", "integer", "Default 60, max 300.", false}}),
          Risk::ReadOnly, [this](const QJsonObject &a) { return androidTool(QStringLiteral("logcat"), a); },
          [](const QJsonObject &a) { return str(a, "query").isEmpty() ? QStringLiteral("Read the app's log") : QStringLiteral("Read the log: %1").arg(shorten(str(a, "query"), 40)); }, {}});
    add2({"android_screenshot", "A picture of the device's screen as it is now.",
          makeSchema({{"show", "boolean", "Also open it in QODE for the user. Only when they ask to see it.", false}}), Risk::ReadOnly,
          [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_screenshot"), a); },
          [](const QJsonObject &a) { return a.value("show").toBool() ? QStringLiteral("Show the device's screen") : QStringLiteral("Look at the device's screen"); }, {}});
}

} // namespace agent
