#pragma once

#include <QByteArray>
#include <QFont>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QVariant>

class SettingsManager : public QObject
{
    Q_OBJECT
public:
    static SettingsManager &instance();

    QFont editorFont() const; // already scaled by the UI zoom
    int baseEditorFontSize() const;
    void setEditorFont(const QFont &font);

    // Interface zoom (the whole app, editor included) in percent (50-400), kept per project while one is open (the global default otherwise).
    int uiZoom() const;
    void setUiZoom(int percent);
    int scaled(int px) const { return qRound(px * uiZoom() / 100.0); } // a fixed pixel size at the current zoom

    int tabSize() const;
    void setTabSize(int size);

    bool useSpaces() const;
    void setUseSpaces(bool on);

    bool wordWrap() const;
    void setWordWrap(bool on);

    // --- Saving -----------------------------------------------------------
    enum AutoSaveMode { AutoSaveOff = 0, AutoSaveAfterDelay = 1, AutoSaveOnFocusChange = 2 };
    int autoSaveMode() const;
    void setAutoSaveMode(int mode);
    int autoSaveDelayMs() const; // AutoSaveAfterDelay, 100..2000 ms
    void setAutoSaveDelayMs(int ms);
    bool trimTrailingWhitespace() const;
    void setTrimTrailingWhitespace(bool on);
    bool insertFinalNewline() const;
    void setInsertFinalNewline(bool on);
    bool autoActivateVenv() const; // activate a project's Python venv in new terminals
    void setAutoActivateVenv(bool on);
    QString terminalShell() const; // the program new terminals run, "" = the default (Windows: chosen in the + menu)
    void setTerminalShell(const QString &program);
    bool formatOnSave() const;
    void setFormatOnSave(bool on);
    // Language server actions run before a save (Edit > Source Actions), per project like Format on Save.
    bool fixOnSave() const;            // source.fixAll: ESLint / TypeScript fixes
    void setFixOnSave(bool on);
    bool organizeImportsOnSave() const;
    void setOrganizeImportsOnSave(bool on);

    // Language server decorations in the editor.
    bool inlayParameterHints() const;  // parameter names in front of arguments (off by default)
    void setInlayParameterHints(bool on);
    bool inlayTypeHints() const;       // inferred types after variables, return types (off by default)
    void setInlayTypeHints(bool on);
    bool symbolHighlight() const;      // tint the other uses of the symbol under the caret
    void setSymbolHighlight(bool on);
    bool lightBulb() const;            // quick-fix bulb in the gutter
    void setLightBulb(bool on);
    bool codeLenses() const;           // "▶ Run | Debug", "3 references" after declarations (on by default)
    void setCodeLenses(bool on);
    bool semanticHighlighting() const; // identifiers coloured by what the language server says they are (on by default)
    void setSemanticHighlighting(bool on);

    bool showBreadcrumbs() const;
    void setShowBreadcrumbs(bool on);

    bool showHiddenFiles() const; // explorer: dot files and folders
    void setShowHiddenFiles(bool on);
    bool showMinimap() const;
    void setShowMinimap(bool on);

