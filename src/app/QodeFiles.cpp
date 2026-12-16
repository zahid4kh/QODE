#include "app/QodeFiles.h"

#include "android/AndroidSdkInstaller.h"
#include "jvm/JdkInstaller.h"
#include "lsp/LspInstaller.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cstring>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("QodeFiles", text);
}

bool exists(const QString &path)
{
    const QFileInfo fi(path);
    return fi.exists() || fi.isSymLink();
}

// When the server last used an index: it writes into its RocksDB folder on every start.
QDateTime newestChange(const QString &dir)
{
    const QString rocks = dir + QStringLiteral("/index/kotlin-server/rocks");
    const QString where = QFileInfo(rocks).isDir() ? rocks : dir;
    QDateTime newest = QFileInfo(where).lastModified();
    for (const QFileInfo &e : QDir(where).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden))
        if (e.lastModified() > newest)
            newest = e.lastModified();
    return newest;
}

} // namespace

namespace QodeFiles {

QString kotlinIndexHome()
{
    return Platform::osTag() == QLatin1String("win") ? QString() : AppPaths::cache(QStringLiteral("kotlin-index"));
}

// kotlin-lsp writes a project's index to <JetBrains cache>/IntelliJServer/workspaces/<hash>/ whatever --system-path
// says, and the hash is not derived from anything QODE knows. Each start logs it ("Index directory: …/workspaces/<hash>/
// index/kotlin-server") into the server's log under QODE's --system-path ({cache}/system/log/intellij-server.log*),
// next to the project's rootUri. So the folders QODE's servers used are exactly those its logs name; a folder made by
// kotlin-lsp in another editor is never listed. A few MB of log per project: plain byte searches, no line splitting.
QList<KotlinIndex> kotlinIndexes()
{
    QList<KotlinIndex> out;
    QStringList seen;
    const QDir servers(AppPaths::cache(QStringLiteral("lsp/kotlin")));
    for (const QString &key : servers.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QDir logs(servers.filePath(key + QStringLiteral("/system/log")));
        for (const QString &name : logs.entryList({QStringLiteral("intellij-server.log*")}, QDir::Files, QDir::Time)) {
            QFile f(logs.filePath(name));
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QByteArray text = f.readAll();
            QString project;
            const qsizetype root = text.indexOf("\"rootUri\": \"");
            if (root >= 0) {
                const qsizetype start = root + 12, end = text.indexOf('"', start);
                if (end > start)
                    project = Platform::uriToPath(QString::fromUtf8(text.mid(start, end - start)));
            }
            static const QByteArray marker("Index directory: ");
            for (qsizetype at = text.indexOf(marker); at >= 0; at = text.indexOf(marker, at + 1)) {
                const qsizetype start = at + marker.size();
                qsizetype end = text.indexOf('\n', start);
                if (end < 0)
                    end = text.size();
                QString dir = QDir::fromNativeSeparators(QString::fromUtf8(text.mid(start, end - start)).trimmed());
                const qsizetype ws = dir.lastIndexOf(QLatin1String("/workspaces/"));
                if (ws < 0)
                    continue;
                const qsizetype slash = dir.indexOf(QLatin1Char('/'), ws + 12);
                if (slash > 0)
                    dir.truncate(slash); // …/workspaces/<hash>
                if (dir.size() <= ws + 12 || seen.contains(Platform::pathKey(dir)) || !QFileInfo(dir).isDir())
                    continue;
                seen << Platform::pathKey(dir);
                out.append({dir, project, servers.filePath(key), newestChange(dir)});
            }
        }
    }
    return out;
}

bool kotlinIndexUnused(const KotlinIndex &index, const QStringList &openProjects, int unusedDays, const QDateTime &now,
                       bool *projectGone)
{
    if (projectGone)
        *projectGone = false;
    for (const QString &open : openProjects)
        if (!index.project.isEmpty() && Platform::samePath(open, index.project))
            return false;
    if (!index.project.isEmpty() && !QFileInfo(index.project).isDir()) {
        if (projectGone)
            *projectGone = true;
        return true;
    }
    return index.lastUsed.isValid() && index.lastUsed.daysTo(now) > unusedDays;
}

int pruneKotlinIndexes(const QStringList &openProjects, int unusedDays, qint64 *bytes)
{
    int removed = 0;
    qint64 freed = 0;
    const QDateTime now = QDateTime::currentDateTime();
    QStringList gone;
    const QList<KotlinIndex> all = kotlinIndexes();
    // A project whose index has moved into kotlinIndexHome() no longer uses its old one in the JetBrains folder.
    const QString home = kotlinIndexHome();
    QStringList moved;
    for (const KotlinIndex &i : all)
        if (!home.isEmpty() && !i.project.isEmpty() && Platform::isUnder(i.dir, home))
            moved << Platform::pathKey(i.project);
    for (const KotlinIndex &i : all) {
        bool projectGone = false;
        const bool superseded = !Platform::isUnder(i.dir, home) && moved.contains(Platform::pathKey(i.project));
        if (!superseded && !kotlinIndexUnused(i, openProjects, unusedDays, now, &projectGone))
            continue;
        const qint64 size = sizeOf(i.dir);
        if (Platform::removeTree(i.dir) || !QFileInfo::exists(i.dir)) {
            ++removed;
            freed += size;
        }
        if (projectGone && !gone.contains(i.serverCache))
            gone << i.serverCache;
    }
    // The server's own folder (logs, settings, the import script) of a project that no longer exists.
    for (const QString &dir : std::as_const(gone)) {
        const qint64 size = sizeOf(dir);
        if (Platform::removeTree(dir))
            freed += size;
    }
    if (bytes)
        *bytes = freed;
    return removed;
}

qint64 sizeOf(const QString &path)
{
    const QFileInfo top(path);
    if (!top.isDir() || top.isSymLink() || top.isJunction())
        return top.exists() ? top.size() : 0;
    qint64 total = 0;
    QStringList stack{path};
    while (!stack.isEmpty()) {
        const QDir dir(stack.takeLast());
        for (const QFileInfo &e : dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
            if (e.isSymLink() || e.isJunction())
                continue; // a link (Windows: the `current` junction of a language server) is not what it points at
            if (e.isDir())
                stack << e.absoluteFilePath();
            else
                total += e.size();
        }
    }
    return total;
}

QList<Item> created(bool sizes)
{
    QList<Item> out;
    const bool onUnix = Platform::osTag() != QLatin1String("win");
    const QString data = AppPaths::data();
    auto add = [&](Item item) {
        if (!exists(item.path))
            return;
        if (sizes)
            item.size = sizeOf(item.path);
        out << item;
    };

    add({QStringLiteral("config"), AppPaths::config(),
         onUnix ? tr("Settings, API keys (claude.key, gemini.key), MCP servers (mcp.json), per-project state (projects/), game scores (games/), "
                   "keystore passwords you chose to remember (android-signing.json), Qt's file dialog state (QtProject.conf)")
              : tr("Settings, API keys (claude.key, gemini.key), MCP servers (mcp.json), per-project state (projects\\), "
                   "game scores (games\\), keystore passwords you chose to remember (android-signing.json)"),
         true, true});
    add({QStringLiteral("data"), data,
         onUnix ? tr("Language servers QODE downloaded (lsp/), local history, scratch files, web preview storage, QODE's skills for Claude Code (claude-code/)")
              : tr("Language servers QODE downloaded (lsp\\), local history, scratch files, web preview storage, QODE's skills for Claude Code "
                   "(claude-code\\), caches "
                   "(cache\\: server indexes, library sources, Android build size reports)"),
         true, true});
    if (!Platform::isUnder(AppPaths::cache(), data)) // Windows keeps the cache inside the data folder
        add({QStringLiteral("cache"), AppPaths::cache(), tr("Caches: language server indexes, library sources, build helpers, Android screenshots and build size reports"), true, true});

    // Kotlin's command link (~/.local/bin/kotlin-lsp, Windows kotlin-lsp.cmd), only when it is QODE's own.
    const QString link = LspInstaller::linkPath();
    const QString target = Platform::commandLinkTarget(link);
    if (!target.isEmpty() && LspInstaller::isManaged(target))
        add({QStringLiteral("kotlin-link"), link, tr("Command link to the Kotlin language server QODE downloaded"), false, true});
    // The Kotlin server keeps each project's index in a JetBrains folder of its own, not under the --system-path QODE
    // gives it. Only the workspaces QODE's servers used are listed (their logs name them); others belong to other editors.
    for (const KotlinIndex &w : kotlinIndexes()) {
        QString id = QStringLiteral("kotlin-index-") + QFileInfo(w.dir).fileName();
        for (int n = 2; std::any_of(out.cbegin(), out.cend(), [&id](const Item &i) { return i.id == id; }); ++n)
            id = QStringLiteral("kotlin-index-%1-%2").arg(QFileInfo(w.dir).fileName()).arg(n); // same hash, old and new folder
        add({id, w.dir,
             w.project.isEmpty() ? tr("Kotlin language server index of a project opened in QODE (rebuilt when needed)")
                                 : tr("Kotlin language server index of %1 (rebuilt when needed)").arg(QDir::toNativeSeparators(w.project)),
             true, true, -1, w.project});
    }

    // JDKs QODE downloaded into the shared ~/.jdks (inside the data folder for portable QODE: already covered).
    int n = 0;
    for (const QString &home : JdkInstaller::downloaded()) {
        ++n;
        if (!Platform::isUnder(home, data))
            add({QStringLiteral("jdk-%1").arg(n), home,
                 tr("Eclipse Temurin JDK QODE downloaded (Gradle / Maven projects may still use it)"), true, false});
    }

    // The Android SDK, or the Command-line Tools QODE added to an existing one (portable QODE: inside data, covered).
    n = 0;
    for (const QString &path : AndroidSdkInstaller::downloaded()) {
        ++n;
        if (!Platform::isUnder(path, data))
            add({QStringLiteral("android-sdk-%1").arg(n), path,
                 path.endsWith(QLatin1String("/cmdline-tools/latest"))
                     ? tr("Android SDK Command-line Tools QODE downloaded (sdkmanager)")
                     : tr("Android SDK QODE set up, with the packages installed into it since (Android projects and Android Studio "
                          "may still use it)"),
                 true, false});
    }
    return out;
}

bool remove(const Item &item, QString *error)
{
    const QFileInfo fi(item.path);
    if (!fi.exists() && !fi.isSymLink())
        return true;
    const bool ok = fi.isDir() && !fi.isSymLink() && !fi.isJunction() ? Platform::removeTree(item.path) : QFile::remove(item.path);
    if (ok && !exists(item.path))
        return true;
    if (error)
        *error = tr("could not delete everything in it (a file may be in use)");
    return false;
}

bool runIfHelper(int argc, char *argv[])
{
    if (argc < 4 || std::strcmp(argv[1], "--qode-files") != 0)
        return false;
    // An application object for QStandardPaths, and the arguments in Unicode (not argv's ANSI code page on Windows).
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("QODE-AGENTIC"));
    QCoreApplication::setApplicationName(QStringLiteral("QODE"));
    const QStringList args = QCoreApplication::arguments();
    const QString mode = args.value(2);
    QStringList lines;
    if (mode == QLatin1String("list")) {
        for (const Item &i : created(true))
            lines << QStringList{i.id, QString::number(i.removeByDefault ? 1 : 0), QString::number(i.size), QDir::toNativeSeparators(i.path), i.what}
                         .join(QLatin1Char('\t'));
    } else if (mode == QLatin1String("remove")) {
        const QList<Item> items = created(false);
        for (const QString &id : args.mid(4)) {
            const auto it = std::find_if(items.cbegin(), items.cend(), [&id](const Item &i) { return i.id == id; });
            if (it == items.cend()) {
                lines << QStringLiteral("missing\t%1").arg(id);
                continue;
            }
            const qint64 size = sizeOf(it->path);
            QString error;
            lines << (remove(*it, &error) ? QStringLiteral("removed\t%1\t%2\t%3").arg(id, QDir::toNativeSeparators(it->path)).arg(size)
                                          : QStringLiteral("failed\t%1\t%2\t%3").arg(id, QDir::toNativeSeparators(it->path), error));
        }
    } else {
        return true;
    }
    QSaveFile report(args.value(3));
    if (report.open(QIODevice::WriteOnly)) {
        report.write("\xEF\xBB\xBF"); // UTF-8 BOM: Inno Setup's LoadStringsFromFile reads the file as UTF-8 then
        report.write(lines.join(QStringLiteral("\r\n")).toUtf8());
        report.write("\r\n");
        report.commit();
    }
    return true;
}

} // namespace QodeFiles
