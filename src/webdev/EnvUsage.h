#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// The environment variables a JavaScript / TypeScript web app reads (process.env.X, process.env["X"],
// import.meta.env.X, destructuring from either, SvelteKit's $env/static imports), compared with the .env files the dev
// server loads. Only names are read and reported, never values. Qt Core only.
struct EnvReport
{
    struct Place
    {
        QString file; // relative to the app folder
        int line = 0;
    };
    struct Var
    {
        QString name;
        QList<Place> places; // the first few uses
        int uses = 0;
        bool optional = false;  // every use has a fallback or a check (X || "...", X ?? ..., if (X), X ? a : b)
        QStringList listedIn;   // .env files that are not loaded in development but name it (.env.example, .env.production)
        QString why;            // not exposed: why the browser code gets undefined
    };
    QList<Var> missing;      // read in the code, set in no .env file loaded in development and not in QODE's environment
    QList<Var> notExposed;   // read in browser code without the prefix the framework needs there, so it is undefined
    QStringList devFiles;    // the .env files loaded in development that exist
    int names = 0;           // distinct names read in the code (built-ins left out)
    int filesScanned = 0;
    bool truncated = false;  // stopped at the file limit
};

namespace EnvUsage {
// `framework` is WebProject::framework ("Next.js", "Vite" ...): it decides which prefix browser code needs.
EnvReport scan(const QString &appDir, const QString &framework);
// The .env files a dev server reads, in the order they are loaded (later ones win).
QStringList devFileNames();
// The variable names set in one .env file.
QStringList namesIn(const QString &path);
}