    // Bookmarked lines (0-based) per absolute file path (current project).
    QHash<QString, QList<int>> bookmarks() const;
    void setBookmarks(const QHash<QString, QList<int>> &bookmarks);
    // Terminal tabs of the project: one entry per tab, the name the user gave it or "" for the automatic one.
    // Debugger breakpoints: path -> 0-based lines (per project).
    QHash<QString, QList<int>> breakpoints() const;
    void setBreakpoints(const QHash<QString, QList<int>> &breakpoints);
    // The JDK the project's terminals and runs use (its home folder; "" = the system default). Per project.
    QString projectJdk() const;
    void setProjectJdk(const QString &home);
    // The Android SDK QODE uses when the project's local.properties names none (AndroidSdk::root): the project's choice,
    // else the global one; "" = none chosen (ANDROID_HOME, Android Studio's SDK, the default folder). QODE hands it to
    // Gradle as ANDROID_HOME. `forProject` picks the scope; "" clears it.
    QString androidSdk() const;
    bool androidSdkIsProjects() const; // the value comes from the project's settings
    void setAndroidSdk(const QString &path, bool forProject);
    // The Android build variant the project's Run / Build commands use ("freeDebug"); "" = the default (debug). Per project.
    QString androidVariant() const;
    void setAndroidVariant(const QString &variant);
    // Generate Signed Bundle / APK…'s last choices (module, variant, format, keystore file, key alias); never a password.
    // Per project.
    QJsonObject androidSigning() const;
    void setAndroidSigning(const QJsonObject &choices);
    // What Debug starts in a native project: {"program", "args", "cwd"} (program and cwd relative to the project when
    // inside it). Per project.
    // Device menu > Launch Activity or Deep Link…: {last: the last request, links: recent deep links, newest first}.
    // Strings that QODE translated and nobody reviewed yet: {"<res dir relative to the root>": {"values-de": [names]}}.
    QJsonObject stringsReview() const;
    void setStringsReview(const QJsonObject &review);
    QJsonObject composePreview() const; // the Compose Preview panel's options: {gallery, dark, largeFont}
    void setComposePreview(const QJsonObject &options);
    QJsonObject androidLaunch() const;
    void setAndroidLaunch(const QJsonObject &state);
    QJsonObject debugProgram() const;
    void setDebugProgram(const QJsonObject &program);
    // What the breakpoints do beyond stopping, and the exception breakpoints (kept apart from "breakpoints", which stays
    // a plain line list): {"options": {path: {"<0-based line>": {condition, hitCount, log}}},
    // "exceptions": [{class, caught, uncaught}]}. Per project.
    QJsonObject breakpointExtras() const;
    void setBreakpointExtras(const QJsonObject &extras);
    // The Explorer's view of an Android project: the Android view (true, the default) or the folders as they are. Per project.
    bool explorerAndroidView() const;
    void setExplorerAndroidView(bool on);
    // The Android view folds packages that hold only one package ("com.example.app" on one row). Global, default on.
    bool compactPackages() const;
    void setCompactPackages(bool on);
    // The device Run / Debug install on (an adb serial, "emulator-5554"); "" = none chosen. Per project.
    QString androidDevice() const;
    void setAndroidDevice(const QString &serial);
    // The application module Run / Debug use when the build has several (a Gradle path, ":app"); "" = the main one.
    QString androidModule() const;
    // Live reload for the Android bar's Run (rebuild, reinstall and restart on every saved change). Per project, on by default.
    bool androidLive() const;
    // The Android build check after a save (AndroidCheck): on by default; the global choice, or the project's.
    bool androidBuildCheck() const;
    void setAndroidBuildCheck(bool on);
    void setAndroidLive(bool on);
    void setAndroidModule(const QString &path);

    QStringList terminalTabs() const;
    void setTerminalTabs(const QStringList &names);
    bool importsFolded(const QString &path) const;
    void setImportsFolded(const QString &path, bool folded);
    // Opening a file folds its license header (the comment above the first code) / its doc comments (/** … */).
    bool foldLicenseHeaders() const;
    void setFoldLicenseHeaders(bool on);
    bool foldDocComments() const;
    void setFoldDocComments(bool on);
    bool blameInline() const;
    void setBlameInline(bool on);
    bool blameGutter() const;
    void setBlameGutter(bool on);
    bool stickyScroll() const;
    void setStickyScroll(bool on);
    bool editPredictions() const; // Tab applies the edit the last one implies elsewhere
    void setEditPredictions(bool on);
    // Suggested next lines (ghost text) from a small fast model after a typing pause; off by default (sends code).
    bool ghostText() const;
    void setGhostText(bool on);
    bool indentGuides() const;
    void setIndentGuides(bool on);

