#include "EnvUsage.h"

#include "filesystem/FileManager.h"
#include "webdev/WebRoutes.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {

constexpr int kMaxFiles = 5000;
constexpr qint64 kMaxFileSize = 1024 * 1024;
constexpr int kMaxPlaces = 3;

const QStringList &sourceSuffixes()
{
    static const QStringList s{"js", "jsx", "ts", "tsx", "mjs", "cjs", "mts", "cts", "vue", "svelte", "astro"};
    return s;
}

// Folders that hold no source of the app: dependencies, build output, caches.
bool skippedDir(const QString &name)
{
    static const QSet<QString> skip{"node_modules", "dist", "build", "out", "coverage", "public", "static", "vendor", "android", "ios", "target"};
    return name.startsWith(QLatin1Char('.')) || skip.contains(name);
}

// Names the framework or the dev server sets by itself.
bool builtIn(const QString &name)
{
    static const QSet<QString> names{"NODE_ENV", "NEXT_RUNTIME", "NEXT_PHASE", "NEXT_DEPLOYMENT_ID", "MODE", "DEV", "PROD", "SSR",
                                     "BASE_URL", "SITE", "ASSETS_PREFIX", "PORT", "HOST", "HOSTNAME", "CI", "TZ", "PWD", "HOME", "PATH",
                                     "USER", "SHELL", "TMPDIR", "TEMP", "TMP", "LANG", "TERM", "PUBLIC_URL", "FAST_REFRESH", "TURBOPACK",
                                     "VITEST", "JEST_WORKER_ID", "PYTHONUNBUFFERED", "EXPO_OS", "EXPO_ROUTER_APP_ROOT", "EXPO_ROUTER_IMPORT_MODE"};
    return names.contains(name) || name.startsWith(QLatin1String("npm_")) || name.startsWith(QLatin1String("__NEXT"))
           || name.startsWith(QLatin1String("VERCEL")) || name.startsWith(QLatin1String("NEXT_PUBLIC_VERCEL"))
           || name.startsWith(QLatin1String("NETLIFY"));
}

struct Use
{
    QString file;
    int line = 0;
    bool optional = false;
    QString unexposed; // why browser code gets undefined, "" when it is fine
};

// What follows or precedes the read makes it a check or gives it a fallback: X || "x", X ?? y, X ? a : b, X && f(),
// X === "true", !X, typeof X, if (X).
bool optionalUse(const QString &t, int start, int end)
{
    int i = end;
    while (i < t.size() && (t.at(i) == QLatin1Char(' ') || t.at(i) == QLatin1Char('\t') || t.at(i) == QLatin1Char('\n')))
        ++i;
    const QStringView after = QStringView(t).mid(i, 3);
    if (after.startsWith(QLatin1String("||")) || after.startsWith(QLatin1String("??")) || after.startsWith(QLatin1String("&&"))
        || after.startsWith(QLatin1String("==")) || after.startsWith(QLatin1String("!=")))
        return true;
    if (after.startsWith(QLatin1Char('?')) && !after.startsWith(QLatin1String("?.")))
        return true;
    static const QRegularExpression before(QStringLiteral(R"((?:!|typeof\s+|if\s*\(\s*)$)"));
    const int from = qMax(0, start - 16);
    return before.match(t.mid(from, start - from)).hasMatch();
}

int lineAt(const QVector<int> &newlines, int pos)
{
    return int(std::upper_bound(newlines.begin(), newlines.end(), pos) - newlines.begin()) + 1;
}

class Scanner
{
public:
    Scanner(const QString &dir, const QString &framework) : m_dir(dir), m_framework(framework)
    {
        // A custom envPrefix in the Vite config changes which variables import.meta.env holds: then nothing is flagged.
        for (const QString &f : {QStringLiteral("vite.config.ts"), QStringLiteral("vite.config.js"), QStringLiteral("vite.config.mjs"),
                                 QStringLiteral("vite.config.mts"), QStringLiteral("svelte.config.js"), QStringLiteral("nuxt.config.ts")}) {
            QString text;
            if (FileManager::readText(QDir(dir).filePath(f), &text) && text.contains(QLatin1String("envPrefix")))
                m_customVitePrefix = true;
        }
    }

    void walk(const QString &path)
    {
        const QFileInfoList entries = QDir(path).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
        for (const QFileInfo &fi : entries) {
            if (m_files >= kMaxFiles) {
                m_truncated = true;
                return;
            }
            if (fi.isDir()) {
                if (!fi.isSymLink() && !skippedDir(fi.fileName()))
                    walk(fi.filePath());
            } else if (sourceSuffixes().contains(fi.suffix()) && fi.size() <= kMaxFileSize && !fi.fileName().endsWith(QLatin1String(".d.ts"))) {
                ++m_files;
                read(fi.filePath());
            }
        }
    }

