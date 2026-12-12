// MainWindow's side of the chat's preview tools (group "preview"): screenshots of the web preview's page, its console,
// the device it is laid out for, and navigation. Every call first makes sure the preview is shown and its page has
// loaded; the server itself is started with the server tools (MainWindowIdeServers.cpp).
#include "MainWindow.h"

#include "expo/ExpoBar.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"
#include "webdev/DevServer.h"
#include "webdev/DevServerBar.h"
#include "webdev/WebPreview.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace {
QJsonObject error(const QString &message)
{
    return QJsonObject{{"error", message}};
}

void pause(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// Runs the event loop until `done` or the time is up.
bool waitFor(const std::function<bool()> &done, int timeoutMs)
{
    QElapsedTimer clock;
    clock.start();
    while (!done()) {
        if (clock.elapsed() >= timeoutMs)
            return false;
        pause(100);
    }
    return true;
}

[[maybe_unused]] QString stateName(DevServer *s) // unused without Qt WebEngine (noweb)
{
    if (!s)
        return QStringLiteral("stopped");
    switch (s->state()) {
    case DevServer::State::Starting: return QStringLiteral("still starting");
    case DevServer::State::Running: return QStringLiteral("running");
    case DevServer::State::Failed: return QStringLiteral("failed");
    default: return QStringLiteral("stopped");
    }
}

QString levelName(int level)
{
    return level == 2 ? QStringLiteral("error") : level == 1 ? QStringLiteral("warning") : QStringLiteral("log");
}

// A JavaScript string literal.
QString jsString(const QString &s)
{
    const QByteArray a = QJsonDocument(QJsonArray{s}).toJson(QJsonDocument::Compact); // ["..."]
    return QString::fromUtf8(a.mid(1, a.size() - 2));
}

// "POST /api/subscribe → 500 (120 ms, from /signup): {"error":"..."}": one request in a line. Paths on the dev server
// lose their origin.
QString requestLine(const WebPreview::NetworkEntry &e, bool withPage = true)
{
    const QUrl url(e.url);
    const bool local = url.host() == QLatin1String("localhost") || url.host() == QLatin1String("127.0.0.1");
    QString where = local ? url.path() + (url.hasQuery() ? QLatin1Char('?') + url.query() : QString()) : e.url;
    if (where.size() > 160)
        where = where.left(159) + QChar(0x2026);
    QString result = e.status ? QString::number(e.status) : QStringLiteral("failed: %1").arg(e.error.isEmpty() ? QStringLiteral("no answer") : e.error);
    QStringList extra{QStringLiteral("%1 ms").arg(e.ms)};
    if (e.kind == QLatin1String("resource") && !e.initiator.isEmpty())
        extra << e.initiator;
    if (e.kind == QLatin1String("document"))
        extra << QStringLiteral("the page itself");
    if (e.slow || e.ms >= 1000)
        extra << QStringLiteral("slow");
    if (withPage && !e.page.isEmpty())
        extra << QStringLiteral("from %1").arg(e.page);
    QString line = QStringLiteral("%1 %2 → %3 (%4)").arg(e.method, where, result, extra.join(QStringLiteral(", ")));
    if (!e.body.isEmpty())
        line += QStringLiteral(": ") + e.body.simplified().left(300);
    return line;
}

// The dev tools' own traffic (hot reload, overlays, RSC prefetches that worked) says nothing about the app.
bool toolingRequest(const WebPreview::NetworkEntry &e)
{
    if (e.failed())
        return false;
    static const QStringList parts{"/__nextjs", "/_next/webpack-hmr", "/_next/static/", "/@vite/", "/@fs/", "/@id/", "/__vite", "/node_modules/.vite/",
                                   "_rsc=", "/__webpack_hmr", "/hot-update.", "/_expo/", "/symbolicate", "/__open-in-editor"};
    for (const QString &p : parts)
        if (e.url.contains(p))
            return true;
    return false;
}

// "app.js:7" from a console entry's source URL.
QString place(const WebPreview::ConsoleEntry &e)
{
    if (e.source.isEmpty())
        return {};
    const QUrl url(e.source);
    QString p = url.path().isEmpty() ? e.source : url.path();
    if (p.startsWith(QLatin1Char('/')))
        p.remove(0, 1);
    return e.line > 0 ? QStringLiteral("%1:%2").arg(p).arg(e.line) : p;
}
} // namespace

WebPreview *MainWindow::idePreview(const QString &server, QString *err)
{
#ifndef QODE_HAS_WEBENGINE
    Q_UNUSED(server)
    *err = QStringLiteral("this QODE was built without the web preview (Qt WebEngine)");
    return nullptr;
#else
    if (!(m_serverBar && m_serverBar->isAvailable()) && !(m_expoBar && m_expoBar->isAvailable())) {
        *err = QStringLiteral("this project has nothing to preview (no web dev server or Expo app)");
        return nullptr;
    }
    WebPreview *p = webPreview();
    if (!server.isEmpty() && server != p->currentTarget()) {
        showPreviewTarget(server, false);
        if (p->currentTarget() != server) {
            *err = QStringLiteral("the preview cannot show '%1'; see server_status for the ids").arg(server);
            return nullptr;
        }
    }
    if (!rightPanelShows(p))
        toggleWebPreview();
    DevServer *srv = p->currentServer();
    if (!srv || srv->state() != DevServer::State::Running) {
        *err = QStringLiteral("the preview shows %1, whose server is %2; start it with server_start (server: %1)").arg(p->currentTarget(), stateName(srv));
        return nullptr;
    }
    // Just shown: the page loads now.
    if (!waitFor([p] { return p->pageShown() && !p->isLoading(); }, 15000)) {
        *err = p->pageShown() ? QStringLiteral("the page is still loading after 15 s") : QStringLiteral("the page did not open in the preview");
        return nullptr;
    }
    return p;
#endif
}