    // Per-project data (theme/tab size/spaces/format-on-save/venv overrides, run commands, open files, bookmarks) lives in
    // ~/.config/QODE-AGENTIC/projects/<name>-<hash>.json, created when a project is opened. With no
    // project open these accessors work on a throwaway in-memory copy that is never saved.
    void setProject(const QString &root); // empty = no project
    QString projectFilePath() const;
    static QString projectFileFor(const QString &root); // that file for any project root (the welcome page reads it)
    // Folder next to the project's JSON file for bigger per-project data (AI chat sessions); empty without a project.
    QString projectDataDir() const;

    QString theme() const; // a theme id ("dark", "light" or a user theme); the project's override, else the global default
    void refreshTheme() { emit themeChanged(theme()); } // the active theme's colours changed (editor, file edit)
    QString configFilePath() const { return m_settings.fileName(); }
    void setTheme(const QString &theme); // sets the project's override while a project is open

    QByteArray windowGeometry() const;
    void setWindowGeometry(const QByteArray &geometry);

    QByteArray windowState() const;
    void setWindowState(const QByteArray &state);

    // Which left-panel sections are expanded (Explorer, Version Control, Search, Tasks); empty = default.
    QList<bool> sideSections() const;
    void setSideSections(const QList<bool> &expanded);

    int explorerWidth() const;
    void setExplorerWidth(int w);

    int terminalHeight() const;
    void setTerminalHeight(int h);

    bool sideBarVisible() const;
    void setSideBarVisible(bool v);

    // Window layout of the open project (sidebar, terminal, sections, editor splits); empty when
    // the project has none saved yet or no project is open.
    QJsonObject projectLayout() const;
    void setProjectLayout(const QJsonObject &layout);

    bool terminalVisible() const;
    void setTerminalVisible(bool v);

    QString lastProject() const;
    void setLastProject(const QString &path);

    QStringList openFiles() const;
    void setOpenFiles(const QStringList &files);

    QString activeFile() const;
    void setActiveFile(const QString &file);

    QString lastDirectory() const;
    void setLastDirectory(const QString &dir);

    QStringList recentProjects() const; // most recent first
    void addRecentProject(const QString &path);
    void removeRecentProject(const QString &path);
    void clearRecentProjects();

    QString runCommand(const QString &key) const; // per file type, see RunConfigDialog::keyFor
    void setRunCommand(const QString &key, const QString &command);
    QJsonObject expo() const; // per-project Expo choices: {dir: relative app folder, last: run configuration id, preview: WebPreview target id}
    void setExpo(const QJsonObject &config);
    // Dev server of a web project: {manager, script, port, command}; missing keys mean automatic.
    QJsonObject webServer() const;
    void setWebServer(const QJsonObject &config);
    // Values for the preview's dynamic routes, per preview target ("web", "expo:<folder>"): {"params": {name: value},
    // "paths": {"/blog/[slug]": "/blog/hello"}}, from the route form and the chat's preview_check_routes.
    // The codebase index of this project: {"paused": bool (no embedding requests), "embedOnly": [project-relative folders]}.
    // The QODE chat's command permissions (agent/CommandRules): prefixes run without asking (`allow`) or always asked
    // about; `project` = this project's (project JSON "commands"), else every project's (QODE settings).
    QStringList commandRules(bool project, bool allow) const;
    void setCommandRules(bool project, bool allow, const QStringList &prefixes);
    QJsonObject codeIndexOptions() const;
    void setCodeIndexOptions(const QJsonObject &options);
    QJsonObject routeValues(const QString &target) const;
    void setRouteValues(const QString &target, const QJsonObject &values);
    // Spring Boot application of the project: {profiles, port, arguments, command}; missing keys mean automatic.
    QJsonObject springRequests() const; // HTTP client: history, saved requests, draft
    void setSpringRequests(const QJsonObject &state);
    // Maven panel: offline / skip tests / profiles / module of the open project.
    QJsonObject mavenOptions() const;
    void setMavenOptions(const QJsonObject &options);
    QJsonObject springServer() const;
    void setSpringServer(const QJsonObject &config);
    // Ktor server of the project: {port, development, arguments, command, jvmArgs, env}; missing keys mean automatic.
    QJsonObject ktorServer() const;
    void setKtorServer(const QJsonObject &config);
    QJsonObject ktorRequests() const; // HTTP client of the Ktor panel: history, saved requests, draft
    void setKtorRequests(const QJsonObject &state);
    // The environment .http files are sent with (per project; "" = none).
    QString httpEnvironment() const;
    void setHttpEnvironment(const QString &name);

