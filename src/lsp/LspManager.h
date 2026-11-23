#pragma once

#include "LspTypes.h"

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <functional>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVector>
#include <memory>

class Document;
class QFileSystemWatcher;
class LspClient;
struct LspServerSpec;
class QTimer;

// Owns the language servers and keeps them in sync with the open documents. One server process per
// server kind (e.g. clangd) and project; servers start lazily when the first matching file opens.
class LspManager : public QObject
{
    Q_OBJECT
public:
    enum class Status { Idle, NotFound, Starting, Running, Crashed };

    struct ServerState {
        QString id;
        QString name; // display name
        Status status = Status::Idle;
        QString path;   // resolved executable
        QString detail; // "clangd 18.1.3", an error, ...
        int documents = 0; // open files this server handles
        bool syncing = false; // a build-file sync (Gradle / Maven re-import) is running
        QString progress;  // what the server reports it is busy with ("Importing Gradle project 40%"), or empty
        int percent = -1;  // of that operation, -1 when the server gives none
        QStringList operations; // every running operation, newest first
        // kotlin-lsp: why its last Gradle import failed (Gradle's "What went wrong"), "" when it worked or none ran yet.
        // Without the import the server knows no library: no completion, auto-import or navigation for them.
        QString importError;
        bool installable = false; // QODE can download it (LspInstaller)
        bool companion = false;   // ESLint / Tailwind: runs next to a file's main server
    };

    explicit LspManager(QObject *parent = nullptr);
    ~LspManager() override;

    // The project folder servers are rooted at; changing it stops every server.
    void setProjectRoot(const QString &root);
    void shutdown(); // stop every server (blocking, brief)
    // JSON schemas for the JSON server ([{fileMatch: [...], schema: {...}}], the shape of `json.schemas`): sent when the
    // server is ready and again whenever they change (Expo's app.json schema).
    void setJsonSchemas(const QJsonArray &schemas);

    void documentOpened(Document *doc);
    void documentSaved(Document *doc);
    void documentPathChanged(Document *doc);
    void buildFileSaved(const QString &path); // .pro / .pri saved; Gradle / Maven files re-sync the JVM servers
    // Files or folders were moved or renamed on disk (`moves`: from -> to), and `rewritten` closed files had their imports
    // updated on disk. Servers that registered for it get workspace/didRenameFiles, and every running server hears the
    // old paths are gone, the new ones exist and the rewritten files changed (workspace/didChangeWatchedFiles). QODE
    // updates the imports itself, so willRenameFiles (where the server would edit them) is not used.
    void filesMoved(const QList<QPair<QString, QString>> &moves, const QStringList &rewritten);
    // Tells the Java and Kotlin servers that the build files changed so they re-import the project (Gradle / Maven). With
    // `manual` the files are announced even when unchanged and a server that shows no sign of syncing is restarted.
    // Returns false when no JVM server is running (nothing to sync).
    bool syncBuildFiles(bool manual);
    bool hasBuildFiles() const;      // the project has a Gradle / Maven build file
    bool canSyncBuildFiles() const;  // ... and a Java / Kotlin server is running
    static bool isJvmBuildFile(const QString &path);

    // resolve=false skips looking for the executable of servers that are not running (a disk search): for hot paths.
    QList<ServerState> servers(bool resolve = true) const;
    QString installHelp(const QString &serverId) const;
    QString serverPath(const QString &serverId) const; // configured override, "" = search PATH
    void setServerPath(const QString &serverId, const QString &path);
    void restart(const QString &serverId);
    // The server's stderr and QODE's timing lines; after a crash, the log of the process that died.
    QStringList logOf(const QString &serverId) const;
    QString serverIdFor(Document *doc) const; // the document's main server, "" when none
    bool hasCompileDatabase() const;
    // Flags worked out from the project's own build files (a qmake .pro); `source` gets the file name. Empty
    // when the project has a compile database or no recognised build file.
    QStringList detectedFlags(QString *source = nullptr) const;
    QString projectFlagsText() const;
    void setProjectFlagsText(const QString &text); // restarts the servers that use them
    // Extra include folders (SettingsManager::includePaths) as absolute paths; restarts clangd when set.
    QStringList includePaths() const;
    void setIncludePaths(const QStringList &paths);
    static QString resolveIncludePath(const QString &entry, const QString &projectRoot);
    // The compile_commands.json clangd would read for `root` (root or build/), empty when there is none.
    static QString compileDatabasePath(const QString &root);
    // One flag per line, '#' comments skipped, {project} replaced.
    static QStringList parseFlags(const QString &text, const QString &projectRoot);

