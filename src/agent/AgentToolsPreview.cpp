// The "preview" tool group: the web preview's page as the model's eyes - a screenshot (sent to the model as an image),
// the page's console, the device the page is laid out for, and navigation. Everything goes through Hooks::ide
// (MainWindowIdePreview.cpp), which shows the preview and waits for the page first.
#include "AgentToolHelpers.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>

namespace agent {

namespace {
const QStringList kDevices{"fit", "phone", "tablet", "desktop"};
constexpr const char *kServerHelp = "Which app to show (server id from server_status, e.g. expo:apps/mobile). Default: what the preview shows.";
} // namespace

ToolResult AgentTools::previewTool(const QString &action, const QJsonObject &a)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    if (action == QLatin1String("preview_screenshot") && a.value("reload").toBool())
        flushEdits(); // a static server serves what is on disk
    QJsonObject r = m_hooks.ide(action, a);
    if (r.contains("error"))
        return fail(r.value("error").toString());
    ToolResult out;
    const QJsonObject image = r.take("image").toObject();
    if (!image.isEmpty()) {
        out.images.append(image);
        // Debugging: what the model was shown.
        const QString dump = qEnvironmentVariable("QODE_AGENT_DUMP_IMAGES");
        if (!dump.isEmpty()) {
            QFile f(QStringLiteral("%1/%2-%3.png").arg(dump, QDateTime::currentDateTime().toString(QStringLiteral("HHmmss-zzz")), action));
            if (f.open(QIODevice::WriteOnly))
                f.write(QByteArray::fromBase64(image.value("data").toString().toLatin1()));
        }
    }
    // The snapshot's refs in words, so approving a click on e12 shows what e12 is.
    const QJsonObject labels = r.take("ref_labels").toObject();
    if (action == QLatin1String("preview_snapshot")) {
        if (m_refLabels.size() > 2000)
            m_refLabels.clear();
        for (auto it = labels.begin(); it != labels.end(); ++it)
            m_refLabels.insert(it.key(), it.value().toString());
    }
    // Failed answers' bodies can echo tokens or keys back.
    for (const char *key : {"requests", "failed_requests"}) {
        if (!r.contains(QLatin1String(key)))
            continue;
        QJsonArray lines = r.value(QLatin1String(key)).toArray();
        for (int i = 0; i < lines.size(); ++i)
            lines[i] = maskSecrets(lines.at(i).toString());
        r.insert(QLatin1String(key), lines);
    }
    QString summary = r.take("summary").toString();
    if (summary.isEmpty()) {
        summary = r.value("picture").toString(r.value("viewport").toString());
        const int errors = r.value("console").toObject().value("errors").toInt();
        if (action == QLatin1String("preview_console"))
            summary = QStringLiteral("%1 entries").arg(r.value("entries").toArray().size());
        else if (errors > 0)
            summary += QStringLiteral(" · %1").arg(plural(errors, "error", "errors"));
    }
    out.response = r;
    out.summary = summary;
    return out;
}

