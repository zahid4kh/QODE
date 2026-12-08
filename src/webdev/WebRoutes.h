#pragma once

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

// One route of a web app, as the preview's route list shows it.
struct WebRoute
{
    enum class Kind { Page, Api, File }; // File: /sitemap.xml, /robots.txt, /rss.xml (generated, not a page)
    // The URL path in one notation for every framework: "/blog/[slug]", "/[[lang]]/about", "/docs/[...slug]",
    // "/docs/[[...slug]]" (optional catch-all), "/files/[name].[ext]" (params inside a segment).
    QString path;
    QString file;       // relative to the app folder
    int line = 0;       // 1-based for a route declared in code, 0 for a file route
    Kind kind = Kind::Page;
    QStringList groups; // route groups / pathless layouts the file sits in: "(marketing)", "_auth"
};

// The routes one router declares: Next.js can have an App Router and a Pages Router side by side.
struct WebRouteSet
{
    QString source; // "Next.js App Router", "SvelteKit", "React Router (in code)", "HTML files"
    QString where;  // "src/app", "app/routes.ts", or the files the code routes are in
    bool fromCode = false;
    QList<WebRoute> routes; // "/" first, then segment by segment (static before dynamic); pages, then API, then files
};

// Finds a JavaScript / TypeScript web app's routes without running anything. Qt Core only.
//  - File-based routing: Next.js (app/ and pages/, src/ or not, basePath), Nuxt (pages/ or app/pages/, server/api),
//    SvelteKit (src/routes), Astro (src/pages, base), Remix / React Router framework mode (app/routes.ts and the flat
//    routes folder), TanStack Router / Start (createFileRoute ids), SolidStart, Qwik City, Gatsby.
//  - Routes declared in code, for single-page apps on Vite / CRA / Angular / Vue CLI / webpack: JSX <Route path>
//    (nested routes joined), route objects ({ path, children }: React Router data routers, Vue Router, Angular,
//    TanStack code routes) in files that use a router.
//  - Otherwise the HTML files a static server or Vite serves.
namespace WebRoutes {
QList<WebRouteSet> scan(const QString &appDir);

// "/blog/[slug]" as a regular expression for the URL paths it stands for (a trailing slash allowed).
QRegularExpression regex(const QString &path);
struct Param
{
    QString name;
    bool optional = false; // [[name]], [[...name]]
    bool rest = false;     // [...name]: segments separated by /
};
QList<Param> params(const QString &path);
// The URL path with each param's value put in (catch-alls split at /, each part percent-encoded); an empty optional
// segment is left out. Empty when a required value is missing.
QString fill(const QString &path, const QHash<QString, QString> &values);
// The route a URL path is served by: one written exactly like it first, else the first whose pattern matches (the
// sets' order puts static segments before dynamic ones). nullptr when none does; `set` gets the route's set.
const WebRoute *match(const QList<WebRouteSet> &sets, const QString &urlPath, const WebRouteSet **set = nullptr);
// JavaScript / TypeScript source with its comments blanked out (newlines kept, strings left alone), so offsets and
// lines stay right and "//" in a URL survives.
QString blankComments(const QString &text);
}