    // True when a running server handles this document, so hover/definition requests can be answered.
    bool isServed(Document *doc) const;
    // Markdown text of the symbol under (line, column), empty when there is none.
    void hover(Document *doc, int line, int column, std::function<void(const QString &)> done);
    // Where the symbol under (line, column) is defined; empty when unknown.
    // What a navigation request asks for: the definition, the declaration of the symbol's type, or its implementations.
    enum class Navigate { Definition, TypeDefinition, Implementation };
    void definition(Document *doc, int line, int column, std::function<void(const QVector<LspLocation> &)> done,
                    Navigate what = Navigate::Definition);
    bool supportsNavigation(Document *doc, Navigate what) const;
    // clangd's textDocument/switchSourceHeader: the header of a source file or the source of a header, from its index (finds
    // pairs whose names or folders differ); "" when the file is not served by clangd or it knows none.
    void switchSourceHeader(Document *doc, std::function<void(const QString &path)> done);
    // workspace/symbol: declarations anywhere in the project whose name matches `query`, asked of the document's server.
    bool supportsWorkspaceSymbols(Document *doc) const;
    void workspaceSymbols(Document *doc, const QString &query, std::function<void(const QVector<LspWorkspaceSymbol> &, bool ok)> done);

    // Links in the document (textDocument/documentLink), merged from every server that provides them.
    void documentLinks(Document *doc, std::function<void(const QVector<LspDocumentLink> &)> done);
    // Colour literals of the document (CSS colours, Tailwind classes), merged from every server that provides them.
    void documentColors(Document *doc, std::function<void(const QVector<LspColor> &)> done);
    // The spellings the server offers for a colour picked by the user ("#ff0000", "rgb(255, 0, 0)", ...).
    void colorPresentations(Document *doc, const LspColor &color, const QColor &picked,
                            std::function<void(const QVector<LspColorPresentation> &)> done);
    // Rename: whether the file's server supports it; prepareRename gives the range / current name (or an error text);
    // rename returns the WorkspaceEdit to apply.
    bool supportsRename(Document *doc) const;
    void prepareRename(Document *doc, int line, int column,
                       std::function<void(bool ok, const QString &placeholder, const QString &error)> done);
    void rename(Document *doc, int line, int column, const QString &newName,
                std::function<void(const QJsonObject &edit, const QString &error)> done);
    bool supportsReferences(Document *doc) const;
    void references(Document *doc, int line, int column, std::function<void(const QVector<LspLocation> &)> done);

    // Completion candidates at (line, column). triggerKind: 1 invoked, 2 trigger character, 3 list was incomplete.
    // A newer request cancels the previous one (whose callback then never runs).
    void completion(Document *doc, int line, int column, int triggerKind, const QString &triggerChar,
                    std::function<void(const QVector<LspCompletionItem> &, bool incomplete)> done);

    // The per-file text edits of a WorkspaceEdit (`changes` or `documentChanges`); *ok is false when it holds something
    // that cannot be applied as text edits (file create / rename / delete, non-file URIs).
    static QHash<QString, QVector<LspTextEdit>> editsOf(const QJsonObject &edit, bool *ok, bool allowFileOps = false);
    // File operations of a WorkspaceEdit's documentChanges, in order ("Move to a new file" creates one): kind is create / rename /
    // delete, `path` the file (the old one for rename), `target` the new path of a rename.
    struct FileOp {
        QString kind, path, target;
        bool overwrite = false;
    };
    static QVector<FileOp> fileOpsOf(const QJsonObject &edit);
    // 0-based lines of imports that organize-imports would remove (Kotlin); empty when unknown or none.
    void unusedImports(Document *doc, std::function<void(const QVector<int> &)> done);
    // True when the server of this document lists `command` among its executeCommandProvider commands.
    bool supportsCommand(Document *doc, const QString &command) const;
    // Accepts a completion item that carries a server command (Kotlin: adds the import, inserts the text). The server's
    // edits arrive through the apply-edit handler; done(false) means nothing happened and the caller should insert locally.
    void runCompletionCommand(Document *doc, const LspCompletionItem &item, int line, int column, std::function<void(bool)> done);
    // Asks the server to complete an item the list left unfinished (item.resolveData set: jdtls imports); `done` runs once.
    void resolveCompletion(Document *doc, const LspCompletionItem &item, std::function<void(const LspCompletionItem &)> done);
    // Quick fixes / refactorings for the range (Alt+Enter); diagnostics inside it are passed along. `only` restricts the
    // kinds ("quickfix", "source.organizeImports" ...); `automatic` marks a request the user did not ask for (the light bulb).
    void codeActions(Document *doc, int startLine, int startColumn, int endLine, int endColumn,
                     std::function<void(const QVector<LspCodeAction> &)> done, const QStringList &only = {}, bool automatic = false,
                     const QString &serverOnly = {}); // serverOnly: ask just that server
    // Source actions of the given kinds (organize imports, fix all ...) for the whole document, applied one after the other.
    // done(applied, found): how many were applied and whether any server offered one. Used by Edit > Source Actions.
    void applySourceActions(Document *doc, const QStringList &kinds, std::function<void(int applied, int found)> done,
                            std::shared_ptr<bool> cancel = nullptr); // *cancel set: stop before the next step
    // The same, waited for with a local event loop (Fix on Save). Returns the number of actions applied.
    int applySourceActionsBlocking(Document *doc, const QStringList &kinds, int timeoutMs);