// What every preview answer carries: where the page is, how it is laid out, and its console's errors since it loaded.
QJsonObject MainWindow::idePreviewState(WebPreview *p) const
{
    const QSize css = p->cssViewport();
    QString device = p->deviceName().isEmpty() ? QStringLiteral("fit (the panel's width)") : p->deviceName();
    if (p->landscape())
        device += QStringLiteral(", landscape");
    QJsonObject o{{"url", p->currentUrl().toString()}, {"title", p->pageTitle()}, {"device", device},
                  {"viewport", QStringLiteral("%1x%2").arg(css.width()).arg(css.height())}};
    int errors = 0, warnings = 0;
    QJsonArray firstErrors;
    for (const WebPreview::ConsoleEntry &e : p->console()) {
        errors += e.level == 2;
        warnings += e.level == 1;
        if (e.level == 2 && firstErrors.size() < 3)
            firstErrors.append(e.message.left(300) + (place(e).isEmpty() ? QString() : QStringLiteral(" (%1)").arg(place(e))));
    }
    o.insert("console", QJsonObject{{"errors", errors}, {"warnings", warnings}});
    // Which route (and file) serves the open page, so "this page" points at code.
    WebRoute route;
    QString file;
    if (p->currentRoute(&route, &file)) {
        QJsonObject r{{"pattern", route.path}, {"file", ideRelative(file)}};
        if (route.line > 0)
            r.insert("line", route.line);
        o.insert("route", r);
    }
    // The framework's error overlay (or a hydration error, or a crash) as the user sees it over the page.
    const WebPreview::PageError pe = p->pageError();
    if (!pe.isEmpty()) {
        QJsonObject e{{"title", pe.title}, {"message", pe.message.left(1500)}};
        if (!pe.details.isEmpty())
            e.insert("details", pe.details.left(2500));
        o.insert("page_error", e);
    }
    if (!firstErrors.isEmpty())
        o.insert("errors", firstErrors);
    // Requests of this page that failed: an API route answering 500 is invisible on the page itself.
    QJsonArray failed;
    int failedCount = 0;
    for (const WebPreview::NetworkEntry &e : p->network())
        if (e.serial > p->networkAtLoad() && e.failed()) {
            ++failedCount;
            if (failed.size() < 3)
                failed.append(requestLine(e, false));
        }
    if (failedCount) {
        o.insert("failed_requests", failed);
        if (failedCount > failed.size())
            o.insert("failed_requests_more", QStringLiteral("%1 in all; preview_network lists them").arg(failedCount));
    }
    return o;
}

QJsonObject MainWindow::idePreviewStatus() const
{
#ifndef QODE_HAS_WEBENGINE
    return error(QStringLiteral("this QODE was built without the web preview (Qt WebEngine)"));
#else
    if (!(m_serverBar && m_serverBar->isAvailable()) && !(m_expoBar && m_expoBar->isAvailable()))
        return error(QStringLiteral("this project has nothing to preview (no web dev server or Expo app)"));
    const bool shown = m_webPreview && rightPanelShows(m_webPreview);
    QJsonObject o{{"visible", shown}};
    if (!m_webPreview) {
        o.insert("note", QStringLiteral("the preview has not been opened since QODE started; show_panel web_preview or preview_screenshot opens it"));
        o.insert("summary", QStringLiteral("hidden"));
        return o;
    }
    WebPreview *p = m_webPreview;
    o.insert("shows", p->currentTarget()); // a server id (server_status)
    o.insert("server_state", stateName(p->currentServer()));
    if (p->pageShown()) {
        const QJsonObject page = idePreviewState(p);
        for (auto it = page.begin(); it != page.end(); ++it)
            o.insert(it.key(), it.value());
        o.insert("loading", p->isLoading());
    } else {
        o.insert("page", QStringLiteral("none (the server is not running)"));
    }
    if (!shown)
        o.insert("note", QStringLiteral("the panel is hidden; show_panel web_preview shows it (preview_screenshot does too)"));
    o.insert("summary", (shown ? QStringLiteral("shown") : QStringLiteral("hidden"))
                            + (p->pageShown() ? QStringLiteral(" · %1").arg(p->currentUrl().toString()) : QString()));
    return o;
#endif
}