    QHash<QString, QList<Use>> uses;
    int m_files = 0;
    bool m_truncated = false;

private:
    void add(const QString &name, const QString &file, const QVector<int> &newlines, int start, int end, const QString &clean,
             const QString &unexposed, bool forceOptional = false)
    {
        if (builtIn(name))
            return;
        uses[name].append({file, lineAt(newlines, start), forceOptional || optionalUse(clean, start, end), unexposed});
    }

    void read(const QString &path)
    {
        QString text;
        if (!FileManager::readText(path, &text))
            return;
        if (!text.contains(QLatin1String("env")))
            return;
        const QString clean = WebRoutes::blankComments(text);
        const QString file = QDir(m_dir).relativeFilePath(path);
        QVector<int> newlines;
        for (int i = 0; i < clean.size(); ++i)
            if (clean.at(i) == QLatin1Char('\n'))
                newlines.append(i);

        // Browser code: a Next.js "use client" module, or any module of a Create React App.
        const QString head = clean.trimmed().left(16);
        const bool nextClient = m_framework == QLatin1String("Next.js")
                                && (head.startsWith(QLatin1String("\"use client\"")) || head.startsWith(QLatin1String("'use client'")));
        const bool cra = m_framework == QLatin1String("Create React App");
        auto processWhy = [&](const QString &name) -> QString {
            if (nextClient && !name.startsWith(QLatin1String("NEXT_PUBLIC_")))
                return QStringLiteral("read in a \"use client\" file (%1): Next.js only puts NEXT_PUBLIC_ variables into browser code, so it is undefined there").arg(file);
            if (cra && !name.startsWith(QLatin1String("REACT_APP_")))
                return QStringLiteral("Create React App only passes REACT_APP_ variables to the app (%1)").arg(file);
            return {};
        };
        auto metaWhy = [&](const QString &name) -> QString {
            if (m_customVitePrefix || m_framework == QLatin1String("Astro") || m_framework == QLatin1String("Next.js") || name.startsWith(QLatin1String("VITE_")))
                return {};
            return QStringLiteral("import.meta.env only holds VITE_ variables (Vite's envPrefix), so it is undefined (%1)").arg(file);
        };

        static const QRegularExpression dotted(QStringLiteral(R"(\b(process\.env|import\.meta\.env)\s*(?:\.\s*([A-Za-z_$][A-Za-z0-9_$]*)|\[\s*['"`]([A-Za-z_][A-Za-z0-9_]*)['"`]\s*\]))"));
        for (auto it = dotted.globalMatch(clean); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString name = m.captured(2).isEmpty() ? m.captured(3) : m.captured(2);
            const bool meta = m.captured(1).startsWith(QLatin1String("import"));
            add(name, file, newlines, int(m.capturedStart()), int(m.capturedEnd()), clean, meta ? metaWhy(name) : processWhy(name));
        }
        // const { A, B: b, C = "x" } = process.env
        static const QRegularExpression destructure(QStringLiteral(R"(\b(?:const|let|var)\s*\{([^{}]*)\}\s*=\s*(process\.env|import\.meta\.env)\b)"));
        static const QRegularExpression item(QStringLiteral(R"(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?::\s*[A-Za-z_$][A-Za-z0-9_$]*)?\s*(=)?)"));
        for (auto it = destructure.globalMatch(clean); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const bool meta = m.captured(2).startsWith(QLatin1String("import"));
            for (const QString &part : m.captured(1).split(QLatin1Char(','))) {
                const QRegularExpressionMatch im = item.match(part);
                if (!im.hasMatch())
                    continue;
                const QString name = im.captured(1);
                add(name, file, newlines, int(m.capturedStart()), int(m.capturedStart()), clean, meta ? metaWhy(name) : processWhy(name),
                    !im.captured(2).isEmpty());
            }
        }
        // import { A, B as b } from '$env/static/private' (SvelteKit fails the build when one is missing)
        static const QRegularExpression svelte(QStringLiteral(R"(\bimport\s*\{([^{}]*)\}\s*from\s*['"]\$env/static/(?:private|public)['"])"));
        for (auto it = svelte.globalMatch(clean); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            for (const QString &part : m.captured(1).split(QLatin1Char(','))) {
                const QString name = part.trimmed().section(QLatin1Char(' '), 0, 0);
                if (!name.isEmpty())
                    add(name, file, newlines, int(m.capturedStart()), int(m.capturedStart()), clean, QString());
            }
        }
        // import { env } from '$env/dynamic/private' (or `env as e`), then env.A / env['A']: undefined at run time when unset
        static const QRegularExpression dynamicImport(QStringLiteral(R"(\bimport\s*\{\s*env(?:\s+as\s+([A-Za-z_$][A-Za-z0-9_$]*))?\s*\}\s*from\s*['"]\$env/dynamic/(private|public)['"])"));
        for (auto it = dynamicImport.globalMatch(clean); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString alias = m.captured(1).isEmpty() ? QStringLiteral("env") : m.captured(1);
            const bool isPublic = m.captured(2) == QLatin1String("public");
            const QRegularExpression read(QStringLiteral(R"((?<![.\w$])%1\s*(?:\.\s*([A-Za-z_][A-Za-z0-9_]*)|\[\s*['"`]([A-Za-z_][A-Za-z0-9_]*)['"`]\s*\]))")
                                              .arg(QRegularExpression::escape(alias)));
            for (auto r = read.globalMatch(clean); r.hasNext();) {
                const QRegularExpressionMatch rm = r.next();
                const QString name = rm.captured(1).isEmpty() ? rm.captured(2) : rm.captured(1);
                const QString why = isPublic && !name.startsWith(QLatin1String("PUBLIC_"))
                                        ? QStringLiteral("$env/dynamic/public only holds PUBLIC_ variables (SvelteKit's publicPrefix), so it is undefined (%1)").arg(file)
                                        : QString();
                add(name, file, newlines, int(rm.capturedStart()), int(rm.capturedEnd()), clean, why);
            }
        }
    }

    QString m_dir, m_framework;
    bool m_customVitePrefix = false;
};

