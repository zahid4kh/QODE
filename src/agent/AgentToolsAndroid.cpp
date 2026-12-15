// The "android" tool group (only in projects with an Android app module): the app's state and devices, Run / Stop /
// Restart on a device, the build check and Android lint, the device log and a screenshot of the device. Window side:
// MainWindowIdeAndroid.cpp. Answers are kept short: errors and the app's own log lines, not Gradle's output.
#include "AgentToolHelpers.h"

#include <QJsonArray>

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
            // What the screen shows, in the same answer: always after a crash (the crash dialog or the launcher), on a
            // good start only when asked (a picture costs a few hundred tokens).
            const bool show = a.value("show").toBool();
            if (!r.contains("error") && (r.value("crashed").toBool() || a.value("screenshot").toBool() || show)) {
                const QJsonObject screen = ide(QStringLiteral("android_screen"));
                for (auto it = screen.begin(); it != screen.end(); ++it)
                    if (it.key() != QLatin1String("error"))
                        r.insert(it.key(), it.value());
                QJsonObject shot = ide(QStringLiteral("android_screenshot"), QJsonObject{{"show", show}});
                QJsonObject image = shot.take("image").toObject();
                if (shot.contains("error"))
                    r.insert("screenshot", shot.value("error").toString());
                else
                    r.insert("screenshot", shot.value("picture").toString() + (show ? QStringLiteral(", shown %1").arg(shot.value("shown").toString()) : QString()));
                ToolResult out = answer(r);
                if (!image.isEmpty())
                    out.images.append(image);
                return out;
            }
        }
        return answer(r);
    }

    if (action == QLatin1String("android_launch")) {
        QJsonObject r = ide(QStringLiteral("android_launch"), a);
        if (r.contains("error"))
            return fail(r.value("error").toString());
        const bool done = waitUntil([&] {
            r = ide(QStringLiteral("android_launch"), QJsonObject{{"state", true}});
            return !r.value("running").toBool();
        }, 60000, m_cancelled, 300);
        if (!done)
            return fail(m_cancelled ? QStringLiteral("stopped waiting for am start") : QStringLiteral("am start did not answer within a minute"));
        r.remove("running");
        if (r.contains("error")) {
            ToolResult out = success(r, r.value("summary").toString());
            out.ok = false;
            return out;
        }
        // A crash in the first seconds (a missing extra, a bad argument in the link) comes with its trace.
        if (waitUntil([&] { return ide(QStringLiteral("android_launch"), QJsonObject{{"state", true}}).value("crashed").toBool(); }, 3000, m_cancelled))
            waitUntil([] { return false; }, 800, m_cancelled); // the rest of the stack trace
        r = ide(QStringLiteral("android_launch"), QJsonObject{{"state", true}, {"log", true}});
        r.remove("running");
        if (r.value("crashed").toBool() || a.value("screenshot").toBool()) {
            const QJsonObject screen = ide(QStringLiteral("android_screen"));
            for (auto it = screen.begin(); it != screen.end(); ++it)
                if (it.key() != QLatin1String("error"))
                    r.insert(it.key(), it.value());
            QJsonObject shot = ide(QStringLiteral("android_screenshot"), QJsonObject{{"show", false}});
            const QJsonObject image = shot.take("image").toObject();
            r.insert("screenshot", shot.contains("error") ? shot.value("error").toString() : shot.value("picture").toString());
            ToolResult out = success(r, r.value("summary").toString());
            if (!image.isEmpty())
                out.images.append(image);
            return out;
        }
        return answer(r);
    }

    if (action == QLatin1String("compose_previews")) {
        flushEdits();
        QJsonObject start;
        if (!str(a, "file").isEmpty()) {
            start.insert("file", str(a, "file"));
        } else { // the Kotlin files this chat edited
            QJsonArray files;
            for (const QString &f : touchedFiles())
                if (f.endsWith(QLatin1String(".kt")))
                    files.append(f);
            start.insert("files", files);
        }
        QJsonObject r = ide(QStringLiteral("compose_previews"), start);
        if (r.contains("error"))
            return fail(r.value("error").toString());
        const QString skipped = r.value("skipped").toString();
        const bool done = waitUntil([&] {
            r = ide(QStringLiteral("compose_previews"), QJsonObject{{"state", true}});
            return !r.value("running").toBool();
        }, 600000, m_cancelled, 500);
        if (!done)
            return fail(m_cancelled ? QStringLiteral("stopped waiting for the previews") : QStringLiteral("the previews were not drawn within 10 minutes"));
        if (r.contains("error"))
            return fail(r.value("error").toString());
        const QJsonArray images = r.take("images").toArray();
        if (!skipped.isEmpty())
            r.insert("skipped", skipped);
        ToolResult out = success(r, r.value("summary").toString());
        for (const QJsonValue &v : images)
            out.images.append(v.toObject());
        return out;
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

    if (action == QLatin1String("android_resources")) {
        const QString what = str(a, "action");
        if (what != QLatin1String("set") && what != QLatin1String("remove"))
            return answer(ide(QStringLiteral("android_resources"), a));
        // QODE works out the change (escaping, the right file and place); it is applied here like any edit, so the
        // journal (undo / redo) and the chat's diff have it.
        QJsonObject args = a;
        args.insert("action", what == QLatin1String("set") ? QStringLiteral("plan_set") : QStringLiteral("plan_remove"));
        const QJsonObject plan = ide(QStringLiteral("android_resources"), args);
        if (plan.contains("error"))
            return fail(plan.value("error").toString());
        const QJsonArray edits = plan.value("edits").toArray();
        if (edits.isEmpty())
            return success(QJsonObject{{"ok", true}, {"result", plan.value("summary").toString()}}, plan.value("summary").toString());
        ToolResult last;
        QStringList files;
        for (const QJsonValue &v : edits) {
            const QJsonObject e = v.toObject();
            AiEdits::Edit edit;
            edit.path = e.value("path").toString();
            edit.op = e.value("op").toString() == QLatin1String("create") ? AiEdits::Edit::Create : AiEdits::Edit::Replace;
            edit.startLine = e.value("start_line").toInt();
            edit.endLine = e.value("end_line").toInt();
            edit.code = e.value("code").toString();
            ToolResult r = applyOne(edit, QStringLiteral("android_resources"));
            if (!r.ok)
                return r;
            last = r;
            files << edit.path;
        }
        const QString ref = QStringLiteral("R.%1.%2").arg(str(a, "type"), str(a, "name"));
        last.summary = what == QLatin1String("set") ? QStringLiteral("Set %1 in %2").arg(ref, files.join(QStringLiteral(", ")))
                                                    : QStringLiteral("Removed %1 from %2").arg(ref, files.join(QStringLiteral(", ")));
        QJsonObject resp = last.response;
        resp.insert("files", QJsonArray::fromStringList(files));
        last.response = resp;
        return last;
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
                                      "- After a change the user should see, android_run with screenshot: true (a crash brings its trace and the screen by itself).\n"
                                      "- A screen that is not the first one: android_launch starts an activity or a deep link, with extras.\n"
                                      "- A composable's look: compose_previews draws its @Preview functions without a device (small pictures).\n"
                                      "- Strings, colours and other values: android_resources (set escapes text and finds the file; "
                                      "missing_translations lists what each language lacks)."));
    auto add2 = [this](Spec s) {
        s.group = QStringLiteral("android");
        add(std::move(s));
    };
    add2({"android_status", "The app (module, variant, app id), the devices (serial, name, state), emulators that can start, whether the app "
                            "runs, live reload, and the last run's state.",
          makeSchema({}), Risk::ReadOnly, [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_status"), a); },
          [](const QJsonObject &) { return QStringLiteral("Look at the Android app and devices"); }, {}});
    add2({"android_run", "Build, install and start the app on a device (the Android bar's Run), or stop / restart the installed app. Waits: "
                         "answers with the build errors, or the app's errors in its first seconds; after a crash also its stack trace, the "
                         "resumed activity and a picture of the screen. With live reload on, saved changes then "
                         "rebuild and restart it by themselves. The user approves it.",
          withEnum(makeSchema({{"action", "string", "run (default), stop or restart.", false},
                               {"device", "string", "Serial or emulator (AVD) name; a stopped emulator is started. Default: the bar's.", false},
                               {"variant", "string", "Build variant (changes the bar's). Default: the bar's.", false},
                               {"wait_seconds", "integer", "Default 600.", false},
                               {"screenshot", "boolean", "run / restart: also the resumed activity and a picture of the screen "
                                                         "after a good start (a crash always brings both).", false},
                               {"show", "boolean", "With the picture, also open it in QODE for the user. Only when they ask to see it.", false}}),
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
    add2({"android_launch", "Start one of the app's activities, or open a deep link in it, on the device in use (am start; the "
                            "installed build: android_run first after changes). android_status lists the exported activities and "
                            "deep links. Answers with the activity that came up and its start time, or why Android refused; a crash "
                            "in the first seconds brings its trace and the screen. The user approves it.",
          makeSchema({{"activity", "string", "Activity class: .DetailActivity, DetailActivity or the full name.", false},
                      {"uri", "string", "Deep link (myapp://item/42, https://example.com/x), {placeholders} filled in.", false},
                      {"extras", "array", "Intent extras as name=value: id=42 (int; a number past int: long), ratio=1.5 (float), "
                                          "debug=true (boolean), name=Ada (string); name=\"42\" keeps a number a string.", false},
                      {"intent_action", "string", "Intent action. Default: VIEW for a uri, none for an activity.", false},
                      {"only_app", "boolean", "uri: only this app may open it (default true).", false},
                      {"stop_first", "boolean", "Force-stop the app first (a cold start).", false},
                      {"screenshot", "boolean", "Also the resumed activity and a picture of the screen.", false}}),
          Risk::Dangerous, [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_launch"), a); },
          [](const QJsonObject &a) {
              return str(a, "uri").isEmpty() ? QStringLiteral("Launch %1").arg(str(a, "activity")) : QStringLiteral("Open %1").arg(shorten(str(a, "uri"), 50));
          },
          [](const QJsonObject &a) {
              const QString what = str(a, "uri").isEmpty() ? QStringLiteral("the activity %1").arg(str(a, "activity"))
                                                           : QStringLiteral("the link %1").arg(str(a, "uri"));
              return QStringLiteral("Start %1 of the installed app on the device in use%2.")
                  .arg(what, a.value("extras").toArray().isEmpty() ? QString() : QStringLiteral(" with ") + shorten(
                      [&] { QStringList l; for (const QJsonValue &v : a.value("extras").toArray()) l << v.toString(); return l.join(QStringLiteral(", ")); }(), 120));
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
    add2({"android_resources", "The app's resources (res/). list: one line each (type name = default value [qualifier folders]), "
                               "filtered by type / query. get: every declaration of one, with its folder and value. "
                               "missing_translations: per language folder, the translatable strings it lacks. set: a string, color, "
                               "dimen, bool or integer in a values folder, changed in place or added to the folder's usual file "
                               "(strings.xml …; created when missing); a string value is plain text, QODE escapes it. remove: from "
                               "one folder, or every folder when none is given. Prefer set over editing strings.xml by hand.",
          withEnum(makeSchema({{"action", "string", "list, get, missing_translations, set or remove.", true},
                               {"type", "string", "string, plurals, color, dimen, drawable, mipmap, style … (set / remove: string, "
                                                  "color, dimen, bool, integer).", false},
                               {"name", "string", "Resource name as declared (app_name).", false},
                               {"value", "string", "set: the value (text as the app shows it; #AARRGGBB; 16dp; true).", false},
                               {"folder", "string", "Values folder: values (default), values-de, or just de / night.", false},
                               {"translatable", "boolean", "set, strings: false marks it untranslatable.", false},
                               {"query", "string", "list: words in the name or value.", false},
                               {"module", "string", "Gradle module (app). Default: the app module.", false}}),
                   "action", QStringList{"list", "get", "missing_translations", "set", "remove"}),
          Risk::Edit, [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_resources"), a); },
          [](const QJsonObject &a) {
              const QString what = str(a, "action");
              const QString ref = QStringLiteral("%1/%2").arg(str(a, "type"), str(a, "name"));
              if (what == QLatin1String("set"))
                  return QStringLiteral("Set @%1%2").arg(ref, str(a, "folder").isEmpty() ? QString() : QStringLiteral(" (%1)").arg(str(a, "folder")));
              if (what == QLatin1String("remove"))
                  return QStringLiteral("Remove @%1").arg(ref);
              if (what == QLatin1String("missing_translations"))
                  return QStringLiteral("Look for missing translations");
              if (what == QLatin1String("get"))
                  return QStringLiteral("Look at @%1").arg(ref);
              return QStringLiteral("List the app's resources");
          },
          {}});
    add2({"android_screenshot", "A picture of the device's screen as it is now.",
          makeSchema({{"show", "boolean", "Also open it in QODE for the user. Only when they ask to see it.", false}}), Risk::ReadOnly,
          [this](const QJsonObject &a) { return androidTool(QStringLiteral("android_screenshot"), a); },
          [](const QJsonObject &a) { return a.value("show").toBool() ? QStringLiteral("Show the device's screen") : QStringLiteral("Look at the device's screen"); }, {}});
    add2({"compose_previews", "Draws the @Preview functions of a Kotlin file without a device (QODE's Compose Preview: builds the module, "
                              "then renders with layoutlib) and returns small pictures (at most 8) with each preview's size or error. "
                              "Default: the Kotlin files you edited in this chat, else the file in the editor. Use it to see a composable "
                              "you changed; a function without @Preview is not drawn.",
          makeSchema({{"file", "string", "Kotlin file with @Preview functions (relative to the project).", false}}), Risk::ReadOnly,
          [this](const QJsonObject &a) { return androidTool(QStringLiteral("compose_previews"), a); },
          [](const QJsonObject &a) {
              return str(a, "file").isEmpty() ? QStringLiteral("Draw the Compose previews") : QStringLiteral("Draw the previews of %1").arg(str(a, "file"));
          },
          {}});
}

// Group "gradle" (any Gradle build): one tool, no group text (its description says it all).
void AgentTools::registerGradleTools()
{
    Spec s{"gradle_doctor", "What slows this project's Gradle build: gradle.properties (daemon, configuration and build cache, parallel, the "
                            "daemon's -Xmx, Jetifier, Kotlin incremental), kapt where the processors have KSP versions, and from the builds "
                            "QODE recorded the configuration time, the slowest tasks and tasks that run although nothing changed. Each "
                            "finding has an id; fix: <id> applies a finding's gradle.properties line as an edit. Findings that need build "
                            "script changes say what to change.",
           makeSchema({{"fix", "string", "A finding's id: apply its gradle.properties change.", false}}), Risk::Edit,
           [this](const QJsonObject &a) {
               if (!m_hooks.ide)
                   return fail(QStringLiteral("the IDE cannot be controlled right now"));
               const QJsonObject r = m_hooks.ide(QStringLiteral("gradle_doctor"), a);
               if (r.contains("error"))
                   return fail(r.value("error").toString());
               if (!r.contains("edit"))
                   return success(QJsonObject{{"report", r.value("report")}}, r.value("summary").toString());
               // A gradle.properties line, applied like any edit of the chat (journal, undo, the turn's diff).
               const QJsonObject e = r.value("edit").toObject();
               AiEdits::Edit edit;
               edit.path = e.value("path").toString();
               edit.op = e.value("op").toString() == QLatin1String("create") ? AiEdits::Edit::Create : AiEdits::Edit::Replace;
               edit.startLine = e.value("start_line").toInt();
               edit.endLine = e.value("end_line").toInt();
               edit.code = e.value("code").toString();
               ToolResult out = applyOne(edit, QStringLiteral("gradle_doctor"));
               if (out.ok)
                   out.summary = r.value("summary").toString();
               return out;
           },
           [](const QJsonObject &a) { return str(a, "fix").isEmpty() ? QStringLiteral("Check the Gradle build setup") : QStringLiteral("Apply %1").arg(str(a, "fix")); },
           {}};
    s.group = QStringLiteral("gradle");
    add(std::move(s));
}

} // namespace agent