QJsonObject MainWindow::idePreviewAction(const QString &action, const QJsonObject &args)
{
    QString err;
    WebPreview *p = idePreview(args.value("server").toString(), &err);
    if (!p)
        return error(err);

    if (action == QLatin1String("preview_screenshot")) {
        if (args.value("reload").toBool()) {
            const int loads = p->loadsFinished();
            p->reloadPage();
            waitFor([p, loads] { return p->loadsFinished() > loads && !p->isLoading(); }, 15000);
            pause(300); // scripts that run after load
        }
        const QImage image = p->capturePage(args.value("full_page").toBool(), &err);
        if (image.isNull())
            return error(err);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        QJsonObject o = idePreviewState(p);
        o.insert("picture", QStringLiteral("%1x%2").arg(image.width()).arg(image.height()));
        o.insert("image", QJsonObject{{"mimeType", "image/png"}, {"data", QString::fromLatin1(png.toBase64())}});
        return o;
    }

    if (action == QLatin1String("preview_console")) {
        const QString level = args.value("level").toString(QStringLiteral("warning"));
        const int minLevel = level == QLatin1String("all") ? 0 : level == QLatin1String("error") ? 2 : 1;
        const bool all = args.value("include_read").toBool();
        QJsonArray entries;
        int skipped = 0;
        for (const WebPreview::ConsoleEntry &e : p->console()) {
            if (e.level < minLevel || (!all && e.serial <= m_previewConsoleRead))
                continue;
            if (entries.size() >= 60) {
                ++skipped;
                continue;
            }
            QJsonObject row{{"level", levelName(e.level)}, {"message", e.message.left(1500)}};
            if (!place(e).isEmpty())
                row.insert("at", place(e));
            entries.append(row);
        }
        m_previewConsoleRead = p->consoleSerial();
        QJsonObject o = idePreviewState(p);
        o.remove("errors");
        o.insert("entries", entries);
        if (skipped)
            o.insert("more", skipped);
        if (entries.isEmpty())
            o.insert("note", all ? QStringLiteral("nothing at this level since the page loaded")
                                 : QStringLiteral("nothing new at this level since the last preview_console (include_read shows everything since the page loaded)"));
        return o;
    }

    if (action == QLatin1String("preview_network")) {
        const QString filter = args.value("filter").toString(QStringLiteral("problems"));
        const bool all = filter == QLatin1String("all");
        const bool includeRead = args.value("include_read").toBool();
        const QString contains = args.value("url_contains").toString();
        QJsonArray lines;
        int skipped = 0, failedCount = 0, slowCount = 0, total = 0;
        for (const WebPreview::NetworkEntry &e : p->network()) {
            if (!includeRead && e.serial <= m_previewNetworkRead)
                continue;
            if (!contains.isEmpty() && !e.url.contains(contains, Qt::CaseInsensitive))
                continue;
            const bool problem = e.failed() || e.slow || e.ms >= 1000;
            if (all ? toolingRequest(e) : !problem)
                continue;
            ++total;
            failedCount += e.failed();
            slowCount += !e.failed() && (e.slow || e.ms >= 1000);
            if (lines.size() >= 60) {
                ++skipped;
                continue;
            }
            lines.append(requestLine(e));
        }
        m_previewNetworkRead = p->networkSerial();
        QJsonObject o = idePreviewState(p);
        o.remove("failed_requests");
        o.remove("failed_requests_more");
        o.insert("requests", lines);
        if (skipped)
            o.insert("more", skipped);
        if (lines.isEmpty())
            o.insert("note", includeRead ? QStringLiteral("nothing recorded") : QStringLiteral("nothing new since the last preview_network (include_read shows the last 400 requests)"));
        o.insert("note_on_scope", QStringLiteral("fetch / XMLHttpRequest calls of the page (all of them with filter=all), resources that failed or took over 1 s, "
                                                 "and the page itself when it answered with an error status; server-side calls (server components, "
                                                 "API routes calling other services) are in server_log"));
        o.insert("summary", all ? QStringLiteral("%1 requests").arg(total)
                                : QStringLiteral("%1 failed, %2 slow").arg(failedCount).arg(slowCount));
        return o;
    }

    // preview_check_routes (AgentTools::checkRoutes runs the loop, so Stop works between pages):
    //  plan: the pages to load, each with a URL (a dynamic route takes a path the caller passed that it matches, else
    //        its params filled from the caller's values and the ones kept for this project), and those it cannot fill.
    //  page: one page: its HTTP status (a GET of its own, since a page load does not tell it in every Qt), then the
    //        page in the preview: the error overlay, a hydration error, console errors and failed requests.
    //  done: back to the page that was open, and the values that were passed kept for next time.
    if (action == QLatin1String("preview_routes_plan")) {
        const QList<WebRouteSet> sets = p->targetRoutes();
        if (sets.isEmpty())
            return error(QStringLiteral("QODE knows no routes for %1 (no file-based router, routes in code or HTML files found); open pages with preview_navigate instead").arg(p->currentTarget()));
        const QJsonObject kept = SettingsManager::instance().routeValues(p->currentTarget());
        QHash<QString, QString> values;
        const QJsonObject keptParams = kept.value("params").toObject();
        for (auto it = keptParams.begin(); it != keptParams.end(); ++it)
            values.insert(it.key(), it.value().toString());
        const QJsonObject given = args.value("params").toObject();
        for (auto it = given.begin(); it != given.end(); ++it)
            values.insert(it.key(), it.value().toVariant().toString());
        QStringList paths;
        for (const QJsonValue &v : args.value("paths").toArray())
            if (v.toString().startsWith(QLatin1Char('/')))
                paths << v.toString();
        const QJsonObject keptPaths = kept.value("paths").toObject();
        const QString include = args.value("include").toString();
        const int maxPages = qBound(1, args.value("max_pages").toInt(30), 100);
        QJsonArray pages, skipped;
        QSet<QString> seen, usedPaths;
        int over = 0;
        auto add = [&](const QString &pattern, const QString &url, const QString &file) {
            if (pages.size() >= maxPages) {
                ++over;
                return;
            }
            pages.append(QJsonObject{{"route", pattern}, {"url", url}, {"file", file}});
        };
        for (const WebRouteSet &set : sets)
            for (const WebRoute &r : set.routes) {
                if (r.kind != WebRoute::Kind::Page || seen.contains(r.path) || (!include.isEmpty() && !r.path.contains(include)))
                    continue;
                seen.insert(r.path);
                const QString file = r.line > 0 ? QStringLiteral("%1:%2").arg(r.file).arg(r.line) : r.file;
                const QList<WebRoutes::Param> ps = WebRoutes::params(r.path);
                if (ps.isEmpty()) {
                    add(r.path, r.path, file);
                    continue;
                }
                QString url;
                const QRegularExpression re = WebRoutes::regex(r.path);
                for (const QString &path : std::as_const(paths))
                    if (!usedPaths.contains(path) && re.match(QUrl(path).path()).hasMatch()) {
                        url = path;
                        usedPaths.insert(path);
                        break;
                    }
                if (url.isEmpty() && !keptPaths.value(r.path).toString().isEmpty())
                    url = keptPaths.value(r.path).toString();
                if (url.isEmpty())
                    url = WebRoutes::fill(r.path, values);
                if (url.isEmpty()) {
                    QStringList missing;
                    for (const WebRoutes::Param &prm : ps)
                        if (!prm.optional && values.value(prm.name).isEmpty())
                            missing << prm.name;
                    skipped.append(QStringLiteral("%1 (needs %2)").arg(r.path, missing.join(QStringLiteral(", "))));
                    continue;
                }
                add(r.path, url, file);
            }
        // Paths the caller passed that no listed route took: checked as they are. One that matches no page route at all
        // is marked: a single-page app answers 200 with its index.html to any URL, so it would look fine.
        for (const QString &path : std::as_const(paths)) {
            if (usedPaths.contains(path) || seen.contains(path))
                continue;
            bool known = false;
            for (const WebRouteSet &set : sets)
                for (const WebRoute &r : set.routes)
                    if (r.kind == WebRoute::Kind::Page && !known)
                        known = r.path == QUrl(path).path() || WebRoutes::regex(r.path).match(QUrl(path).path()).hasMatch();
            add(QString(), path, QString());
            if (!known && !pages.isEmpty() && pages.last().toObject().value("url").toString() == path) {
                QJsonObject last = pages.last().toObject();
                last.insert("unmatched", true);
                pages[pages.size() - 1] = last;
            }
        }
        QJsonObject o{{"pages", pages}, {"skipped", skipped}, {"original", p->currentUrl().toString()}};
        if (over)
            o.insert("over_limit", over);
        return o;
    }

    if (action == QLatin1String("preview_check_page")) {
        const QString path = args.value("url").toString();
        DevServer *srv = p->currentServer();
        if (!srv || path.isEmpty())
            return error(QStringLiteral("nothing to check"));
        const QUrl url = QUrl(srv->url()).resolved(QUrl(path));
        QJsonObject row{{"url", path}};
        // The status, from a request of our own (it also waits out the dev server's first compile of the page).
        {
            QNetworkAccessManager nam;
            QNetworkRequest req(url);
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            req.setRawHeader("Accept", "text/html,application/xhtml+xml");
            QElapsedTimer clock;
            clock.start();
            QNetworkReply *reply = nam.get(req);
            QEventLoop loop;
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QTimer::singleShot(60000, &loop, &QEventLoop::quit);
            loop.exec();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            row.insert("status", status);
            row.insert("ms", int(clock.elapsed()));
            if (!reply->isFinished())
                row.insert("status_note", QStringLiteral("no answer within 60 s"));
            else if (status == 0)
                row.insert("status_note", reply->errorString());
            const QString location = QString::fromUtf8(reply->rawHeader("Location"));
            if (status >= 300 && status < 400 && !location.isEmpty()) {
                const QUrl to = url.resolved(QUrl(location));
                row.insert("redirect", to.host() == url.host() ? to.path() + (to.hasQuery() ? QLatin1Char('?') + to.query() : QString()) : to.toString());
            }
            reply->abort();
            reply->deleteLater();
        }
        // The page as the preview shows it.
        const int loads = p->loadsFinished();
        p->navigateTo(path);
        if (!waitFor([p, loads] { return p->loadsFinished() > loads && !p->isLoading(); }, 30000))
            row.insert("load_note", QStringLiteral("the page did not finish loading within 30 s"));
        pause(500); // effects that run after load, hydration
        waitFor([p] { return p->evaluate(QStringLiteral("window.__qodeNetPending||0"), 1000, true).toInt() == 0; }, 4000);
        pause(300);
        p->checkPageError();
        pause(100);
        const WebPreview::PageError pe = p->pageError();
        if (!pe.isEmpty())
            row.insert("page_error", QJsonObject{{"title", pe.title}, {"message", pe.message.left(600)}});
        if (!p->hydrationError().isEmpty() && pe.title != QLatin1String("Hydration error"))
            row.insert("hydration", p->hydrationError().section(QLatin1Char('\n'), 0, 0).left(300));
        QJsonArray errors;
        int errorCount = 0, warningCount = 0;
        for (const WebPreview::ConsoleEntry &e : p->console()) {
            if (e.request)
                continue; // listed with the requests
            if (e.level == 2) {
                ++errorCount;
                if (errors.size() < 3)
                    errors.append(e.message.section(QLatin1Char('\n'), 0, 1).left(300) + (place(e).isEmpty() ? QString() : QStringLiteral(" (%1)").arg(place(e))));
            } else if (e.level == 1) {
                ++warningCount;
            }
        }
        if (errorCount) {
            row.insert("console_errors", errors);
            row.insert("console_error_count", errorCount);
        }
        if (warningCount)
            row.insert("console_warnings", warningCount);
        QJsonArray failed;
        int failedCount = 0;
        for (const WebPreview::NetworkEntry &e : p->network())
            if (e.serial > p->networkAtLoad() && e.failed() && e.kind != QLatin1String("document")) {
                ++failedCount;
                if (failed.size() < 3)
                    failed.append(requestLine(e, false));
            }
        if (failedCount) {
            row.insert("failed_requests", failed);
            row.insert("failed_request_count", failedCount);
        }
        if (p->currentUrl().path() != QUrl(path).path() && !row.contains("redirect"))
            row.insert("ended_at", p->currentUrl().path()); // a redirect in the page (a login guard)
        return row;
    }

    if (action == QLatin1String("preview_routes_done")) {
        const QString original = args.value("original").toString();
        if (!original.isEmpty() && original != p->currentUrl().toString()) {
            const int loads = p->loadsFinished();
            p->navigateTo(original);
            waitFor([p, loads] { return p->loadsFinished() > loads && !p->isLoading(); }, 15000);
        }
        // What the caller passed, kept for the next check and the route form.
        const QJsonObject given = args.value("params").toObject();
        const QJsonObject paths = args.value("paths").toObject();
        if (!given.isEmpty() || !paths.isEmpty()) {
            QJsonObject kept = SettingsManager::instance().routeValues(p->currentTarget());
            QJsonObject params = kept.value("params").toObject(), keptPaths = kept.value("paths").toObject();
            for (auto it = given.begin(); it != given.end(); ++it)
                params.insert(it.key(), it.value().toVariant().toString());
            for (auto it = paths.begin(); it != paths.end(); ++it)
                keptPaths.insert(it.key(), it.value());
            if (!params.isEmpty())
                kept.insert("params", params);
            if (!keptPaths.isEmpty())
                kept.insert("paths", keptPaths);
            SettingsManager::instance().setRouteValues(p->currentTarget(), kept);
        }
        return QJsonObject{{"ok", true}};
    }

    if (action == QLatin1String("preview_viewport")) {
        const QString d = args.value("device").toString();
        const WebPreview::Device device = d == QLatin1String("phone") ? WebPreview::Device::Phone
                                        : d == QLatin1String("tablet") ? WebPreview::Device::Tablet
                                        : d == QLatin1String("desktop") ? WebPreview::Device::Desktop
                                                                        : WebPreview::Device::Fit;
        p->setDeviceMode(device, args.value("landscape").toBool(), args.value("phone_os").toString() == QLatin1String("android"));
        pause(400); // media queries and the page's own resize handlers
        QJsonObject o = idePreviewState(p);
        if (p->mobileTarget() && device != WebPreview::Device::Phone)
            o.insert("note", QStringLiteral("an Expo app is only shown on a phone"));
        o.insert("summary", QStringLiteral("%1 %2").arg(o.value("device").toString(), o.value("viewport").toString()));
        return o;
    }

    if (action == QLatin1String("preview_navigate")) {
        const QString what = args.value("action").toString();
        const QString path = args.value("path").toString().trimmed();
        const int loads = p->loadsFinished();
        if (what == QLatin1String("reload")) {
            p->reloadPage();
        } else if (what == QLatin1String("back")) {
            p->goBack();
        } else {
            if (path.isEmpty())
                return error(QStringLiteral("pass path (a route like /about) or action reload / back"));
            const QUrl url(path);
            if (path.contains(QLatin1String("://")) && url.host() != QLatin1String("localhost") && url.host() != QLatin1String("127.0.0.1"))
                return error(QStringLiteral("the preview only opens the dev server's pages; pass a path like /about"));
            p->navigateTo(path);
        }
        const bool loaded = waitFor([p, loads] { return p->loadsFinished() > loads && !p->isLoading(); }, 15000);
        pause(300);
        QJsonObject o = idePreviewState(p);
        if (!loaded)
            o.insert("note", QStringLiteral("no page load finished within 15 s (a client-side route change does not reload the page)"));
        o.insert("summary", p->currentUrl().path().isEmpty() ? QStringLiteral("/") : p->currentUrl().path());
        return o;
    }
    if (action == QLatin1String("preview_snapshot")) {
        static const QString js = [] {
            QFile f(QStringLiteral(":/preview/snapshot.js"));
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
        }();
        const QJsonObject opts{{"selector", args.value("selector").toString()}, {"interactiveOnly", args.value("interactive_only").toBool()},
                               {"maxChars", qBound(2000, args.value("max_chars").toInt(12000), 40000)}};
        bool timedOut = false;
        const QString script = js + QStringLiteral("(%1)").arg(QString::fromUtf8(QJsonDocument(opts).toJson(QJsonDocument::Compact)));
        const QJsonObject r = QJsonDocument::fromJson(p->evaluate(script, 8000, false, &timedOut).toString().toUtf8()).object();
        if (timedOut)
            return error(QStringLiteral("the page did not answer within 8 s"));
        if (r.isEmpty())
            return error(QStringLiteral("the outline could not be read from this page"));
        if (r.contains("error"))
            return error(r.value("error").toString());
        QJsonObject o = idePreviewState(p);
        o.insert("snapshot", r.value("snapshot").toString());
        o.insert("refs", r.value("refs"));
        if (r.value("truncated").toBool())
            o.insert("truncated", QStringLiteral("cut at max_chars; pass selector (e.g. main, form, [role=dialog]) or interactive_only for the rest"));
        o.insert("scroll", QStringLiteral("at %1 of %2 px").arg(r.value("scroll").toInt()).arg(r.value("height").toInt()));
        o.insert("ref_labels", r.value("labels")); // taken out by AgentTools for the approval dialogs
        m_snapshotLoad = p->loadsFinished();
        o.insert("summary", QStringLiteral("%1 lines, %2 refs").arg(r.value("snapshot").toString().count(QLatin1Char('\n')) + 1).arg(r.value("refs").toInt()));
        return o;
    }

    if (action == QLatin1String("preview_click") || action == QLatin1String("preview_type")) {
        const QString selector = args.value("selector").toString();
        const QString ref = args.value("ref").toString().trimmed();
        if (selector.trimmed().isEmpty() && ref.isEmpty())
            return error(QStringLiteral("pass ref (from preview_snapshot) or a CSS selector"));
        // Refs count from e1 again in each document, so one from before a page load could name another element.
        if (!ref.isEmpty() && p->loadsFinished() != m_snapshotLoad)
            return error(QStringLiteral("ref %1 is from before the page loaded again: take preview_snapshot again").arg(ref));
        const bool click = action == QLatin1String("preview_click");
        // In an isolated world (same DOM, the page's listeners fire), the one preview_snapshot keeps its refs in. A click
        // sends the pointer and mouse events before click(), since menus and popovers (Radix, Headless UI) open on
        // pointerdown. Typing goes through the native value setter and input / change events, so frameworks that track
        // the value (React) see it; a <select> takes the option whose text or value matches.
        const QString script = QStringLiteral(
            "(function(){const ref=%6;let el;"
            "if(ref){const s=window.__qodeSnap;const w=s&&s.refs.get(ref);el=w&&w.deref();"
            "if(!el)return JSON.stringify({found:false,stale:true});if(!el.isConnected)return JSON.stringify({found:false,gone:true});}"
            "else el=document.querySelector(%1);"
            "if(!el)return JSON.stringify({found:false});"
            "el.scrollIntoView({block:'center'});"
            "const what=el.tagName.toLowerCase()+(el.id?'#'+el.id:'')+' '+JSON.stringify((el.innerText||el.placeholder||el.getAttribute('aria-label')||(el.labels&&el.labels.length?el.labels[0].innerText:'')||el.name||'').trim().slice(0,60));"
            "if(%2){const r=el.getBoundingClientRect();const x=r.left+r.width/2,y=r.top+r.height/2;"
            "const m={bubbles:true,cancelable:true,composed:true,clientX:x,clientY:y,button:0,view:window};"
            "const p=Object.assign({pointerId:1,pointerType:'mouse',isPrimary:true},m);"
            "el.dispatchEvent(new PointerEvent('pointerdown',p));el.dispatchEvent(new MouseEvent('mousedown',m));"
            "if(el.focus)el.focus();"
            "el.dispatchEvent(new PointerEvent('pointerup',p));el.dispatchEvent(new MouseEvent('mouseup',m));"
            "el.click();return JSON.stringify({found:true,what});}"
            "el.focus();const text=%3;"
            "if(el.tagName==='SELECT'){const want=text.trim().toLowerCase();"
            "const o=Array.from(el.options).find(o=>o.value.toLowerCase()===want||o.textContent.trim().toLowerCase()===want);"
            "if(!o)return JSON.stringify({found:true,what,error:'a list without the option '+JSON.stringify(text)+' (it has '+Array.from(el.options).map(o=>o.textContent.trim()).slice(0,12).join(', ')+')'});"
            "Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value').set.call(el,o.value);"
            "el.dispatchEvent(new Event('input',{bubbles:true}));el.dispatchEvent(new Event('change',{bubbles:true}));"
            "return JSON.stringify({found:true,what,value:o.textContent.trim()});}"
            "const proto=el.tagName==='TEXTAREA'?HTMLTextAreaElement.prototype:HTMLInputElement.prototype;"
            "const set=Object.getOwnPropertyDescriptor(proto,'value');"
            "const value=(%4?'':(el.value||''))+text;"
            "if(set&&set.set&&('value' in el)&&(el.tagName==='INPUT'||el.tagName==='TEXTAREA'))set.set.call(el,value);else if(el.isContentEditable)el.textContent=value;else return JSON.stringify({found:true,what,error:'not a text field'});"
            "el.dispatchEvent(new Event('input',{bubbles:true}));el.dispatchEvent(new Event('change',{bubbles:true}));"
            "if(%5){const o={key:'Enter',code:'Enter',keyCode:13,which:13,bubbles:true,cancelable:true};"
            "const go=el.dispatchEvent(new KeyboardEvent('keydown',o));el.dispatchEvent(new KeyboardEvent('keyup',o));"
            "if(go&&el.form){if(el.form.requestSubmit)el.form.requestSubmit();else el.form.submit();}}"
            "return JSON.stringify({found:true,what,value:String(el.value===undefined?el.textContent:el.value).slice(0,200)});})()")
                                   .arg(jsString(selector), QLatin1String(click ? "true" : "false"), jsString(args.value("text").toString()),
                                        QLatin1String(args.value("append").toBool() ? "false" : "true"), QLatin1String(args.value("submit").toBool() ? "true" : "false"),
                                        jsString(ref));
        const int loads = p->loadsFinished();
        const int netBefore = p->networkSerial();
        bool timedOut = false;
        const QJsonObject r = QJsonDocument::fromJson(p->evaluate(script, 5000, false, &timedOut).toString().toUtf8()).object();
        if (timedOut)
            return error(QStringLiteral("the page did not answer within 5 s"));
        if (r.value("stale").toBool())
            return error(QStringLiteral("ref %1 is not from this page (it reloaded or navigated since the snapshot): take preview_snapshot again").arg(ref));
        if (r.value("gone").toBool())
            return error(QStringLiteral("the element of ref %1 is no longer in the page (it re-rendered): take preview_snapshot again").arg(ref));
        if (!r.value("found").toBool())
            return error(QStringLiteral("no element matches '%1'").arg(selector));
        if (r.contains("error"))
            return error(QStringLiteral("%1 is %2").arg(r.value("what").toString(), r.value("error").toString()));
        pause(600); // handlers, transitions, a navigation starting
        if (p->isLoading() || p->loadsFinished() > loads)
            waitFor([p] { return !p->isLoading(); }, 15000);
        // What the action asked of the server: wait until the page's fetch / XHR calls have answered (5 s at most).
        const bool settled = waitFor([p] { return p->evaluate(QStringLiteral("window.__qodeNetPending||0"), 1000, true).toInt() == 0; }, 5000);
        QJsonObject o = idePreviewState(p);
        QJsonArray requests;
        for (const WebPreview::NetworkEntry &e : p->network())
            if (e.serial > netBefore && !toolingRequest(e) && requests.size() < 10)
                requests.append(requestLine(e, false));
        if (!requests.isEmpty())
            o.insert("requests", requests);
        if (!settled)
            o.insert("requests_pending", QStringLiteral("requests were still running after 5 s; preview_network shows them once they answer"));
        o.insert(click ? "clicked" : "typed_into", r.value("what").toString());
        if (!click)
            o.insert("value_now", r.value("value").toString());
        o.insert("summary", r.value("what").toString());
        return o;
    }

    if (action == QLatin1String("preview_eval")) {
        const QString code = args.value("code").toString();
        if (code.trimmed().isEmpty())
            return error(QStringLiteral("pass code"));
        // Indirect eval runs statements as well as expressions in the page's global scope; a promise is awaited. The
        // result is stored under a key of its own and polled, so a slow promise never blocks the window.
        static int counter = 0;
        const QString key = QStringLiteral("__qodeEval%1").arg(++counter);
        const QString start = QStringLiteral(
            "(function(){const k=%1;window[k]=null;"
            "Promise.resolve().then(()=>(0,eval)(%2)).then(v=>{let s;try{s=JSON.stringify(v===undefined?null:v);}catch(e){s=undefined;}"
            "if(s===undefined)s=JSON.stringify(String(v));window[k]={ok:true,value:s};},"
            "e=>{window[k]={ok:false,error:String(e&&e.stack||e)};});return true;})()")
                                  .arg(jsString(key), jsString(code));
        bool timedOut = false;
        p->evaluate(start, 5000, true, &timedOut);
        if (timedOut)
            return error(QStringLiteral("the page did not answer within 5 s"));
        QJsonObject result;
        const int seconds = qBound(1, args.value("timeout_seconds").toInt(10), 60);
        waitFor([&] {
            const QString got = p->evaluate(QStringLiteral("JSON.stringify(window[%1]||null)").arg(jsString(key)), 2000, true).toString();
            result = QJsonDocument::fromJson(got.toUtf8()).object();
            return !result.isEmpty();
        }, seconds * 1000);
        p->evaluate(QStringLiteral("delete window[%1]").arg(jsString(key)), 1000, true);
        if (result.isEmpty())
            return error(QStringLiteral("no result within %1 s (a promise that never settles?)").arg(seconds));
        if (!result.value("ok").toBool())
            return error(QStringLiteral("it threw: %1").arg(result.value("error").toString().left(2000)));
        QString value = result.value("value").toString();
        const int size = value.size();
        if (size > 8000)
            value = value.left(8000);
        QJsonObject o = idePreviewState(p);
        o.insert("value", value); // JSON text
        if (size > 8000)
            o.insert("clipped", QStringLiteral("the first 8000 of %1 characters").arg(size));
        o.insert("summary", value.simplified().left(60));
        return o;
    }
    return error(QStringLiteral("unknown preview action '%1'").arg(action));
}

