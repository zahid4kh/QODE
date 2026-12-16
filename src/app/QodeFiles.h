#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

// Everything QODE creates on this machine, in one list, so the user can see it (Help > QODE's Files) and the Windows
// uninstaller removes exactly that (runIfHelper). Transparency about what QODE leaves on a computer is a product goal:
// anything QODE writes outside AppPaths must be added here.
namespace QodeFiles {

struct Item {
    QString id;            // stable key the uninstaller passes back: config, data, cache, kotlin-link, jdk-1, …
    QString path;          // '/' separators
    QString what;          // one line: what is in it
    bool folder = true;
    bool removeByDefault = false; // the uninstaller ticks it (downloaded JDKs: unticked, projects may use them)
    qint64 size = -1;      // bytes when computed, else -1
    QString project = {};  // Kotlin indexes: the project they belong to (may be empty)
};

// What QODE made while it ran (only what exists now): its config / data / cache folders, the Kotlin language server's
// command link, the JDKs it downloaded, the Android SDK (or its Command-line Tools) it set up. With `sizes`, folders
// are walked (seconds for gigabytes of language servers: not on the GUI thread).
QList<Item> created(bool sizes);

// Bytes in a file or folder; links and junctions are counted as themselves, never followed.
qint64 sizeOf(const QString &path);

// Deletes one item of created() (Platform::removeTree for folders: never follows a junction or symlink).
bool remove(const Item &item, QString *error);

// Kotlin language server indexes (kotlin-lsp keeps one per project, 100–600 MB with an Android project's libraries).
struct KotlinIndex {
    QString dir;         // …/JetBrains/IntelliJServer/workspaces/<hash>
    QString project;     // the project it indexes, from the server's log (empty when the log does not say)
    QString serverCache; // QODE's --system-path folder of the server that wrote it (<cache>/lsp/kotlin/<key>)
    QDateTime lastUsed;  // newest change in its RocksDB folder: the server writes there on every start
};

// Where QODE's Kotlin servers keep their indexes: the server takes <XDG_CACHE_HOME>/JetBrains/IntelliJServer from its
// environment (IntelliJ's PathManager), so LspManager points XDG_CACHE_HOME at this folder (<cache>/kotlin-index).
// Unix only, empty on Windows: there the variable is LOCALAPPDATA, which too much else reads.
QString kotlinIndexHome();

// The indexes QODE's Kotlin servers made, in the old JetBrains folder or kotlinIndexHome(), found through the servers'
// logs (an index made by another editor is never listed).
QList<KotlinIndex> kotlinIndexes();

// True when an index can go: its project folder is gone (`projectGone` then set), or it was not used for `unusedDays`.
// Never one of `openProjects`.
bool kotlinIndexUnused(const KotlinIndex &index, const QStringList &openProjects, int unusedDays, const QDateTime &now,
                       bool *projectGone = nullptr);

// Deletes the unused ones (and, when the project is gone, the server's folder under QODE's cache too). Returns the
// number removed; `bytes` gets what was freed. Seconds for gigabytes: not on the GUI thread.
int pruneKotlinIndexes(const QStringList &openProjects, int unusedDays = 60, qint64 *bytes = nullptr);

// The Windows uninstaller's helper, run before QODE's own files go (main calls this first):
//   qode --qode-files list <report>              writes created() with sizes
//   qode --qode-files remove <report> <id>...    deletes those items, looked up by id in created() (never a path
//                                                from the command line), and writes one result line per id
// The report is UTF-8 with a BOM (Inno Setup reads it), one tab-separated line per item:
//   list:   id, remove by default (1/0), bytes, path (native), what
//   remove: removed|failed|missing, id, path, bytes or error
// True when this process was started for that; main then returns at once.
bool runIfHelper(int argc, char *argv[]);

} // namespace QodeFiles