    // Language servers: executable override per server id ("" = look on PATH).
    QString lspServerPath(const QString &serverId) const;
    void setLspServerPath(const QString &serverId, const QString &path);

    // Compiler flags for the language server when the project has no compile database (raw text,
    // one flag per line, # comments). Per project; stored in the project's JSON file.
    QString lspFlagsText() const;
    void setLspFlagsText(const QString &text);

    // Extra C/C++ include folders for the language server (as typed: absolute, root-relative or with {project}).
    // Per project; stored in the project's JSON file.
    QStringList includePaths() const;
    void setIncludePaths(const QStringList &paths);

    // The Python venv (root-relative folder name) this project works with; empty = detect automatically.
    QString pythonVenv() const;
    void setPythonVenv(const QString &name);

    // Model used by the AI agent (global): a Gemini or Claude model id, any name is accepted.
    QString aiModel() const;
    void setAiModel(const QString &model);
    // Claude effort (low | medium | high | xhigh | max), global.
    // The model of the inline edit box (Ctrl+K, "/?"); Gemini until another one is picked there.
    QString inlineModel() const;
    void setInlineModel(const QString &model);
    QString aiEffort() const;
    void setAiEffort(const QString &effort);
    // The QODE chat's explore tool runs on the provider's fast model (Haiku, Flash-Lite) unless this is set: then on the
    // chat's own model. Global.
    bool aiExploreWithChatModel() const;
    void setAiExploreWithChatModel(bool on);
    // The shell the QODE chat's run_command uses (a Platform::chatShells id; "" = the default), global. Only Windows
    // offers a choice (PowerShell or Git Bash).
    QString aiShell() const;
    void setAiShell(const QString &id);
    // How the codebase index ranks by meaning, global: "embeddings" (Gemini embeddings, sends code sections to Google;
    // the default), "rerank" (Claude Haiku reorders each search's best keyword matches) or "off" (keywords only).
    // Read from the older ai/codeEmbeddings switch until it is set.
    QString codeMeaning() const;
    void setCodeMeaning(const QString &mode);
    // The welcome page's "Set up QODE chat" card was closed with Not now (global).
    bool chatSetupDismissed() const;
    // The QODE version that last ran ("" before the first start): an upgrade shows a What's new button once.
    QString lastSeenVersion() const;
    void setLastSeenVersion(const QString &version);
    void setChatSetupDismissed(bool dismissed);
    // The Claude Code view (global): "model", "permissionMode", "auth" (account | apiKey); "" when unset.
    QString claudeCode(const QString &key) const;
    void setClaudeCode(const QString &key, const QString &value);
    // Which page the chat area shows: "qode" or "claudeCode".
    QString chatPage() const;
    void setChatPage(const QString &page);

    // How "Copy as Image" draws code (CodeImage::Style as JSON), global.
    QJsonObject codeImage() const;
    void setCodeImage(const QJsonObject &style);

    QStringList recentCommands() const; // most recent first
    void setRecentCommands(const QStringList &commands);

signals:
    void editorSettingsChanged();
    void themeChanged(const QString &theme);
    void recentProjectsChanged();
    void saveSettingsChanged();
    void projectSettingsChanged(); // the open project changed, or a per-project toggle did

private:
    SettingsManager();
    QVariant projectValue(const QString &key, const QVariant &fallback) const;
    void setScopedValue(const QString &globalKey, const QString &projectKey, const QVariant &value);
    void saveProject() const;
    void migrateLegacyProjectData(const QString &root);

    QSettings m_settings;
    QString m_projectRoot;
    QJsonObject m_data; // the open project's JSON document
};