const QRegularExpression &entryPattern()
{
    static const QRegularExpression re(QStringLiteral(R"(^\s*(?:export\s+)?([A-Za-z_][A-Za-z0-9_.]*)\s*=)"));
    return re;
}

} // namespace

QStringList EnvUsage::devFileNames()
{
    return {QStringLiteral(".env"), QStringLiteral(".env.local"), QStringLiteral(".env.development"), QStringLiteral(".env.development.local")};
}

QStringList EnvUsage::namesIn(const QString &path)
{
    QString text;
    if (!FileManager::readText(path, &text))
        return {};
    QStringList names;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (line.trimmed().startsWith(QLatin1Char('#')))
            continue;
        const QRegularExpressionMatch m = entryPattern().match(line);
        if (m.hasMatch())
            names << m.captured(1);
    }
    return names;
}

EnvReport EnvUsage::scan(const QString &appDir, const QString &framework)
{
    EnvReport r;
    if (appDir.isEmpty())
        return r;
    Scanner s(appDir, framework);
    s.walk(appDir);
    r.filesScanned = s.m_files;
    r.truncated = s.m_truncated;

    QSet<QString> defined;
    for (const QString &f : devFileNames()) {
        const QString path = QDir(appDir).filePath(f);
        if (!QFileInfo::exists(path))
            continue;
        r.devFiles << f;
        for (const QString &n : namesIn(path))
            defined.insert(n);
    }
    // The other .env files (.env.example, .env.production ...): not loaded in development, but they say a name is expected.
    QHash<QString, QStringList> listed;
    for (const QString &f : QDir(appDir).entryList({QStringLiteral(".env*")}, QDir::Files | QDir::Hidden, QDir::Name)) {
        if (devFileNames().contains(f))
            continue;
        for (const QString &n : namesIn(QDir(appDir).filePath(f)))
            if (!listed.value(n).contains(f))
                listed[n] << f;
    }

    r.names = int(s.uses.size());
    for (auto it = s.uses.cbegin(); it != s.uses.cend(); ++it) {
        const QString &name = it.key();
        EnvReport::Var bad{name, {}, 0, true, {}, {}};
        EnvReport::Var good{name, {}, 0, true, listed.value(name), {}};
        for (const Use &u : it.value()) {
            EnvReport::Var &v = u.unexposed.isEmpty() ? good : bad;
            ++v.uses;
            v.optional = v.optional && u.optional;
            if (v.places.size() < kMaxPlaces)
                v.places.append({u.file, u.line});
            if (v.why.isEmpty())
                v.why = u.unexposed;
        }
        if (bad.uses > 0)
            r.notExposed.append(bad);
        // QODE's own environment is the dev server's too.
        if (good.uses > 0 && !defined.contains(name) && !qEnvironmentVariableIsSet(name.toLocal8Bit().constData()))
            r.missing.append(good);
    }
    auto order = [](const EnvReport::Var &a, const EnvReport::Var &b) {
        return a.optional != b.optional ? !a.optional : a.name < b.name;
    };
    std::sort(r.missing.begin(), r.missing.end(), order);
    std::sort(r.notExposed.begin(), r.notExposed.end(), order);
    return r;
}