ToolResult AgentTools::checkRoutes(const QJsonObject &input)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    // params as ["slug=hello", ...] (what the schema declares) or as an object, both handed on as an object.
    QJsonObject a = input;
    if (a.value("params").isArray()) {
        QJsonObject params;
        for (const QJsonValue &v : a.value("params").toArray()) {
            const QString item = v.toString();
            const int eq = int(item.indexOf(QLatin1Char('=')));
            if (eq > 0)
                params.insert(item.left(eq).trimmed(), item.mid(eq + 1).trimmed());
        }
        a.insert("params", params);
    }
    flushEdits(); // check what is in the editor, not an older file on disk
    const QString server = a.value("server").toString();
    QJsonObject plan = m_hooks.ide(QStringLiteral("preview_routes_plan"), a);
    if (plan.contains("error"))
        return fail(plan.value("error").toString());
    const QJsonArray pages = plan.value("pages").toArray();
    const QJsonArray skipped = plan.value("skipped").toArray();
    if (pages.isEmpty())
        return fail(skipped.isEmpty() ? QStringLiteral("no page route matches") // include filtered everything out
                                      : QStringLiteral("every page needs values: %1. Pass params ([\"slug=hello\"]) or paths (/blog/hello)")
                                            .arg(QVariant(skipped.toVariantList()).toStringList().join(QStringLiteral("; "))));
    const int budgetMs = qBound(30, a.value("timeout_seconds").toInt(300), 480) * 1000; // a page takes up to 90 s more: under Claude Code's 600 s MCP timeout
    QElapsedTimer clock;
    clock.start();

    // One row per page: status, time, the route (and the url it was opened at when they differ), and what went wrong.
    QStringList table{QStringLiteral("status  time     page  →  result")};
    QJsonArray problems;
    QJsonObject keptPaths; // dynamic routes checked with a path: remembered for next time
    int ok = 0, bad = 0, checked = 0;
    QString stopped;
    for (const QJsonValue &v : pages) {
        if (m_cancelled) {
            stopped = QStringLiteral("stopped by the user");
            break;
        }
        if (clock.elapsed() > budgetMs) {
            stopped = QStringLiteral("stopped at the time limit (timeout_seconds)");
            break;
        }
        const QJsonObject pg = v.toObject();
        QJsonObject args{{"url", pg.value("url")}};
        if (!server.isEmpty())
            args.insert("server", server);
        const QJsonObject row = m_hooks.ide(QStringLiteral("preview_check_page"), args);
        ++checked;
        const QString route = pg.value("route").toString();
        const QString url = pg.value("url").toString();
        QString page = route.isEmpty() || route == url ? url : QStringLiteral("%1 (%2)").arg(route, url);
        if (row.contains("error")) {
            table << QStringLiteral("—       —        %1  →  not checked: %2").arg(page, row.value("error").toString());
            ++bad;
            continue;
        }
        if (!route.isEmpty() && route != url)
            keptPaths.insert(route, url);
        const int status = row.value("status").toInt();
        QStringList what;
        const QJsonObject pe = row.value("page_error").toObject();
        if (!pe.isEmpty())
            what << QStringLiteral("%1: %2").arg(pe.value("title").toString(), pe.value("message").toString().section(QLatin1Char('\n'), 0, 0).left(140));
        if (row.contains("hydration"))
            what << QStringLiteral("hydration: %1").arg(row.value("hydration").toString().left(120));
        if (row.contains("console_error_count"))
            what << plural(row.value("console_error_count").toInt(), "console error", "console errors");
        if (row.contains("failed_request_count"))
            what << plural(row.value("failed_request_count").toInt(), "failed request", "failed requests");
        if (row.contains("load_note"))
            what << row.value("load_note").toString();
        if (pg.value("unmatched").toBool())
            what << QStringLiteral("matches no route of the app (a single-page app answers 200 to any URL): check that this page exists");
        const bool failed = status == 0 || status >= 400 || !what.isEmpty();
        QString result = failed ? what.join(QStringLiteral("; ")) : QStringLiteral("ok");
        if (status == 0)
            result = QStringLiteral("no answer: %1").arg(row.value("status_note").toString()) + (what.isEmpty() ? QString() : QStringLiteral("; ") + what.join(QStringLiteral("; ")));
        else if (status >= 400 && what.isEmpty())
            result = QStringLiteral("HTTP %1").arg(status);
        if (row.contains("redirect"))
            result = QStringLiteral("redirects to %1").arg(row.value("redirect").toString()) + (failed && !what.isEmpty() ? QStringLiteral("; ") + result : QString());
        else if (row.contains("ended_at"))
            result += QStringLiteral(" (ended at %1)").arg(row.value("ended_at").toString());
        table << QStringLiteral("%1  %2  %3  →  %4").arg(status ? QString::number(status) : QStringLiteral("—  "), QStringLiteral("%1 ms").arg(row.value("ms").toInt()).leftJustified(7), page, result);
        if (failed) {
            ++bad;
            QJsonObject pr{{"url", url}};
            if (!route.isEmpty())
                pr.insert("route", route);
            if (!pg.value("file").toString().isEmpty())
                pr.insert("file", pg.value("file"));
            pr.insert("status", status);
            for (const char *key : {"page_error", "hydration", "console_errors", "failed_requests", "redirect", "ended_at", "status_note", "load_note"})
                if (row.contains(QLatin1String(key)))
                    pr.insert(QLatin1String(key), row.value(QLatin1String(key)));
            if (pr.contains("failed_requests")) {
                QJsonArray lines = pr.value("failed_requests").toArray();
                for (int i = 0; i < lines.size(); ++i)
                    lines[i] = maskSecrets(lines.at(i).toString());
                pr.insert("failed_requests", lines);
            }
            problems.append(pr);
        } else {
            ++ok;
        }
    }
    QJsonObject done{{"original", plan.value("original")}, {"params", a.value("params")}, {"paths", keptPaths}};
    if (!server.isEmpty())
        done.insert("server", server);
    m_hooks.ide(QStringLiteral("preview_routes_done"), done);

    QJsonObject r{{"table", table.join(QLatin1Char('\n'))}};
    if (!problems.isEmpty())
        r.insert("problems", problems);
    if (!skipped.isEmpty()) {
        r.insert("skipped", skipped);
        r.insert("skipped_note", QStringLiteral("dynamic routes without a value: pass params (e.g. [\"slug=hello-world\"]) or "
                                                "paths (/blog/hello-world); QODE keeps them for the next check. Take real values from the code or data "
                                                "(seed files, fixtures, the database), not invented ones."));
    }
    if (!stopped.isEmpty())
        r.insert("stopped", QStringLiteral("%1 after %2 of %3 pages").arg(stopped).arg(checked).arg(pages.size()));
    if (plan.contains("over_limit"))
        r.insert("not_checked", QStringLiteral("%1 more pages over max_pages (use include to check a part of the app)").arg(plan.value("over_limit").toInt()));
    r.insert("note", QStringLiteral("Each page was loaded in the preview (the user saw it move through them, and it is back on the page that was open). "
                                    "Status is the dev server's answer to a plain GET; API routes are not called."));
    ToolResult out;
    out.response = r;
    out.summary = QStringLiteral("%1 pages: %2 ok, %3 with problems%4").arg(checked).arg(ok).arg(bad)
                      .arg(skipped.isEmpty() ? QString() : QStringLiteral(", %1 skipped").arg(skipped.size()));
    return out;
}

