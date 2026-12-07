// MainWindow's side of the chat's web_project_info (group "servers"): the web app QODE's dev server bar runs, at a
// glance - package.json, framework and the versions installed, whether the dependencies are installed, the config files
// that shape it, the dev server, the web language servers and the preview - plus what to do next, so the chat and
// Claude Code start from the same facts the user sees in the toolbar.
#include "MainWindow.h"

#include "lsp/LspManager.h"
#include "project/ProjectManager.h"
#include "webdev/DevServer.h"
#include "webdev/DevServerBar.h"
#include "webdev/WebProject.h"
#include "webdev/WebRoutes.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace {
QJsonObject readJson(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

// The version npm installed for `package` (node_modules/<package>/package.json), "" when it is not installed.
QString installedVersion(const QString &dir, const QString &package)
{
    return readJson(QDir(dir).filePath(QStringLiteral("node_modules/%1/package.json").arg(package))).value("version").toString();
}

// The lockfile in `dir` and the manager it belongs to.
QString lockfile(const QString &dir)
{
    for (const QString &name : {QStringLiteral("bun.lock"), QStringLiteral("bun.lockb"), QStringLiteral("pnpm-lock.yaml"), QStringLiteral("yarn.lock"),
                                QStringLiteral("package-lock.json")})
        if (QFileInfo::exists(QDir(dir).filePath(name)))
            return name;
    return {};
}

QString lspStatus(LspManager::Status s)
{
    switch (s) {
    case LspManager::Status::Running: return QStringLiteral("running");
    case LspManager::Status::Starting: return QStringLiteral("starting");
    case LspManager::Status::NotFound: return QStringLiteral("not installed");
    case LspManager::Status::Crashed: return QStringLiteral("crashed");
    default: return QStringLiteral("installed, idle (starts when a matching file is open)");
    }
}
} // namespace