// The chat's check of a web dev server after its edits (AgentTools::beginRound / startDevCheck / finishDevCheck).
//  marks: every running web / Expo server's output count and the preview's console serial, before a round's edits.
//  mark:  the running server whose folder holds one of `files` (the deepest), with the same counts.
//  read:  what `server` printed since `mark`, how long it has been quiet, and, when the preview shows its page, the
//         error the page shows and its console errors newer than `console`.
QJsonObject MainWindow::ideWebCheck(const QJsonObject &args)
{
    const QString phase = args.value("phase").toString();
    const QVector<IdeServer> servers = ideServers();
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    auto running = [](const IdeServer &s) { return s.server && s.server->state() == DevServer::State::Running; };
    auto consoleSerial = [this](const QString &id) {
#ifdef QODE_HAS_WEBENGINE
        if (m_webPreview && m_webPreview->currentTarget() == id && m_webPreview->pageShown())
            return m_webPreview->consoleSerial();
#else
        Q_UNUSED(id)
#endif
        return -1;
    };
    auto marks = [&](const IdeServer &s) {
        return QJsonObject{{"mark", double(s.server->outputTotal())}, {"console", consoleSerial(s.id)}};
    };
    if (phase == QLatin1String("marks")) {
        QJsonObject out;
        for (const IdeServer &s : servers)
            if ((s.id == QLatin1String("web") || s.id.startsWith(QLatin1String("expo:"))) && running(s))
                out.insert(s.id, marks(s));
        return QJsonObject{{"servers", out}};
    }
    if (phase == QLatin1String("mark")) {
        const IdeServer *best = nullptr;
        int bestLength = -1;
        for (const IdeServer &s : servers) {
            if (!(s.id == QLatin1String("web") || s.id.startsWith(QLatin1String("expo:"))) || !running(s) || root.isEmpty())
                continue;
            const QString dir = s.folder.isEmpty() ? root : QDir(root).filePath(s.folder);
            for (const QJsonValue &f : args.value("files").toArray())
                if (Platform::isUnder(f.toString(), dir) && int(dir.size()) > bestLength) {
                    best = &s;
                    bestLength = int(dir.size());
                }
        }
        if (!best)
            return {};
        QJsonObject o = marks(*best);
        o.insert("server", best->id);
        return o;
    }
    // read
    QString err;
    const IdeServer *s = ideFindServer(servers, args.value("server").toString(), &err);
    if (!s)
        return error(err);
    if (!s->server)
        return error(QStringLiteral("%1 is not running").arg(s->id));
    QString output = s->server->outputSince(qint64(args.value("mark").toDouble()));
    if (output.size() > 20000)
        output = output.right(20000);
    const qint64 last = s->server->lastOutputAt();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject o{{"output", output}, {"quiet_ms", last > 0 ? double(now - last) : 1e9}, {"state", stateName(s->server)}, {"page_shown", false}};
#ifdef QODE_HAS_WEBENGINE
    WebPreview *p = m_webPreview;
    if (p && p->currentTarget() == s->id && p->pageShown()) {
        p->checkPageError(); // the overlay is polled; ask now so the next read is current
        o.insert("page_shown", true);
        o.insert("loading", p->isLoading());
        o.insert("url", p->currentUrl().toString());
        const WebPreview::PageError pe = p->pageError();
        if (!pe.isEmpty()) {
            QJsonObject e{{"title", pe.title}, {"message", pe.message.left(1500)}};
            if (!pe.details.isEmpty())
                e.insert("details", pe.details.left(2500));
            o.insert("page_error", e);
        }
        const int since = args.value("console").toInt(-1);
        QJsonArray errors;
        for (const WebPreview::ConsoleEntry &e : p->console())
            if (e.level == 2 && e.serial > since && errors.size() < 5)
                errors.append(e.message.left(500) + (place(e).isEmpty() ? QString() : QStringLiteral(" (%1)").arg(place(e))));
        if (!errors.isEmpty())
            o.insert("console_errors", errors);
    }
#endif
    return o;
}