void AgentTools::registerPreviewTools()
{
    m_groupText.insert(QStringLiteral("preview"),
                       QStringLiteral("Web preview\n"
                                      "- QODE shows the dev server's page in its preview (Chromium). You can see it: preview_screenshot returns a picture "
                                      "of the page at the current device, unscaled. After a visual or layout change, take a screenshot at the device the "
                                      "change is about (preview_set_viewport: phone 393 px wide, tablet 820, desktop 1440; fit = the panel) and look at "
                                      "it before you answer; fix what looks wrong and look again. Check both phone and desktop when the request is "
                                      "about responsiveness.\n"
                                      "- preview_console lists the page's errors and warnings; read it when the page is blank, broken or something does "
                                      "not respond. Every preview answer also counts the console's errors.\n"
                                      "- Servers with hot reload update the page by themselves after an edit is saved. A plain static server does not: "
                                      "pass reload=true to preview_screenshot (it saves your edits first).\n"
                                      "- preview_snapshot returns the page as an outline of text (roles, names, values, link targets), a small "
                                      "fraction of a screenshot's tokens: use it to read what a page says, find a button or field, or check that "
                                      "content appeared. Elements you can act on carry [ref=e5]; pass that ref to preview_click / preview_type instead "
                                      "of guessing a CSS selector. Refs last until the page reloads or navigates. Screenshots are for how it looks.\n"
                                      "- preview_click, preview_type and preview_eval act in the page (the user approves them): use them to try what "
                                      "you built (fill a form, open a menu, check a value), then look again.\n"
                                      "- preview_check_routes loads every page of the app and returns one table (status, overlay errors, "
                                      "hydration, console errors, failed requests): run it after a refactor or a change to shared code "
                                      "(layouts, providers, config, dependencies) before you say it works, and fix what it reports. Dynamic "
                                      "routes need params / paths with real values from the code or data.\n"
                                      "- Failed requests: every preview answer lists the page's failed requests (failed_requests: method, path, "
                                      "status, the start of the error body), and a click or typing answer lists the requests it started "
                                      "(requests). When a button \"does nothing\", look there first: a 500 from an API route means the bug is "
                                      "on the server (server_log has its stack trace). preview_network lists failed and slow requests in full.\n"
                                      "- The preview needs the server running (server_start). preview_status says whether the preview is "
                                      "shown and what it shows without a picture; show_panel web_preview opens it."));

    Spec status{"preview_status", "Whether the web preview is shown, which app (server id) it follows and that server's state, and, when a "
                                  "page is up, its url, title, device, viewport and console error count, the route and file that serve the page (route), and the "
                                  "error the page shows (page_error: the dev server's error overlay such as a Next.js Build Error or Vite's, a "
                                  "hydration mismatch, or a crash that left it blank) and its failed requests (failed_requests). Changes nothing "
                                  "and returns no picture.",
                makeSchema({}), Risk::ReadOnly, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_status"), a); },
                [](const QJsonObject &) { return QStringLiteral("Check the preview"); }, {}};
    status.group = QStringLiteral("preview");
    add(status);

    Spec shot{"preview_screenshot", "A picture of the web preview's page as a browser at the current device shows it (unscaled CSS pixels), with its "
                                    "url, viewport size and console error count. Shows the preview panel when it is hidden.",
              makeSchema({{"full_page", "boolean", "The whole scroll height (at most 3000 px) instead of the visible part. Default false.", false},
                          {"reload", "boolean", "Save edits and reload the page first (servers without hot reload). Default false.", false},
                          {"server", "string", kServerHelp, false}}),
              Risk::ReadOnly, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_screenshot"), a); },
              [](const QJsonObject &a) { return a.value("full_page").toBool() ? QStringLiteral("Look at the whole page") : QStringLiteral("Look at the page"); }, {}};
    shot.group = QStringLiteral("preview");
    add(shot);

    Spec snap{"preview_snapshot", "The preview's page as an outline of text, like an accessibility tree: landmarks, headings, text, links (with "
                                  "their target), buttons, form fields with their labels and values, checkboxes, lists, tables, open dialogs. "
                                  "Elements you can act on carry [ref=eN] for preview_click / preview_type. The whole page, not only the visible "
                                  "part; hidden elements are left out. Far cheaper than a screenshot; it shows content and structure, not looks.",
              makeSchema({{"selector", "string", "Only this part of the page (CSS selector, e.g. main, form, [role=dialog]). Default: the whole body.", false},
                          {"interactive_only", "boolean", "Only what can be clicked or typed into, with headings and landmarks. Default false.", false},
                          {"max_chars", "integer", "Cut the outline at this length. Default 12000, max 40000.", false},
                          {"server", "string", kServerHelp, false}}),
              Risk::ReadOnly, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_snapshot"), a); },
              [](const QJsonObject &a) {
                  return a.value("selector").toString().isEmpty() ? QStringLiteral("Read the page's outline")
                                                                  : QStringLiteral("Read the outline of %1").arg(shorten(str(a, "selector"), 40));
              }, {}};
    snap.group = QStringLiteral("preview");
    add(snap);

    Spec console{"preview_console", "The page's console since it loaded: errors and warnings (or everything) with their source file and line. By "
                                    "default only what earlier calls did not return.",
                 withEnum(makeSchema({{"level", "string", "error, warning (errors and warnings, default) or all.", false},
                                      {"include_read", "boolean", "Also what earlier calls returned. Default false.", false},
                                      {"server", "string", kServerHelp, false}}),
                          "level", {"error", "warning", "all"}),
                 Risk::ReadOnly, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_console"), a); },
                 [](const QJsonObject &) { return QStringLiteral("Read the page's console"); }, {}};
    console.group = QStringLiteral("preview");
    add(console);

    Spec network{"preview_network", "The page's requests that failed (4xx / 5xx, no answer) or were slow (over 1 s): method, path, status, "
                                    "time, the page that made them and the start of a failed answer's body. fetch and XMLHttpRequest calls, "
                                    "images, scripts, styles and fonts that did not load, and the page itself. Kept across page loads (the "
                                    "last 400); by default only what earlier calls did not return.",
                 withEnum(makeSchema({{"filter", "string", "problems (failed and slow, default) or all (every fetch / XHR call and problem, "
                                                           "without the dev server's own hot-reload traffic).", false},
                                      {"url_contains", "string", "Only requests whose url contains this, e.g. /api/.", false},
                                      {"include_read", "boolean", "Also what earlier calls returned. Default false.", false},
                                      {"server", "string", kServerHelp, false}}),
                          "filter", {"problems", "all"}),
                 Risk::ReadOnly, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_network"), a); },
                 [](const QJsonObject &) { return QStringLiteral("Read the page's requests"); }, {}};
    network.group = QStringLiteral("preview");
    add(network);

    Spec routes{"preview_check_routes", "Load every page of the app in the preview, one after another, and report each in one table: the HTTP "
                                        "status, time, the error overlay, hydration errors, console errors and failed requests, with details for "
                                        "the pages that have problems (and their files). Uses the route list QODE reads from the code (the same as "
                                        "web_project_info's routes). Dynamic routes need values: pass params or paths; QODE keeps them for the next "
                                        "check, and lists the routes it could not fill. Use it after a refactor, a dependency upgrade or a change "
                                        "to shared code (layouts, providers, config) instead of visiting pages one by one. Takes a few seconds "
                                        "per page; the user sees the preview move.",
                makeSchema({{"params", "array", "Values for dynamic segments by name, as name=value, used for every route that has them, e.g. [\"slug=hello-world\", \"id=1\"].", false},
                            {"paths", "array", "Concrete paths for dynamic routes, e.g. [\"/blog/hello-world\", \"/shop/shoes/42\"]; each is used for the route it "
                                               "matches. Only paths the app has: one that matches no route is checked too but flagged.", false},
                            {"include", "string", "Only routes whose pattern contains this, e.g. /blog or /dashboard.", false},
                            {"max_pages", "integer", "At most this many pages. Default 30, max 100.", false},
                            {"timeout_seconds", "integer", "Stop after this long. Default 300, max 480.", false},
                            {"server", "string", kServerHelp, false}}),
                Risk::ReadOnly, [this](const QJsonObject &a) { return checkRoutes(a); },
                [](const QJsonObject &a) {
                    return a.value("include").toString().isEmpty() ? QStringLiteral("Check every page of the app")
                                                                   : QStringLiteral("Check the pages under %1").arg(shorten(str(a, "include"), 40));
                }, {}};
    routes.group = QStringLiteral("preview");
    add(routes);

        Spec viewport{"preview_set_viewport", "Lay the page out for a device, like the preview's buttons: phone (iPhone 15 393x852, or Android Pixel 9 Pro "
                                          "412x915), tablet (820x1180), desktop (1440 wide; screenshots 1440x900), fit (the panel's size). The user sees the change.",
                  withEnum(withEnum(makeSchema({{"device", "string", "Which device."},
                                                {"landscape", "boolean", "Phone or tablet turned sideways. Default false.", false},
                                                {"phone_os", "string", "ios (default) or android.", false},
                                                {"server", "string", kServerHelp, false}}),
                                    "device", kDevices),
                           "phone_os", {"ios", "android"}),
                  Risk::Edit, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_viewport"), a); },
                  [](const QJsonObject &a) {
                      return QStringLiteral("Show the page on %1%2").arg(str(a, "device"), a.value("landscape").toBool() ? QStringLiteral(" (landscape)") : QString());
                  }, {}};
    viewport.group = QStringLiteral("preview");
    add(viewport);

    Spec nav{"preview_navigate", "Open a page of the dev server in the preview (a path like /about), or reload / go back. Waits for the page to load.",
             withEnum(makeSchema({{"path", "string", "Path on the dev server, e.g. /pricing?plan=pro.", false},
                                  {"action", "string", "go (default, needs path), reload or back.", false},
                                  {"server", "string", kServerHelp, false}}),
                      "action", {"go", "reload", "back"}),
             Risk::ReadOnly, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_navigate"), a); },
             [](const QJsonObject &a) {
                 const QString action = str(a, "action");
                 if (action == QLatin1String("reload"))
                     return QStringLiteral("Reload the page");
                 if (action == QLatin1String("back"))
                     return QStringLiteral("Go back in the preview");
                 return QStringLiteral("Open %1 in the preview").arg(str(a, "path"));
             }, {}};
    nav.group = QStringLiteral("preview");
    add(nav);

    // What a click or typing targets, in words: the snapshot's label of the ref, else the selector.
    auto target = [this](const QJsonObject &a) {
        const QString ref = str(a, "ref");
        if (ref.isEmpty())
            return str(a, "selector");
        const QString label = m_refLabels.value(ref);
        return label.isEmpty() ? ref : QStringLiteral("%1 (%2)").arg(label, ref);
    };
    Spec click{"preview_click", "Click an element of the preview's page (scrolled into view; pointer, mouse and click events), then wait for what "
                                "it starts. Name it by ref from preview_snapshot (preferred) or by CSS selector. The user approves it.",
               makeSchema({{"ref", "string", "The element's ref from preview_snapshot, e.g. e12.", false},
                           {"selector", "string", "CSS selector when there is no ref, e.g. #join, nav a[href='/pricing'], button.primary.", false},
                           {"server", "string", kServerHelp, false}}),
               Risk::Dangerous, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_click"), a); },
               [target](const QJsonObject &a) { return QStringLiteral("Click %1 in the page").arg(shorten(target(a), 60)); },
               [target](const QJsonObject &a) { return QStringLiteral("Click in the preview's page:\n\n%1").arg(target(a)); }};
    click.group = QStringLiteral("preview");
    add(click);

    Spec type{"preview_type", "Type into an input, textarea or editable element (replacing its value unless append), optionally pressing "
                              "Enter to submit; for a <select>, choose the option whose text or value is `text`. Name the field by ref from "
                              "preview_snapshot (preferred) or by CSS selector. The user approves it.",
              makeSchema({{"ref", "string", "The field's ref from preview_snapshot, e.g. e7.", false},
                          {"selector", "string", "CSS selector of the field when there is no ref.", false}, {"text", "string", "What to type."},
                          {"append", "boolean", "Keep the current value. Default false.", false},
                          {"submit", "boolean", "Press Enter afterwards (submits its form). Default false.", false},
                          {"server", "string", kServerHelp, false}}),
              Risk::Dangerous, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_type"), a); },
              [target](const QJsonObject &a) { return QStringLiteral("Type into %1").arg(shorten(target(a), 60)); },
              [target](const QJsonObject &a) {
                  return QStringLiteral("Type into %1 in the preview's page:\n\n%2%3")
                      .arg(target(a), str(a, "text"), a.value("submit").toBool() ? QStringLiteral("\n\n(then press Enter)") : QString());
              }};
    type.group = QStringLiteral("preview");
    add(type);

    Spec eval{"preview_eval", "Run JavaScript in the preview's page (its own global scope) and return the value of the last statement as JSON; "
                              "a promise is awaited. For reading state the screenshot does not show (computed styles, sizes, app state). "
                              "The user approves it.",
              makeSchema({{"code", "string", "JavaScript, e.g. getComputedStyle(document.querySelector('nav')).display"},
                          {"timeout_seconds", "integer", "How long to wait for a promise. Default 10, max 60.", false},
                          {"server", "string", kServerHelp, false}}),
              Risk::Dangerous, [this](const QJsonObject &a) { return previewTool(QStringLiteral("preview_eval"), a); },
              [](const QJsonObject &a) { return QStringLiteral("Run `%1` in the page").arg(shorten(str(a, "code"), 60)); },
              [](const QJsonObject &a) { return QStringLiteral("Run JavaScript in the preview's page:\n\n%1").arg(str(a, "code")); }};
    eval.group = QStringLiteral("preview");
    add(eval);
}

} // namespace agent