    // Signature help (parameter hints inside a call). The trigger characters the file's server asks for are returned in
    // `triggers` ("(" ","), the ones that only refresh an open popup in `retriggers`; false when no server provides it.
    bool signatureTriggers(Document *doc, QString *triggers, QString *retriggers) const;
    // triggerKind: 1 invoked, 2 trigger character, 3 content change. A newer request cancels the previous one.
    void signatureHelp(Document *doc, int line, int column, int triggerKind, const QString &triggerChar, bool retrigger,
                       std::function<void(const LspSignatureHelp &)> done);
    // Other uses of the symbol under (line, column) in this file.
    bool supportsHighlights(Document *doc) const;
    void documentHighlights(Document *doc, int line, int column, std::function<void(const QVector<LspHighlight> &)> done);
    // Inlay hints (inferred types, parameter names) for the lines [startLine, endLine]; the editor filters them by kind.
    bool supportsInlayHints(Document *doc) const;
    void inlayHints(Document *doc, int startLine, int endLine, std::function<void(const QVector<LspInlayHint> &)> done);
    // Semantic highlighting: the file's tokens (textDocument/semanticTokens/full) decoded against the server's legend.
    bool supportsSemanticTokens(Document *doc) const;
    void semanticTokens(Document *doc, std::function<void(const LspSemanticTokens &)> done);
    // Folding ranges the server computes (line folding only); empty when the server has none.
    bool supportsFoldingRanges(Document *doc) const;
    void foldingRanges(Document *doc, std::function<void(const QVector<LspFoldingRange> &, bool ok)> done);
    // The declarations of the file as a tree (classes with their members ...); ok is false when the request failed.
    bool supportsDocumentSymbols(Document *doc) const;
    void documentSymbols(Document *doc, std::function<void(const QVector<LspSymbol> &, bool ok)> done);
    // Call hierarchy: prepare gives the function(s) under the caret, then the callers (incoming) or callees (outgoing) of one.
    bool supportsCallHierarchy(Document *doc) const;
    void prepareCallHierarchy(Document *doc, int line, int column, std::function<void(const QVector<LspCallItem> &)> done);
    void callHierarchyCalls(const LspCallItem &item, bool incoming, std::function<void(const QVector<LspCallItem> &, bool ok)> done);
    // Type hierarchy: prepare gives the type(s) under the caret, then the supertypes or subtypes of one.
    bool supportsTypeHierarchy(Document *doc) const;
    void prepareTypeHierarchy(Document *doc, int line, int column, std::function<void(const QVector<LspCallItem> &)> done);
    void typeHierarchy(const LspCallItem &item, bool supertypes, std::function<void(const QVector<LspCallItem> &, bool ok)> done);
    // Code lenses of the document's main server; ok is false when the request failed (keep what is shown). Lenses
    // without a command are completed one by one with resolveCodeLens (the lens comes back unchanged when that fails).
    bool supportsCodeLens(Document *doc) const;
    void codeLenses(Document *doc, std::function<void(const QVector<LspCodeLens> &, bool ok)> done);
    void resolveCodeLens(const LspCodeLens &lens, std::function<void(const LspCodeLens &)> done);
    // workspace/executeCommand on one server; hasCommand says whether it lists the command (executeCommandProvider).
    bool hasCommand(const QString &serverId, const QString &command) const;
    void executeCommand(const QString &serverId, const QString &command, const QJsonArray &arguments,
                        std::function<void(bool ok, const QString &error)> done);
    // Location / LocationLink, or an array of them, as places in files.
    static QVector<LspLocation> locationsOf(const QJsonValue &value);
    // textDocument/formatting, waited for with a local event loop (save must stay synchronous). False when no running
    // server formats this document, it timed out or failed; *edits may be empty when the text is already formatted.
    bool formatting(Document *doc, int tabSize, bool spaces, int timeoutMs, QVector<LspTextEdit> *edits);
    // Applies the action; an action the server left unfinished (no edit, no command) is resolved first (codeAction/resolve).
    void runCodeAction(Document *doc, const LspCodeAction &action, std::function<void(bool)> done);
    // Applies a WorkspaceEdit the server sends (workspace/applyEdit) or a code action carries; returns whether it went through.
    void setApplyEditHandler(std::function<bool(const QJsonObject &edit)> handler) { m_applyEdit = std::move(handler); }