QJsonObject MainWindow::ideWebProject()
{
    if (!m_serverBar || !m_serverBar->isAvailable())
        return QJsonObject{{"error", "this project has no web app QODE can run (no package.json with a dev / start script)"}};
    const QString root = m_projects->root();
    const QString dir = m_serverBar->workDir();
    const WebProject &web = m_serverBar->project();
    const QJsonObject pkg = readJson(QDir(dir).filePath(QStringLiteral("package.json")));

    QJsonObject o;
    const QString rel = QDir(root).relativeFilePath(dir);
    o.insert("folder", rel == QLatin1String(".") ? QStringLiteral(".") : rel);
    if (!pkg.value("name").toString().isEmpty())
        o.insert("name", pkg.value("name"));
    o.insert("framework", web.framework.isEmpty() ? QStringLiteral("unknown (a plain Node.js script)") : web.framework);

    // What package.json asks for, and what is installed.
    const QJsonObject deps = pkg.value("dependencies").toObject(), dev = pkg.value("devDependencies").toObject();
    const bool installed = QFileInfo(QDir(dir).filePath(QStringLiteral("node_modules"))).isDir();
    static const QStringList kKey{"next", "react", "react-dom", "vue", "svelte", "@sveltejs/kit", "nuxt", "astro", "vite", "@angular/core",
                                  "typescript", "tailwindcss", "eslint", "shadcn", "@base-ui/react", "radix-ui", "prisma", "drizzle-orm"};
    QJsonObject versions;
    for (const QString &p : kKey) {
        const QString wanted = deps.value(p).toString(dev.value(p).toString());
        if (wanted.isEmpty())
            continue;
        const QString have = installed ? installedVersion(dir, p) : QString();
        versions.insert(p, have.isEmpty() ? QStringLiteral("%1 (not installed)").arg(wanted) : have);
    }
    if (!versions.isEmpty())
        o.insert("versions", versions);
    o.insert("dependency_count", int(deps.size() + dev.size()));

    const QString lock = lockfile(dir);
    o.insert("package_manager", m_serverBar->manager());
    o.insert("lockfile", lock.isEmpty() ? QStringLiteral("none") : lock);
    o.insert("dependencies_installed", installed);
    o.insert("scripts", pkg.value("scripts").toObject());

    // The files that shape the app (names only; .env values are secrets).
    QStringList config;
    for (const QString &f : {QStringLiteral("next.config.ts"), QStringLiteral("next.config.mjs"), QStringLiteral("next.config.js"),
                             QStringLiteral("vite.config.ts"), QStringLiteral("vite.config.js"), QStringLiteral("nuxt.config.ts"),
                             QStringLiteral("svelte.config.js"), QStringLiteral("astro.config.mjs"), QStringLiteral("tsconfig.json"),
                             QStringLiteral("components.json"), QStringLiteral("tailwind.config.ts"), QStringLiteral("tailwind.config.js"),
                             QStringLiteral("postcss.config.mjs"), QStringLiteral("eslint.config.mjs"), QStringLiteral("eslint.config.js"),
                             QStringLiteral("middleware.ts"), QStringLiteral("src/middleware.ts"), QStringLiteral("proxy.ts"),
                             QStringLiteral("src/proxy.ts"), QStringLiteral("AGENTS.md")})
        if (QFileInfo::exists(QDir(dir).filePath(f)))
            config << f;
    if (!config.isEmpty())
        o.insert("config_files", QJsonArray::fromStringList(config));
    QStringList envFiles = QDir(dir).entryList({QStringLiteral(".env*")}, QDir::Files | QDir::Hidden);
    if (!envFiles.isEmpty())
        o.insert("env_files", QJsonArray::fromStringList(envFiles));
    // The routes, as the preview's route list shows them.
    QJsonArray routes;
    int routeCount = 0;
    for (const WebRouteSet &set : WebRoutes::scan(dir)) {
        QJsonObject r{{"router", set.source}};
        if (!set.where.isEmpty())
            r.insert(set.fromCode ? "declared_in" : "folder", set.where);
        QJsonArray pages, api, files;
        for (const WebRoute &route : set.routes) {
            QJsonArray &list = route.kind == WebRoute::Kind::Api ? api : route.kind == WebRoute::Kind::File ? files : pages;
            if (list.size() < 150)
                list.append(QStringLiteral("%1  <- %2%3").arg(route.path, route.file, route.line > 0 ? QStringLiteral(":%1").arg(route.line) : QString()));
            ++routeCount;
        }
        r.insert("pages", pages);
        if (!api.isEmpty())
            r.insert("api_routes", api);
        if (!files.isEmpty())
            r.insert("files", files);
        routes.append(r);
    }
    if (!routes.isEmpty()) {
        o.insert("routes", routes);
        o.insert("routes_note", QStringLiteral("Read from the files without running the app. [id] is a dynamic segment, [[id]] an optional one, "
                                               "[...rest] a catch-all, [[...rest]] an optional catch-all; groups and layouts that are not part of "
                                               "the URL are left out. Open a page with preview_navigate and a real value for each segment."));
    }
    const QStringList caches = web.cacheDirs(dir);
    if (!caches.isEmpty())
        o.insert("dev_caches", QJsonArray::fromStringList(caches));

    // The dev server, as server_status reports it.
    QJsonObject server;
    for (const IdeServer &s : ideServers())
        if (s.id == QLatin1String("web"))
            server = ideServerInfo(s);
    server.remove("starts");
    o.insert("dev_server", server);
    const QString state = server.value("state").toString();

    // The web language servers: what the editor (and get_diagnostics) can report.
    static const QStringList kWebServers{"typescript", "css", "tailwindcss", "eslint", "html", "json"};
    QJsonObject servers;
    QStringList missing;
    for (const LspManager::ServerState &st : m_lsp->servers()) {
        if (!kWebServers.contains(st.id))
            continue;
        if (st.id == QLatin1String("tailwindcss") && !versions.contains(QStringLiteral("tailwindcss")))
            continue;
        if (st.id == QLatin1String("eslint") && !versions.contains(QStringLiteral("eslint")))
            continue;
        servers.insert(st.id, lspStatus(st.status));
        if (st.status == LspManager::Status::NotFound)
            missing << st.id;
    }
    o.insert("language_servers", servers);

#ifdef QODE_HAS_WEBENGINE
    const QJsonObject preview = idePreviewStatus();
    QJsonObject p{{"visible", preview.value("visible")}};
    if (preview.contains("url"))
        p.insert("url", preview.value("url"));
    if (preview.value("console").toObject().value("errors").toInt() > 0)
        p.insert("console_errors", preview.value("console").toObject().value("errors"));
    o.insert("preview", p);
#else
    o.insert("preview", QStringLiteral("not available in this build of QODE (no Qt WebEngine)"));
#endif

    // What to do next, most pressing first.
    QJsonArray next;
    const QString pm = o.value("package_manager").toString();
    if (!installed)
        next.append(QStringLiteral("The dependencies are not installed (no node_modules): the server cannot start. Offer to run `%1 install` (run_command, in %2), or check terminal_output if an install is already running there.")
                        .arg(pm, o.value("folder").toString()));
    else if (!versions.isEmpty() && std::any_of(versions.begin(), versions.end(), [](const QJsonValue &v) { return v.toString().endsWith(QLatin1String("(not installed)")); }))
        next.append(QStringLiteral("package.json lists packages that are not installed (added since the last install): run `%1 install`, then restart the server.").arg(pm));
    if (state == QLatin1String("failed"))
        next.append(QStringLiteral("The dev server failed: read server_log, fix the cause, then server_restart. If the error stays after the fix (stale build output), use server_restart with clean=true."));
    else if (state == QLatin1String("stopped") && installed)
        next.append(QStringLiteral("The dev server is stopped. When the user wants to see or try the app, offer to start it (server_start); do not start it unasked."));
    else if (state == QLatin1String("running"))
        next.append(QStringLiteral("The dev server is running at %1 with hot reload: saved edits show up by themselves. Look at the page with preview_screenshot.").arg(server.value("url").toString()));
    if (!missing.isEmpty())
        next.append(QStringLiteral("Not installed: %1 language server(s). Without them there is no type checking or completion in the editor and get_diagnostics reports nothing for these files. Offer to set them up (install_language_server typescript sets up all web servers at once).")
                        .arg(missing.join(QStringLiteral(", "))));
    o.insert("next_steps", next);
    o.insert("summary", QStringLiteral("%1, server %2%3, %4 route(s)").arg(web.framework.isEmpty() ? QStringLiteral("web app") : web.framework, state.isEmpty() ? QStringLiteral("stopped") : state,
                                                             installed ? QString() : QStringLiteral(", dependencies not installed")).arg(routeCount));
    return o;
}