    // Drops diagnostics QODE knows to be wrong before anything sees them (editor, Problems, the chat): true = hide. Called
    // with the file and each diagnostic of a report; MainWindow hides the Kotlin server's false errors in Android code.
    void setDiagnosticFilter(std::function<bool(const QString &path, const LspDiagnostic &d)> filter) { m_diagFilter = std::move(filter); }
    // Runs the filter again over what the servers last reported for `path` (what it hides has changed).
    void refilterDiagnostics(const QString &path);
    QVector<LspDiagnostic> diagnostics(const QString &path) const { return m_diagnostics.value(path); }
    // Every file with diagnostics (the chat's get_problems and its state line); a file that is not open keeps its last report.
    QStringList diagnosticPaths() const { return m_diagnostics.keys(); }
    int diagnosticCount(int severity) const;
    // For a check right after an edit (the QODE chat): whether a server is meant to handle the file (it may still be
    // starting or be missing), and the pending changes sent at once. syncNow returns the document version the servers now
    // have, -1 when no server holds it. diagnosticsVersion is the newest version the file's main server reported
    // diagnostics for (a report counts even when nothing changed; -1 = none yet), so diagnosticsVersion >= syncNow means
    // the diagnostics describe the current text.
    bool tracks(Document *doc) const { return m_tracked.contains(doc); }
    int syncNow(Document *doc);
    int diagnosticsVersion(Document *doc) const;

signals:
    void statusChanged();
    void inlayHintsRefresh();   // a server wants its hints fetched again (workspace/inlayHint/refresh, new settings)
    void serverDataRefresh(); // workspace/semanticTokens|foldingRange|codeLens/refresh: ask for the file-wide data again
    void renameRequested(const QString &path, int line, int column); // "Extract to function" asks for a rename of the new name
    void buildSyncFinished(const QString &serverName); // the re-import ended
    void diagnosticsChanged(const QString &path);
    void diagnosticsReported(const QString &path); // also when they did not change (see diagnosticsVersion)
    // The Kotlin / Java server started in a Gradle project whose Gradle no installed JDK runs, or whose toolchain is not
    // installed: its import fails, so it knows none of the project's classes (JdkScanner::needsOf says what is missing).
    void gradleJdkMissing(const QString &serverName);
    // rust-analyzer started without rustup's rust-src component: it cannot resolve anything from std.
    void rustSrcMissing();
    // A server's import of the build failed ("Unable to import a Gradle project", kotlin-lsp): it knows none of the
    // project's classes. `logFile` is the server's own log, which has the reason (empty when the server has none).
    void buildImportFailed(const QString &serverId, const QString &logFile);

private:
    struct Server {
        const LspServerSpec *spec = nullptr;
        LspClient *client = nullptr;
        ServerState state;
        int restarts = 0;
        int refreshGen = 0;       // debounces workspace/diagnostic/refresh bursts
        int syncGen = 0;          // invalidates the pending "did anything start?" check
        bool syncSawProgress = false;
        struct Progress {
            QString title, text; // text: what is shown ("Importing Gradle project — app 40%")
            int percent = -1;
            quint64 order = 0;   // when it last changed: the newest is shown
        };
        QHash<QString, Progress> progress; // $/progress token (jdtls: report id) -> running operation
        QStringList lastLog;               // the log of the process that stopped (Show Server Log after a crash)
        QString gradleJdk;                 // jdtls: the JDK its Gradle import runs on (java.import.gradle.java.home)
        QString cacheDir;                  // {cache}: the server's folder for indexes and logs, "" when it has none
        QString importScript;              // kotlin-lsp: QODE's init script for its Gradle import (see startServer)
    };
    struct Tracked {
        QString uri, path, serverId; // serverId: the file's main server
        QStringList companions;      // ids of companion servers that also hold this document
        QSet<QString> openOn;        // servers that have received didOpen (cleared per server when it stops)
        int version = 0;
        bool dirty = false;
        bool pullDue = false;
        int reported = -1; // newest version the main server reported diagnostics for
        QString sent; // the text every server holding the document has: didChange sends only what differs from it
        // The main server's last semantic tokens (raw numbers) and their resultId: the next request asks for a delta.
        QString tokensResultId;
        QVector<quint32> tokensData;
        bool opened() const { return openOn.contains(serverId); }
        QStringList servers() const { return QStringList{serverId} + companions; }
    };

    Server *ensureServer(const LspServerSpec &spec, const QString &filePath);
    void sendJsonSchemas(Server &s);
    void startServer(Server &s, const QString &rootPath);
    void stopServer(Server &s);
    void onServerReady(const QString &id);
    void onServerStopped(const QString &id, bool crashed);
    void progressChanged(Server &s);
    void updateProgressState(Server &s); // ServerState::progress / percent / operations from Server::progress
    quint64 m_progressOrder = 0;
    void scheduleStatusChanged();
    bool m_statusPending = false;
    QStringList jvmBuildFiles() const;
    void onNotification(const QString &id, const QString &method, const QJsonValue &params);
    void storeDiagnostics(const QString &path, const QString &serverId, const QVector<LspDiagnostic> &list);
    void track(Document *doc);
    void untrack(Document *doc, bool sendClose);
    void sendOpen(Document *doc, Tracked &t, const QString &serverId);
    // Every running server holding the document, main server first.
    QList<LspClient *> readyClientsFor(Document *doc, QString *uri);
    void flushChanges(bool pull = true);
    void flushDocument(Document *doc, Tracked &t, bool pull);
    void setStatus(Server &s, Status status, const QString &detail = {});
    QString rootFor(const QString &filePath) const;
    LspClient *readyClientFor(Document *doc, QString *uri);
    void clearDiagnosticsFor(const QString &path, const QString &serverId = {}); // empty id = every server
    void setDiagnosticsFor(const QString &path, const QJsonArray &list, const QString &serverId);
    void noteReported(const QString &path, const QString &serverId, int version); // version -1 = the current one
    void publishMerged(const QString &path);
    void pullDiagnostics(Document *doc); // servers with diagnosticProvider (Kotlin) are asked instead of pushing

    // clangd + include paths: a copy of the project's compile_commands.json with the extra -I flags added, kept in
    // the cache (never in the project) and rebuilt when the original changes. Returns its folder, "" for none.
    QString preparePatchedDatabase(const QString &root);
    void rewritePatchedDatabase();

    QString m_root;
    QString m_patchSource, m_patchTarget;
    QFileSystemWatcher *m_dbWatcher = nullptr;
    QTimer *m_dbTimer = nullptr;
    QJsonArray m_jsonSchemas;
    std::function<bool(const QString &path, const LspDiagnostic &d)> m_diagFilter;
    QHash<QString, QHash<QString, QVector<LspDiagnostic>>> m_diagUnfiltered; // path → server → as reported (refilter)
    QJsonObject tsPreferences() const;
    QPointer<LspClient> m_signatureClient;
    int m_signatureRequest = 0;
    QHash<QString, Server> m_servers;
    mutable QHash<QString, QPair<QString, QElapsedTimer>> m_locateCache; // servers(): not-running servers' executable lookups
    QHash<Document *, Tracked> m_tracked;
    QHash<QString, QVector<LspDiagnostic>> m_diagnostics;                    // merged over all servers
    QHash<QString, QHash<QString, QVector<LspDiagnostic>>> m_diagBySource;  // path -> server id -> its diagnostics
    QTimer *m_changeTimer;
    bool handleApplyEdit(const QJsonObject &edit);
    std::function<bool(const QJsonObject &)> m_applyEdit;
    bool m_capturing = false; // unusedImports() is running: the next workspace/applyEdit is recorded, not applied
    QJsonObject m_captured;
    QVector<QPair<QPointer<LspClient>, int>> m_completionRequests; // in flight, so a newer request can cancel them
};
