#pragma once

#include "android/LaunchDialog.h"
#include "gradle/BuildDoctor.h"
#include "android/PreviewGallery.h"
#include "android/PreviewRenderer.h"
#include "debug/DebugTypes.h"
#include "git/GitTypes.h"
#include "lsp/LspManager.h"
#include "lsp/LspTypes.h"
#include "project/Project.h"

#include <QHash>
#include <QPair>
#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QSet>

#include <functional>

#include "lsp/JarSource.h"
#include <QPointer>
#include <QDialog> // QPointer<QDialog> m_androidSdkDialog needs the full type (Qt 6.4)

class CodeEditor;
class MachineTools;
class GhostText;
class DevServer;
class DevServerBar;
class ExpoBar;
class ExpoConfigDialog;
class ExpoSchema;
class DiffDialog;
class Document;
class QTimer;
class QProcess;
class PythonBar;
class GitPanel;
class MediaPanel;
class PackagesDialog;
class ReferencesDialog;
class CallHierarchyDialog;
class MarkdownPreview;
class GradlePanel;
class MavenCentral;
class MavenPanel;
class GamePanel;
class SpringBar;
class SpringPanel;
class KtorBar;
class AndroidBar;
class AndroidDevices;
class AndroidEmulators;
class AndroidAppDebug;
class AndroidRunner;
class AndroidCheck;
class AndroidLintState;
namespace ResourceXml {
struct Edit;
}
namespace AndroidResources {
struct Item;
}
class ResourceBrowser;
class DrawableGallery;
class Logcat;
class ComposePreviewPanel;
class LayoutlibSetup;
class LogcatPanel;
class LogCalls;
class ScreenRecorder;
class ProblemScanner;
class SignedBuild;
namespace BuildSize {
struct Inputs;
}
class AppDataDialog;
class BuildSizeDialog;
class KtorPanel;
class HttpPanel;
struct HttpResult;
struct BuildProblem;
struct FailedCommand;
class WebPreview;
class AiHub;
class GitRepository;
class LspManager;
class EditorManager;
class ProjectManager;
class ProjectExplorer;
class QLabel;
class QMenu;
class QSplitter;
class QStackedWidget;
class SideSections;
class BranchButton;
class QToolBar;
class QToolButton;
class QProgressBar;
class TerminalPanel;
class ProjectFiles;
class MoveController;
class SearchPanel;
class TasksPanel;
class ScriptCheck;
class DebugSession;
class DebugPanel;
struct DebugSourceBreakpoints;
struct SearchOptions;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void openInitialPaths(const QStringList &paths, bool restoreLastSession = true);

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void createActions();
    void createMenus();
    void createToolBar();
    void createStatusBar();
    void showEncodingMenu();   // the status bar's encoding: Reopen / Save with Encoding
    void showLineEndingMenu(); // the status bar's LF / CRLF
    void restoreSettings();
    void saveSession();
    QJsonObject currentLayout() const;
    void applyLayout(const QJsonObject &layout);
    void restoreSession();

    void newWindow();
    void newProject();
    bool createProjectVenv(const QString &root);
    void openProject();
    void openProjectPath(const QString &path);
    bool closeProject();
    void onProjectOpened(const Project &p);
    void onProjectClosed();

    void newFile();
    void openFile();
    void updateTitle();
    void updateStatus();
    void updateActions();
    void toggleTerminal();
    void showTerminal();
    void showMedia(const QString &path);
    void togglePreview();
    void updatePreview();
    void wirePreviewScroll();
    void followPreview();
    void openRightPanel();
    void hideMedia();
    // The right-hand island's panels are created when first used (see dev-docs/app.md, "Startup"); these create them.
    MediaPanel *mediaPanel();
    MarkdownPreview *markdownPreview();
    SpringPanel *springPanel();
    WebPreview *webPreview();
    bool rightPanelShows(const QWidget *panel) const; // the island is open on `panel` (false for one not created yet)
    void showInRightPanel(QWidget *panel);            // ends a Markdown / SVG preview and opens the island on `panel`
    void clearPreviews();                             // stops a video, drops the rendered Markdown
    void runCurrentFile();
    void runFile(); // the generic part of runCurrentFile (web server, project or file command)
    void configureRun();
    void updateRunToolbar();
    void onExpoChanged();            // Expo apps appeared / vanished: toolbar, web-server bar and JSON schemas follow
    void pushExpoSchemas();
    void runExpoCommand(const QString &command, const QString &id);
    void showExpoConfig();
    void showExpoSchemaCache();
    void updatePythonUi();
    void updateGradleUi();
    void toggleAiPanel();
    void toggleClaudeCode();
    void showWhatsNew();
    void noteUpdate(); // after an upgrade: a status bar button to the release notes, once
    void updateChatSetup(); // the welcome page's "Set up QODE chat" card: while no chat key is found
    void showMcpServers();
    void setAgentVisible(bool show);
    void setEditorColumnVisible(bool show);
    void toggleSpringPanel();
    // .http / .rest files (MainWindowHttp.cpp)
    void setupHttp();
    HttpPanel *httpPanel();
    void toggleHttpPanel();
    void showHttpPanel();
    void wireHttp(Document *doc, CodeEditor *ed);
    void updateHttpMarkers(Document *doc);
    void sendHttp(Document *doc, int line);
    void followHttp();
    void newHttpFile();
    void openTextInEditor(const QString &text);
    QString springBaseUrl() const;
    void toggleWebPreview();
    bool previewAvailable() const; // a web dev server, an Expo app or a Python web app to show
    void updatePreviewTargets();     // the web app and the Expo apps the preview can show
    void showPreviewTarget(const QString &id, bool start); // brings up the preview on this target (starting it if asked)
    void startPreviewTarget(const QString &id);
    void addSpringStarters();
    void newSpringComponent(int kind, const QString &dir);
    void newSpringCrud(const QString &dir);
    void updateSpringUi();
    bool springOwns(const QString &file) const; // F5 / Run for this file means the Spring Boot application
    // Ktor servers (MainWindowKtor.cpp)
    void setupKtorPanel();
    KtorPanel *ktorPanel();
    void setupKtorBar(QToolBar *tb);
    void setupPythonBar(QToolBar *tb); // MainWindowPythonServer.cpp
    bool ktorAvailable() const; // a Ktor server, and no Spring Boot application, in the project
    void updateKtorUi();
    void toggleKtorPanel();
    void addKtorPlugins();
    bool ktorOwns(const QString &file) const; // F5 / Run for this file means the Ktor server
    void toggleGradlePanel();           // shows the Python Packages button only while the project has a virtual environment
    void showPythonPackages();
    void restartPythonServer();
    QStringList unresolvedPythonImports(Document *doc, int startLine, int startColumn, int endLine, int endColumn) const;
    void askNestedWebProject(const QStringList &dirs);
    void about();
    void showStartupTime(); // Help > Startup Time: where the start went (StartupProfile)
    void showCommandPalette();
    void showGoToSymbol();
    void showQuickOpen(const QString &initialQuery = {});
    void noteRecentFile();
    void showSearch();
    void showTasks(bool bookmarks);
    void applyBookmarks(const QString &path, const QList<int> &lines);
    void gotoBookmark(bool next);
    QString lineTextOf(const QString &path, int line) const;
    void refreshRecentProjects();
    void openRecentProject(const QString &path);
    void replaceInFiles(const QStringList &paths, const SearchOptions &options, const QString &replacement);
    void forwardToFocus(const char *slot);

    // Language servers (LSP)
    void createLspMenu(QMenu *menu);
    void rebuildLspMenu();
    void updateLspStatus();
    void showLspInstallHelp(const QString &serverId);
    bool installLspServer(const QString &serverId); // false when the user closed the installer
    void removeLspServer(const QString &serverId);
    void restartApplication();
    void chooseLspServerPath(const QString &serverId);
    void showLspLog(const QString &serverId);
    void editCompilerFlags();
    void editIncludePaths();
    void syncBuildFiles();
    void goToDefinition(CodeEditor *editor, int line, int column, LspManager::Navigate what = LspManager::Navigate::Definition);
    void showWorkspaceSymbols();
    void showCallHierarchy();
    void showTypeHierarchy();
    void fetchLibrarySources(const JarSource::Coordinates &coords, CodeEditor *editor, int line, int column);
    void showCodeActions(Document *doc, CodeEditor *editor, int startLine, int startColumn, int endLine, int endColumn);
    bool applyWorkspaceEdit(const QJsonObject &edit);
    void removeUnusedImports(CodeEditor *editor);
    void renameSymbol();
    void findReferences();
    void showReferencesAt(CodeEditor *editor, int line, int column);
    // The list of places of Find References (also for "N references" / "N implementations" lenses); `symbol` titles it.
    void showLocations(const QString &symbol, const QVector<LspLocation> &locations, bool implementations = false);

    // "Fix with QODE" from a failed terminal command or Tasks > Problems (MainWindowFix.cpp)
    void createFixActions();
    void fixFailedCommand(const FailedCommand &failure);
    void fixProblems(const QList<BuildProblem> &problems);
    QList<QPair<QString, int>> fixLocations(const QString &text, const QString &folder) const;
    QString fixExcerpt(const QString &path, const QList<int> &lines) const;
    void startFixChat(const QString &display, const QString &intro, const QString &quote, const QString &quoteLead,
                      const QList<QPair<QString, int>> &spots, const QJsonArray &images = {});

    // C / C++: Switch Header/Source, Generate Definition, #include folders, terminal file links (MainWindowCpp.cpp)
    void createCppActions();
    void wireCpp(Document *doc, CodeEditor *editor);
    void switchHeaderSource();
    void generateDefinition();
    QString definitionActionTitle(Document *doc, CodeEditor *editor) const; // "" when the caret is not on a declaration
    QAction *m_switchHeaderAct = nullptr, *m_generateDefAct = nullptr;

    // Java / Kotlin: Kotlin scripts (F5, kotlinc check), main-function run markers, package fix, dependencies, JDK,
    // version status, Gradle task timings (MainWindowJvm.cpp)
    void createJvmActions();
    void setupJvm();
    void wireJvm(Document *doc, CodeEditor *editor);
    void updateMainMarkers(Document *doc);
    void showMainMenu(Document *doc, int line);
    void runMain(Document *doc, const QString &mainClass, bool debug);
    // Runs (or debugs) the tests of a class, or one test when `method` is set, with the project's Gradle / Maven.
    void runTest(Document *doc, const QString &testClass, const QString &method, bool debug);
    bool runKotlinScript(Document *doc, bool debug); // false when the file is no Kotlin script
    void checkPackage(Document *doc);
    QList<QPair<QString, std::function<void()>>> localCodeActions(Document *doc, CodeEditor *editor);
    void showDependencies(bool updates);
    void showJdkManager();
    void setupMachineTool(const QString &id); // the welcome page's "Your machine" chips
    void pruneKotlinIndexes(); // unused Kotlin server indexes, once a day in the background
    QString jdkStartupCommand(const QString &shell) const;
    void updateJvmStatus();
    // The Kotlin / Java server cannot import the Gradle build (no installed JDK runs its Gradle, or its toolchain is
    // missing): explains it once per project and session and offers a JDK download or a Gradle upgrade.
    void offerJdkFix(const QString &serverName);
    void offerRustSrc();
    // After New Project: offers to set up the language servers a template asks for that are not installed (one question;
    // servers sharing an install are set up together).
    void offerTemplateServers(const QStringList &servers, const QString &title, const QString &text, const QString &details);
    // Downloads Eclipse Temurin `major` into ~/.jdks (JdkInstaller) with a progress dialog; with `useForProject` it
    // becomes the project JDK and the Java / Kotlin servers restart with it.
    void downloadJdk(int major, bool useForProject);
    void projectJdkChanged(); // terminals offered a restart, Java / Kotlin servers restarted
    void restartJvmServers(); // the running Kotlin / Java servers, so they import the build again with the current JDK
    void runInTerminal(const QString &command, const QString &workDir = QString()); // Gradle commands get the task-timing script
    void applyDiagnostics(const QString &path); // language server + kotlinc script check
    QAction *m_debugAct = nullptr, *m_resumeAct = nullptr, *m_pauseAct = nullptr, *m_stepOverAct = nullptr, *m_stepIntoAct = nullptr;
    QAction *m_stepOutAct = nullptr, *m_stopDebugAct = nullptr, *m_breakpointAct = nullptr, *m_debugPanelAct = nullptr;
    QAction *m_dependenciesAct = nullptr, *m_depUpdatesAct = nullptr, *m_jdkAct = nullptr;
    ScriptCheck *m_scriptCheck = nullptr;
    QWidget *m_jvmStatus = nullptr;
    QToolButton *m_kotlinBtn = nullptr, *m_javaBtn = nullptr, *m_buildToolBtn = nullptr;
    QSet<QString> m_chmodAsked; // scripts whose missing exec bit was already offered this session
    QSet<QString> m_jdkFixOffered; // projects whose missing JDK was already explained this session

    // Android (MainWindowAndroid.cpp): Project > Android SDK…, the AGP and API buttons of the status bar with their
    // compatibility checks (AGP vs Gradle wrapper, JDK and compileSdk; Compose vs Kotlin; the platform installed in the
    // SDK), the build variant button (Run / Build commands follow it), the Android bar
    void createAndroidActions();
    void showAndroidSdk();
    void updateAndroidStatus(const QString &root, const QString &wrapperGradle, int jdkMajor, const QString &kotlin);
    void agpClicked();
    void chooseAndroidVariant();
    void setAndroidVariant(const QString &variant);
    // Build files or the manifest changed outside QODE (git checkout, another editor): the status bar again.
    void refreshAndroidIfChanged();
    // True for a file inside an Android module: its main functions do not run on the desktop JVM.
    bool inAndroidModule(const QString &path) const;
    // ANDROID_HOME for what QODE starts, when the project's SDK is one Gradle would not find by itself (AndroidSdk::exportRoot).
    void applyAndroidEnvironment(const QString &root);
    // The Android bar (module / variant / device, Run, Debug, Stop, Restart, outputs) and what it runs on a device.
    struct AndroidTarget {
        QString root, module, moduleDir, variant, appId, activity, serial, deviceLabel, adb, gradle;
        bool debuggable = false;
    };
    void setupAndroidBar(QToolBar *tb);
    void updateAndroidBar(const QString &root);
    bool androidAvailable() const; // an Android app module in the project: the Android bar replaces Run / Debug
    bool androidOwns(const QString &file) const; // F5 means install and start the app
    // The app module, variant, application id, launcher activity and (with needDevice) the device for Run / Debug /
    // Stop; calls `then` once the device list is known, or says in the status bar why there is none (and calls `failed`
    // with it; then no device menu pops up). `module`: that app module instead of the one chosen in the bar.
    void withAndroidTarget(bool needDevice, const std::function<void(const AndroidTarget &)> &then, const QString &module = QString(),
                           const std::function<void(const QString &)> &failed = {});
    void runAndroid();
    void debugAndroid();
    void stopAndroid();
    void restartAndroid();
    // A run command with the chosen device: ANDROID_SERIAL=<serial> before Gradle, `adb -s <serial>` (unchanged when
    // no device is known or the command names one).
    QString withAndroidDevice(const QString &command) const;
    QString androidDeviceSerial() const; // the chosen device if online, else the only online one, else ""
    // Tests in an Android module: unit tests (src/test*) through test<Variant>UnitTest, instrumented ones (src/androidTest*)
    // through connected<Variant>AndroidTest on the device. False when `file` is not in an Android module.
    bool runAndroidTest(Document *doc, const QString &testClass, const QString &method, bool debug);
    QStringList androidOutputs() const; // the variant's built APK / AAB files, newest first
    QString androidApkDir(const QString &moduleDir, const QString &variant) const; // build/outputs/apk/<flavors>/<buildType>
    // Run / Debug / live reload through AndroidRunner; its output goes to the Logcat panel's Run page and Problems.
    // `composable` (and its parameter provider): show that Compose preview (ui-tooling's PreviewActivity) instead of the
    // launcher activity.
    void startAndroidRunner(const AndroidTarget &t, bool live, bool waitForDebugger, const QString &composable = QString(),
                            const QString &provider = QString());
    // Debug on the device: the debugger waits for the app (am start -D), then the build starts it.
    void beginAndroidDebug(const AndroidTarget &t, const QString &composable = QString(), const QString &provider = QString());
    // Compose helpers (MainWindowCompose.cpp): ▶ Run Preview on a @Preview function, and the manifest entry of an
    // activity made with New Kotlin Class/File.
    void runComposePreview(Document *doc, const QString &cls, const QString &function, const QString &provider, bool debug);
    // Asks to add debugImplementation(ui-tooling) to the module's build when it lacks it; false when it is still missing.
    bool ensureComposeTooling(const QString &root, const QString &ownBuildFile, const QString &appBuildFile, const QString &title,
                              const QString &why);
    void offerManifestActivity(const QString &activityClass, const QString &dir);
    // The Compose Preview panel (MainWindowComposePreview.cpp): the @Preview functions of the Kotlin file in the editor,
    // drawn with layoutlib (PreviewRenderer) after each Android build check, which then also runs QODE's qodePreviewInfo.
    ComposePreviewPanel *composePreviewPanel();
    void toggleComposePreview();
    void showComposePreview(const QString &focusKey = QString());
    bool composePreviewShown() const;
    void updateComposePreviewCards();   // the editor's file → cards (after edits, a switch of file)
    void refreshComposePreview(bool force = true); // build, then draw (force: every preview, cached or not)
    QStringList composePreviewCheckArgs(const QString &root); // for the build check while the panel shows
    void composePreviewBuilt(bool compiled, bool failedToRun, const QString &reason);
    void renderComposePreviews();
    void composePreviewRendered(const PreviewRenderer::Result &result);
    void composePreviewNoticeAction();
    QString composePreviewInfoFile(const QString &root, const QString &module) const;
    void translateStrings(const QString &system, const QString &prompt, std::function<void(const QString &reply, const QString &error)> done);
    void composePreviewSnapshot();      // the module's sources as the build starting now compiles them
    void composePreviewFailed(const QString &why); // the chat's compose_previews waits no longer
    QJsonObject ideComposePreviews(const QJsonObject &args);
    struct PreviewItem {
        QString key, composable, provider, title, file;
        int providerIndex = 0, line = 0;
        ComposePreview::Config config;
    };
    ComposePreviewPanel *m_previewPanel = nullptr;
    PreviewRenderer *m_previewRenderer = nullptr;
    LayoutlibSetup *m_layoutlibSetup = nullptr;
    QAction *m_composePreviewAct = nullptr;
    QTimer *m_previewCardsTimer = nullptr;
    QList<PreviewItem> m_previewItems;
    QHash<QString, int> m_previewCounts; // composable + configuration → values of its @PreviewParameter provider
    QString m_previewFile, m_previewModule, m_previewVariant;
    int m_previewNotice = 0;             // what the notice's button does (PreviewNotice in the .cpp)
    bool m_previewBuildPending = false;  // a build for the previews is wanted (runs when the check may)
    bool m_previewGallery = false, m_previewDark = false, m_previewLargeFont = false; // the panel's options (per project)
    bool m_previewForce = false;         // the next render draws every preview (Refresh)
    int m_previewGeneration = 0;         // renderComposePreviews calls (a newer one ends an older one's loop)
    // Drawn previews by hash: the dependency closure of the preview's file as the classes were compiled from it (a
    // snapshot taken when the build check starts, made current when it compiles) plus the module's shared stamp.
    PreviewGallery::Cache m_previewCache;
    QHash<QString, QString> m_previewSnapshot, m_previewCompiled; // file → text (pending build / last compiled)
    QString m_previewSnapshotModule, m_previewCompiledModule;
    QHash<QString, QByteArray> m_previewHashes; // key → the hash its render is stored under ("" = not stored)
    struct {
        bool active = false, building = false;
        QStringList files;     // the previews of these files
        QSet<QString> waiting; // keys not drawn yet
        QHash<QString, PreviewRenderer::Result> results;
        QString error;
    } m_previewTool;
    void setupAndroidRunner();
    void pollAndroidApp();     // pidof the app on the device: Stop / Restart, the log's pids
    void updateAndroidLogcat(); // the log follows the device
    void updateAndroidSdkTools(const QString &root); // the bar's SDK state, adb and the emulator from the project's SDK
    void recheckAndroidSdk(); // updateJvmStatus when the SDK or its adb appeared / went since (ANDROID_HOME, bar, status)
    void refreshAndroidAppUid(int pid); // the app's uid for the log's "This app" (asked again for each new process)
    void fixAndroidCrash(const QString &trace, qint64 seq); // "Fix with QODE" on a crash in the log (MainWindowFix.cpp)
    // "Fix with QODE" on the preview's notice: the dev server's error overlay, a hydration error, a crash (MainWindowFix.cpp)
    void fixPreviewError(const QString &title, const QString &message, const QString &report);
    void fixDebugException(); // "Fix with QODE" on the debug panel's uncaught exception (MainWindowFix.cpp)
    void fixHttpRequest(const HttpResult &result); // "Fix with QODE" on a failed .http request's response (MainWindowFix.cpp)
    void fixGradleBuild(); // "Fix with QODE" on the Gradle panel's failed build (MainWindowFix.cpp)
    void resolveConflicts(const QStringList &paths); // "Resolve with QODE" on merge conflicts (MainWindowFix.cpp)
    // The Android build check after a save, the Kotlin server's false errors in Android code, and AGP's Compose Preview
    // task that breaks the server's import (MainWindowAndroidCheck.cpp).
    void setupAndroidCheck();
    void scheduleAndroidCheck(const QString &savedFile);
    void runAndroidCheck();
    void androidCheckFinished(bool compiled, bool failedToRun, const QString &reason);
    bool androidBuildBusy() const; // a build of the user's runs (Run, live reload, Gradle in the terminal)
    bool hideAndroidDiagnostic(const QString &path, const LspDiagnostic &d);
    QVector<LspDiagnostic> androidCheckDiagnostics(const QString &path, const QVector<LspDiagnostic> &shown) const;
    void restartKotlinForResources(); // once the R class first exists: the server reads it only when it imports the build
    void androidImportFailed(const QString &serverId, const QString &logFile);
    QStringList composePreviewGaps(const QString &root) const; // what the build lacks for AGP's Compose Preview task
    void fixComposePreviewTask();
    AndroidCheck *m_androidCheck = nullptr;
    QTimer *m_androidCheckTimer = nullptr;
    QAction *m_androidCheckAct = nullptr;
    bool m_androidCheckDue = false;       // a save came while a build of the user's ran: check once it ends
    int m_androidCheckErrors = -1;        // errors of the last check (-1: none ran)
    QSet<QString> m_androidHiddenR;       // files whose unresolved R references the filter hides
    qint64 m_androidRStamp = 0;           // R.jar's time when the Kotlin server first had it (ms; 0: no R class yet)
    QString m_composePreviewFailed;       // ":app" when the Kotlin server's import failed on the Compose Preview task
    mutable QHash<QString, bool> m_androidPathCache; // inAndroidModule for the filter (cleared when the build changes)
    // Android lint (MainWindowAndroidLint.cpp): lint<Variant> in the terminal, its report in Problems and the editor
    // (findings follow the text while it is edited), Alt+Enter fixes and suppressions, the baseline.
    void setupAndroidLint();
    void runAndroidLint();
    void loadAndroidLint(bool announce); // reads the reports that changed since they were last read
    void clearAndroidLint();
    void markLintHandled(const QList<int> &issues); // fixed / suppressed in the editor: out of Problems and the editor
    QVector<LspDiagnostic> androidLintDiagnostics(const QString &path);
    QList<QPair<QString, std::function<void()>>> androidLintActions(Document *doc, CodeEditor *editor);
    void createAndroidLintBaseline();
    QObject *androidLintSource() const; // the findings' key in Tasks > Problems
    // The permission helper (MainWindowAndroidPermissions.cpp): calls needing a permission the manifest lacks are
    // warnings; Alt+Enter adds the uses-permission lines and the run-time request.
    void setupAndroidPermissions();
    QString androidManifestFor(const QString &path, QSet<QString> *declared) const;
    QVector<LspDiagnostic> androidPermissionDiagnostics(const QString &path);
    QList<QPair<QString, std::function<void()>>> androidPermissionActions(Document *doc, CodeEditor *editor);
    // Release builds (MainWindowAndroidRelease.cpp): New Keystore…, Generate Signed Bundle / APK… (the key handed to
    // Gradle as AGP's injected signing properties, R8 turned on at the user's click, R8's report and missing rules).
    void newAndroidKeystore();
    void generateSignedBuild();
    // Turns R8 on for `buildType` of the module (Gradle path) after a confirmation; true when the build file changed.
    bool enableAndroidShrinking(const QString &module, const QString &buildType);
    // Appends `rules` the module's rule file lacks (AndroidProject::Module::keepRulesFile; created when missing). True
    // when the file has them afterwards.
    bool addAndroidKeepRules(const QString &module, const QStringList &rules, const QString &comment);
    void reapplyAndroidDiagnostics(); // open Kotlin / Java files: their QODE hints again
    // Keep rules (MainWindowAndroidRelease.cpp, android/KeepRuleCheck): calls that find classes by name (Gson, Moshi,
    // Firebase, Class.forName, getMethod) where R8 renames the class are warnings; Alt+Enter adds the keep rule.
    void setupAndroidKeepRules();
    QVector<LspDiagnostic> androidKeepRuleDiagnostics(const QString &path);
    QList<QPair<QString, std::function<void()>>> androidKeepRuleActions(Document *doc, CodeEditor *editor);
    struct KeepRuleFinding {
        int start = 0, length = 0;
        QString library, qualified, member, rule, message, module;
    };
    QList<KeepRuleFinding> androidKeepRuleFindings(const QString &path, const QString &text) const;
    // A rule file (.keep / .pro) of an Android module: rules that keep far more than needed (KeepRuleCheck::broadRules).
    QVector<LspDiagnostic> androidRuleFileDiagnostics(const QString &path);
    // A crash of a release build in the source names: decoded with the app module's newest mapping.txt (Retrace);
    // {decoded, note} or empty when the trace has no renamed class.
    QStringList androidRetrace(const QString &trace) const;
    // Save Signing in Build…: keystore.properties (git-ignored, owner-only) and a signingConfigs block that reads it.
    bool saveAndroidSigning(const QString &module, const QString &buildType, const QString &storeFile, const QString &storePassword,
                            const QString &keyAlias, const QString &keyPassword);
    QAction *m_androidKeystoreAct = nullptr;
    QAction *m_androidSignedAct = nullptr;
    // Build size report (MainWindowAndroidRelease.cpp, android/BuildSize): an APK / AAB by category and library, with
    // the changes since the previous build; recorded after each signed build.
    void showAndroidBuildSize(const QString &file = QString());
    void recordAndroidBuildSize();
    QString newestAndroidRelease() const;
    BuildSize::Inputs androidSizeInputs(const QString &file) const;
    QString androidSizeKey(const BuildSize::Inputs &inputs) const;
    QAction *m_androidSizeAct = nullptr;
    QPointer<BuildSizeDialog> m_buildSizeDialog;
    // App Data (MainWindowAndroidDevices.cpp, android/AppDataDialog): the app's private files on a device through run-as.
    void showAndroidAppData(const QString &serial = QString());
    QAction *m_androidAppDataAct = nullptr;
    QPointer<AppDataDialog> m_appDataDialog;
    QPointer<QDialog> m_signedBuildDialog;
    SignedBuild *m_signedBuild = nullptr;
    ProblemScanner *m_signedProblems = nullptr;
    AndroidLintState *m_lint = nullptr;
    QAction *m_androidLintAct = nullptr;
    QAction *m_androidLintBaselineAct = nullptr;
    // Android resources (MainWindowAndroidRes.cpp): R.<type>. / @<type>/ completion, Go to Definition of resources and
    // the manifest's class names, colour swatches in resource XML and Compose code, vector drawable preview.
    void wireAndroidResources(Document *doc, CodeEditor *ed);
    bool androidResourceDefinition(CodeEditor *editor, const QString &path, int line, int column); // true: handled
    bool androidColors(Document *doc, CodeEditor *editor);      // true: the swatches are QODE's own (no server asked)
    bool androidPickColor(CodeEditor *editor, int index);       // true: handled
    QString androidVectorSvg(const QString &path, const QString &text, QString *error) const;
    // Changing resources (MainWindowResources.cpp). Every edit of a values file is a splice of its text (ResourceXml):
    // through the open document (one undo step, saved when it had no unsaved changes) or written to the file (local
    // history keeps the version before). A missing file is created from "" with its folder.
    bool applyResourceEdits(const QString &path, const QList<ResourceXml::Edit> &edits, QString *error = nullptr);
    QString resourceText(const QString &path) const; // the open document's text, else the file's
    // The Resources section of the left panel (shown in Android projects).
    void setupResourceBrowser();
    void updateResourceBrowser(const QString &root);
    QString androidResDir(const QString &moduleDir) const; // <module>/src/main/res ("" module: the main module)
    void openResourceDeclaration(const QString &file, int line, const QString &name);
    // New value resource through NewResourceDialog (name / value filled in when given); `added` gets the name used.
    bool addAndroidResource(const QString &kind, const QString &moduleDir, const QString &name = QString(), const QString &value = QString(),
                            QString *added = nullptr);
    void deleteAndroidResources(const QList<AndroidResources::Item> &decls);
    ResourceBrowser *m_resBrowser = nullptr;
    int m_resSection = -1;
    // Values files shown as tables (ValuesTable, through the editor's Table switch): strings with their translations,
    // colours, dimens. `mode` is a ValuesTable::Mode, -1 when the file has no table.
    void setupValuesTables();
    bool valuesTableMode(const Document *doc, int *mode);
    void openValuesTable(const QString &type, const QString &moduleDir, const QString &select = QString());
    struct ValuesMode {
        int revision = -1;
        int mode = -1;
    };
    QHash<const Document *, ValuesMode> m_valuesModes;
    std::function<void(const QString &type, const QString &name)> m_renameResource; // set by the rename feature
    // Drawables: the gallery, Vector from SVG, Picture, Launcher Icon (MainWindowResources.cpp).
    void showDrawableGallery(const QString &moduleDir);
    void importAndroidDrawable(const QString &kind, const QString &moduleDir); // "svg", "picture", "launcher"
    QPointer<DrawableGallery> m_gallery;
    // Resources in code (MainWindowResActions.cpp): Extract String Resource, Rename, Find Usages, value hints.
    struct ResUse {
        QString path;
        int start = 0, length = 0; // the name (or R field) in the file's text
        int line = 0, column = 0;  // 0-based
        QString lineText;
        bool declaration = false; // name="…" of a values element
    };
    // Every R.<type>.<field> (Kotlin / Java) and @<type>/<name> (XML) in the Android modules' src/ folders, plus the
    // values declarations when `declarations`.
    QList<ResUse> androidResourceUses(const QString &type, const QString &name, bool declarations) const;
    void findAndroidResourceUsages(const QString &type, const QString &name);
    void renameAndroidResource(const QString &type, const QString &name);
    QList<QPair<QString, std::function<void()>>> androidResourceActions(Document *doc, CodeEditor *editor);
    QVector<LspInlayHint> androidResourceHints(Document *doc, int firstLine, int lastLine);
    // The android_resources tool's window side: list, get, missing_translations; plan_set / plan_remove answer with the
    // line edits the chat applies (and journals) itself.
    QJsonObject ideAndroidResources(const QJsonObject &args);
    LogcatPanel *logcatPanel();
    void toggleLogcat();
    // The device menu's actions and emulators (MainWindowAndroidDevices.cpp). `action` is an AndroidBar::DeviceAction.
    void androidDeviceAction(int action, const QString &serial);
    void startAndroidEmulator(const QString &avd, bool wipeData = false);
    void showAndroidEmulators(bool create); // Manage Emulators… / New Emulator… (android/AvdDialog)
    void pairAndroidWireless(); // the device menu's Pair Devices Using Wi-Fi…
    void recordAndroidScreen(const QString &serial, const QString &label);
    void takeAndroidScreenshot(const QString &serial, const QString &label);
    QString androidScreenshotFile(const QString &label) const;
    void pruneAndroidScreenshots();
    AndroidEmulators *m_androidEmulators = nullptr;
    QString m_androidPendingAvd; // an emulator started from the menu: chosen as the device once adb lists it
    AndroidRunner *m_androidRunner = nullptr;
    ProblemScanner *m_androidProblems = nullptr;
    Logcat *m_logcat = nullptr;
    LogcatPanel *m_logcatPanel = nullptr;
    LogCalls *m_logCalls = nullptr; // the project's Log calls, for Logcat's links to them
    ScreenRecorder *m_screenRecorder = nullptr; // the device menu's Record Screen (created on first use)
    QAction *m_logcatAct = nullptr;
    QTimer *m_androidAppPoll = nullptr;
    QTimer *m_androidSdkPoll = nullptr; // while adb is missing: notices an SDK / Platform-Tools installed meanwhile
    QString m_androidSdkTools;          // "<sdk>|<adb>" as updateAndroidSdkTools last found them
    bool m_androidPolling = false;
    QSet<QString> m_androidPsSerials; // devices without pidof (Android 6 and older): pollAndroidApp asks ps
    QString m_androidUidFor;          // serial, app id and pid the log's uid was asked for
    QString m_androidAppId; // the chosen module's application id for the chosen variant
    AndroidBar *m_androidBar = nullptr;
    QAction *m_androidBarAct = nullptr;
    AndroidDevices *m_androidDevices = nullptr;
    MachineTools *m_machineTools = nullptr; // created when the welcome page is first shown
    AndroidAppDebug *m_androidDebug = nullptr;
    bool m_androidSession = false; // the DebugSession running is the one attached through m_androidDebug
    qint64 m_androidBuildSince = 0; // an assemble / bundle started then: its output is announced when the build ends
    QAction *m_androidSdkAct = nullptr;
    QToolButton *m_agpBtn = nullptr, *m_androidApiBtn = nullptr, *m_androidVariantBtn = nullptr;
    QPointer<QDialog> m_androidSdkDialog;
    QPointer<QDialog> m_avdDialog;
    // Launch Activity or Deep Link… (MainWindowAndroidLaunch.cpp, android/LaunchDialog) and the chat's android_launch.
    void showAndroidLaunch();
    LaunchDialog::Targets androidLaunchTargets() const;
    void launchAndroid(const AppLaunch::Request &request, const std::function<void(const AppLaunch::Outcome &)> &done);
    QJsonObject ideAndroidLaunch(const QJsonObject &args); // state: true asks how the last one went
    QPointer<QDialog> m_androidLaunchDialog;
    // Project > Gradle Build Doctor… and the chat's gradle_doctor (MainWindowGradleDoctor.cpp, gradle/BuildDoctor).
    void showGradleDoctor();
    QList<BuildDoctor::Finding> gradleDoctorFindings(int *builds = nullptr) const;
    bool applyGradleProperty(const QString &key, const QString &value, QString *error);
    QJsonObject ideGradleDoctor(const QJsonObject &args); // fix: an id answers with the line edit for the chat to apply
    QPointer<QDialog> m_gradleDoctorDialog;
    QAction *m_gradleDoctorAct = nullptr;
    struct {
        bool running = false;
        QJsonObject result;
        qint64 logSeq = -1; // the log's last entry when it was sent
    } m_androidLaunchRun;

    // Java / Kotlin editing: Copy Reference, New Kotlin / Java class, Kotlin scratch files, completion of gradle.properties /
    // local.properties / gradle-wrapper.properties keys and of @file: annotations (MainWindowJvmEdit.cpp)
    void createJvmEditActions();
    void wireJvmEdit(Document *doc, CodeEditor *editor);
    void copyReference();
    void newJvmClass(const QString &dir, bool kotlin);
    void newScratchFile(const QString &kind); // "kts", "main.kts", "java"
    void fillScratchMenu();
    QString scratchDir() const;
    void scriptDependencySearch(CodeEditor *editor, const QString &query);
    QAction *m_copyRefAct = nullptr, *m_scratchAct = nullptr, *m_newKotlinAct = nullptr, *m_newJavaAct = nullptr;
    QMenu *m_scratchMenu = nullptr;
    MavenCentral *m_scriptCentral = nullptr;
    QTimer *m_scriptSearchTimer = nullptr;
    QPointer<CodeEditor> m_scriptSearchEditor;
    QString m_scriptSearchQuery;
    QHash<QString, QStringList> m_scriptSearchHits; // query (or "g:a:" for versions) -> "coordinate\tdetail"
    QSet<QString> m_scriptSearchPending;

    // Maven panel (MainWindowMaven.cpp)
    void setupMaven();
    MavenPanel *mavenPanel();
    void updateMavenUi();
    void toggleMavenPanel();
    MavenPanel *m_maven = nullptr;
    QAction *m_mavenAct = nullptr;

    // Game panel (MainWindowGame.cpp)
    GamePanel *gamePanel();
    void toggleGamePanel();
    GamePanel *m_gamePanel = nullptr;
    QAction *m_gameAct = nullptr;

    // Debugger (MainWindowDebug.cpp)
    void setupDebugger();
    DebugPanel *debugPanel();
    void startDebug();
    void launchDebug(const QString &command, const QString &target, const QString &workDir, int port);
    QString debugCommandFor(const QString &runCommand, int port) const; // a run command made to wait for the debugger
    // A Gradle init script that makes the program's JVMs (JavaExec), or with `tests` the test JVMs, wait for the debugger.
    QString debugInitScript(int port, bool tests = false) const;
    QList<DebugSourceBreakpoints> breakpointSpecs() const; // the files of m_debugLanguage
    void breakpointsEdited(Document *doc, CodeEditor *editor);
    void showDebugPanel();
    void clearExecutionLine();
    void updateDebugActions();
    QString resolveSource(const QString &pkgPath, const QString &sourceName) const;
    DebugSession *m_debug = nullptr;
    DebugPanel *m_debugPanel = nullptr;
    QHash<QString, QList<int>> m_breakpoints; // path -> 0-based lines (persisted)
    // Conditions, hit counts, log messages and exception breakpoints (MainWindowDebugBreakpoints.cpp).
    QHash<QString, QHash<int, QVariantMap>> m_breakpointOptions; // path -> 0-based line -> condition / hitCount / log (persisted)
    QList<DebugExceptionBreakpoint> m_exceptionBreakpoints;      // JVM (persisted)
    QStringList m_debugLog;  // the session's last logpoint lines (the chat's debug_state)
    QJsonArray m_debugEvals; // the session's last debug_evaluate results with their frame (the chat's debug_state)
    void loadBreakpointExtras();
    void saveBreakpointExtras();
    void showBreakpointMenu(const QString &path, int line, const QPoint &globalPos);
    void editBreakpointOption(const QString &path, int line, const QString &key);
    void setBreakpointOptions(const QString &path, int line, const QVariantMap &options); // adds the breakpoint when missing
    void setExceptionBreakpoints(const QList<DebugExceptionBreakpoint> &list);
    void editExceptionBreakpoints();
    QString m_execPath;                       // the file showing the debugger's current line
    QString m_debugFile;                      // a single file being debugged outside the project
    int m_debugStops = 0;                     // how often the program stopped (the chat's debug tools wait for it to move)
    QString m_lastTestClass, m_lastTestFile;  // the last ▶ test run (Fix with QODE knows a failed test by it)
    QString m_debugEndReason;                 // why the last session ended
    QString m_debugLanguage = QStringLiteral("jvm"); // whose breakpoints the session gets (DebugAdapters::languageOf)
    QString m_debugOutput;                    // the tail of what a debug adapter's program printed (the chat's debug_state)
    // Native programs through a debug adapter (MainWindowDebugNative.cpp).
    struct NativeDebugRequest {
        QString program;          // the executable ("" = the remembered one, Cargo's binary or ask)
        QStringList args;
        bool interactive = true;  // may show the Debug Program dialog and questions
        bool choose = false;      // always show the dialog (Debug Program…)
        QString error;            // set when nothing was started (non-interactive)
    };
    bool nativeDebugContext(const QString &path) const; // a C / C++ / Rust file, or a native project with no JVM build
    void debugNative(const QString &file, NativeDebugRequest &req);
    bool askDebugProgram(const QString &file, bool cargo, QJsonObject *choice);
    void buildCargoForDebug(const QString &root, const QStringList &args, const QString &workDir, bool interactive);
    void startNativeDap(const QString &program, const QStringList &args, const QString &workDir);
    QProcess *m_debugBuild = nullptr;         // cargo build before a native debug run
    // Python through debugpy (MainWindowDebugPython.cpp); NativeDebugRequest's program is a .py file or "-m module".
    bool pythonDebugContext(const QString &path) const; // a .py file, or a Python project
    QString debugPythonInterpreter() const;             // the active venv's python, else the system one
    void debugPython(const QString &file, NativeDebugRequest &req);
    bool offerDebugpy(const QString &problem, const QString &install, NativeDebugRequest &req); // false: no debugpy (req.error set)
    // The Django / Flask / FastAPI server under debugpy; the debugger attaches when it prints its address.
    void debugPythonServer(NativeDebugRequest &req);
    void attachPythonServer();
    PythonBar *m_pythonBar = nullptr;
    QAction *m_pythonBarAct = nullptr;
    bool m_pythonAttachPending = false; // the server runs under debugpy, the debugger attaches once it is up
    QAction *m_debugProgramAct = nullptr;
    // The chat's debugger tools (MainWindowIdeDebug.cpp).
    QString ideRelative(const QString &path) const;
    void setBreakpointLines(const QString &path, const QList<int> &zeroBased);
    QJsonObject ideBreakpoints(const QJsonObject &args);
    QJsonObject ideDebugStart(const QString &path, const QString &program = QString(), const QString &args = QString());
    QJsonObject ideDebugState(int frame, quint64 expand, bool brief = false); // brief: no frames / variables (polling)
    QJsonObject ideDebugControl(const QString &what);
    QJsonObject ideDebugEvaluate(const QString &expression, int frame);

    // Multiple cursors in the Edit menu, Ctrl+click links, local history (MainWindowEditing.cpp)
    void createEditingActions();
    void wireEditing(Document *doc, CodeEditor *editor);
    void requestLinks(Document *doc, CodeEditor *editor);
    void showLocalHistory(const QString &path); // a file, or a folder (its files, deleted ones included)
    QList<QAction *> m_cursorActs;
    QAction *m_localHistoryAct = nullptr;
    QAction *m_copyImageAct = nullptr; // "Copy as Image…" (CodeImageDialog)

    // Inline edit box: Ctrl+K, "/?", "Ask about this to make a change" (MainWindowInline.cpp)
    void createInlineActions();
    void wireInline(Document *doc, CodeEditor *editor);
    void openInlineEdit(Document *doc, CodeEditor *editor, int triggerPosition); // triggerPosition: where "/?" was typed, or -1
    // The inline edit's extra context: diagnostics near the marked lines (1-based) and related code from other files.
    QString inlineContext(const QString &path, const QString &instruction, const QString &marked, int firstLine, int lastLine);
    QAction *m_inlineEditAct = nullptr, *m_askChangeAct = nullptr;

    // Language server assists: hints, highlights, light bulb, source actions (MainWindowAssist.cpp)
    void createAssistActions();
    void wireAssists(Document *doc, CodeEditor *editor);
    void applyAssistSettings();
    void requestHighlights(Document *doc, CodeEditor *editor);
    void updateLightBulb(Document *doc, CodeEditor *editor);
    void requestHints(Document *doc, CodeEditor *editor, int firstLine, int lastLine);
    void requestServerData(Document *doc, CodeEditor *editor); // semantic tokens, folding ranges, document symbols
    // Code lenses (MainWindowLens.cpp): the server's merged with QODE's own (Java / Kotlin tests and mains).
    void wireCodeLenses(Document *doc, CodeEditor *editor);
    void requestCodeLenses(Document *doc, CodeEditor *editor);
    QVector<LspCodeLens> localCodeLenses(Document *doc) const;
    void runCodeLens(Document *doc, CodeEditor *editor, const LspCodeLens &lens);
    void runSourceAction(const QStringList &kinds, const QString &what);
    void applyFileOps(const QVector<LspManager::FileOp> &ops, bool before);
    QAction *m_organizeImportsAct = nullptr, *m_removeUnusedAct = nullptr, *m_addMissingAct = nullptr, *m_fixAllAct = nullptr, *m_quickFixAct = nullptr;
    QAction *m_fixOnSaveAct = nullptr, *m_organizeOnSaveAct = nullptr, *m_hintParamsAct = nullptr, *m_hintTypesAct = nullptr;
    QAction *m_symbolHighlightAct = nullptr, *m_lightBulbAct = nullptr, *m_signatureAct = nullptr, *m_quickInfoAct = nullptr;
    QAction *m_semanticAct = nullptr, *m_typeDefAct = nullptr, *m_callHierarchyAct = nullptr, *m_typeHierarchyAct = nullptr, *m_codeLensAct = nullptr, *m_implAct = nullptr, *m_workspaceSymbolAct = nullptr;
    void requestColors(Document *doc, CodeEditor *editor);
    void pickColor(Document *doc, CodeEditor *editor, int index);
    Document *documentOf(CodeEditor *editor) const;

    // The chat's IDE tools: panels, theme, editor options and commands, language servers (MainWindowIde.cpp)
    void wireIdeTools();
    QJsonObject ideAction(const QString &action, const QJsonObject &args);
    QHash<QString, QAction *> ideOptionActions() const; // set_option names -> the checkable menu actions
    QJsonObject ideState() const;
    QJsonObject ideSetTheme(const QString &wanted);
    QJsonObject ideShowPanel(const QString &panel, bool visible);
    QJsonObject ideOpenFile(const QString &path, int line, const QString &where);
    QJsonObject ideSetOption(const QJsonObject &args);
    QJsonObject ideEditorCommand(const QString &command, const QString &path, int line);
    QJsonObject ideCheckServers(const QString &path);
    QJsonObject ideInstallServer(const QString &id);
    QJsonObject ideToolGroups() const;
    QJsonObject ideTerminalOutput(int tab, int lines);
    // Language-server diagnostics of the project's files plus the terminal's compiler problems (get_problems); `path`
    // limits them to a file or folder.
    QJsonObject ideProblems(const QString &path) const;
    // A few lines on what runs and what is wrong (servers, preview, problems, terminal), sent with every chat message.
    QJsonObject ideSummary();
    // The chat's http_request (MainWindowHttp.cpp): sends a request of a .http file through the HTTP panel; the chat polls.
    QJsonObject ideHttpSend(const QString &path, const QString &request, int line, const QString &environment);
    QJsonObject ideHttpPoll();
    void ideHttpStop();
    void noteHttpForChat(const HttpResult &r);
    bool m_httpForChat = false;
    int m_httpChatLine = -1;
    QJsonArray m_httpChatResults; // {line, label, json} of the requests the run sent
    // The chat's server tools (MainWindowIdeServers.cpp): every server QODE runs for the project, by id.
    struct IdeServer {
        QString id, name, folder, command, problem;
        DevServer *server = nullptr; // nullptr while it has not run (an Expo app the preview Metro does not serve)
        std::function<QString()> phase; // "Building" while a JVM server compiles
        std::function<void()> start, stop, restart;
    };
    QVector<IdeServer> ideServers();
    static const IdeServer *ideFindServer(const QVector<IdeServer> &servers, const QString &id, QString *err);
    static QJsonObject ideServerInfo(const IdeServer &s);
    QJsonObject ideServerStatus(const QString &id);
    // `clean` (web server only): stop it, delete the framework's dev caches (WebProject::cacheDirs), start it again.
    QJsonObject ideServerControl(const QString &id, const QString &what, bool clean = false);
    // The web app at a glance (MainWindowIdeWeb.cpp): package.json, framework and versions, installed or not, config
    // files, dev server, web language servers, preview, and what to do next.
    QJsonObject ideWebProject();
    // The chat's dev server check after edits (MainWindowIdePreview.cpp): phases marks / mark / read.
    QJsonObject ideWebCheck(const QJsonObject &args);
    // A language server's stderr / QODE's notes about it (`server` id, or the servers of the file `path`).
    QJsonObject ideLspLog(const QString &server, const QString &path, int lines, const QString &grep);
    QJsonObject ideServerLog(const QString &id, int lines, const QString &grep);
    // The chat's preview tools (MainWindowIdePreview.cpp): the preview shown with its page loaded, or nullptr + `err`.
    WebPreview *idePreview(const QString &server, QString *err);
    QJsonObject idePreviewState(WebPreview *p) const;
    // Whether the preview is shown and what it shows, without showing it or waiting for a page (preview_status).
    QJsonObject idePreviewStatus() const;
    QJsonObject idePreviewAction(const QString &action, const QJsonObject &args);
    int m_previewConsoleRead = 0; // the serial of the last console entry preview_console returned
    int m_previewNetworkRead = 0; // the serial of the last request preview_network returned
    int m_snapshotLoad = -1;      // WebPreview::loadsFinished when preview_snapshot handed out refs (a load starts them again at e1)
    // The chat's Android tools (group "android"; MainWindowIdeAndroid.cpp): status, choosing a device / variant, Run /
    // Stop / Restart and its state, the build check and lint, the log, a screenshot. Long waits happen in AgentTools.
    QJsonObject ideAndroid(const QString &action, const QJsonObject &args);
    QJsonObject ideAndroidStatus() const;
    QJsonObject ideAndroidSelect(const QString &device, const QString &variant);
    QJsonObject ideAndroidRunState(const QJsonObject &args) const;
    QJsonObject ideAndroidScreenshot(bool show);
    QJsonObject ideAndroidScreen();
    // What the device showed right after the app's last crash (log entry `seq`), taken when the crash was announced, for
    // Fix with QODE: the resumed activity, a focused dialog, the picture scaled for the model (PNG). MainWindowIdeAndroid.cpp.
    struct AndroidCrashScreen {
        qint64 seq = -1;
        QString activity, window;
        QByteArray png;
    } m_androidCrashScreen;
    void captureAndroidCrashScreen(qint64 seq);
    // What changed since it last worked (MainWindowAndroidChanges.cpp): each Android build of Run snapshots the project's
    // text files into the local history; the deployed one becomes the run's snapshot, and a run that stays up 10 s
    // without a crash the last good one. A crash after that links "Show changes" (the two snapshots compared), and Fix
    // with QODE on it gets the diff.
    struct AndroidRunSnapshot {
        qint64 time = 0; // when it was taken (ms); 0: none
        QHash<QString, QString> files; // LocalHistory::Snapshot
        bool crashed = false;
    };
    AndroidRunSnapshot m_androidBuildSnapshot, m_androidRunSnapshot, m_androidGoodRun;
    QHash<qint64, QPair<AndroidRunSnapshot, AndroidRunSnapshot>> m_androidCrashChanges; // crash seq -> (good, crashing)
    void androidSnapshotBuild();
    void androidRunDeployed();
    void androidCrashChanges(qint64 seq);
    void showAndroidCrashChanges(qint64 seq);
    QString androidCrashDiff(qint64 seq, int limit, int *files = nullptr) const;
    // The chat's run_tests (MainWindowIdeTests.cpp): the runner and command for the asked tests; failures into Problems.
    QJsonObject ideTestCommand(const QJsonObject &args);
    QJsonObject ideTestFailures(const QJsonObject &args);
    QObject *m_testProblems = nullptr; // the source of run_tests' failures in Tasks > Problems
    struct AndroidAgent {
        // The chat's last android_run: "" none, waiting (for a device), building, failed, started, installed, stopped,
        // restarted, error.
        QString run;
        QString error;      // why it is "error"
        QStringList tail;   // the last lines Run printed (for a failed build without parsed errors)
        qint64 logSeq = -1; // the log's last entry when the app was started (its log lines since then)
        bool checkWaited = false; // android_check started the check that runs
        QString checkReason;      // Gradle's words when the last check could not compile at all
        qint64 checkAsked = 0;    // when android_check asked during live reload (ms): the live build answers
        qint64 buildStarted = 0;  // when Run's last build began (ms)
        QString emulatorFailed;   // "<avd>\n<why>": the emulator android_run started did not come up
    } m_androidAgent;
    QString m_androidInstallFailure; // what adb's "Failure [...]" said in Run's last build ("" when none)
    QString androidInstallFailureText() const; // a sentence for it, "" when none
    bool m_androidInstallFailureShown = false; // its dialog came up in this Run / Debug (live rebuilds do not repeat it)
    bool showAndroidInstallFailure();          // that dialog (once per run, status bar after); false when there is no failure
    bool androidLintRunning() const; // QODE started lint and its report has not been read yet
    QList<BuildProblem> androidLintProblems() const;

    // Git
    void createGitActions();
    void createGitMenu(QMenu *menu);
    void setupGit();
    void onGitStatusChanged();
    void refreshGutter(Document *doc);
    void refreshAllGutters();
    void showDiff(const QString &path, GitDiffMode mode);
    void showSourceControl();
    void showChangesForCurrentFile();
    void discardPaths(const QStringList &paths);
    QString currentFilePath() const;

    ProjectManager *m_projects;
    ProjectFiles *m_projectFiles;
    MoveController *m_mover = nullptr;
    QStringList m_recentFiles; // most recently active first
    GitRepository *m_git;
    LspManager *m_lsp;
    QMenu *m_lspMenu;
    QTimer *m_importTimer = nullptr; // recomputes the unused imports once diagnostics settle
    QString m_importPath;
    QToolButton *m_lspButton;
    QProgressBar *m_lspProgress = nullptr; // a server reports work in progress (import, indexing)
    QColor m_lspButtonColor;
    bool m_dying = false; // the editors are deleted after our members: their destroyed() slots must not touch them
    QPointer<ReferencesDialog> m_refsDialog;
    QPointer<CallHierarchyDialog> m_callDialog, m_typeDialog;
    QHash<CodeEditor *, QVector<LspColor>> m_colorData; // the colour literals behind each editor's swatches
    QHash<Document *, qint64> m_colorAsked;            // when colours were last requested for a document (throttle)
    bool m_lspHintShown = false;
    bool m_rustSrcOffered = false;
    QTimer *m_venvTimer = nullptr;    // notices a virtual environment created or deleted outside QODE
    QString m_activeVenv;             // last venv seen by updatePythonUi
    QPointer<PackagesDialog> m_pkgDialog;
    GitPanel *m_gitPanel;
    SearchPanel *m_searchPanel;
    TasksPanel *m_tasks;
    QHash<QString, QList<int>> m_bookmarks; // path -> 0-based lines (persisted)
    SideSections *m_side;
    ProjectExplorer *m_explorer;
    EditorManager *m_editors;
    TerminalPanel *m_terminal;
    QSplitter *m_hsplit;
    MediaPanel *m_media = nullptr;
    MarkdownPreview *m_md = nullptr;
    GradlePanel *m_gradle = nullptr;
    SpringPanel *m_spring = nullptr;
    KtorPanel *m_ktor = nullptr;
    HttpPanel *m_http = nullptr;
    WebPreview *m_webPreview = nullptr;
    AiHub *m_ai = nullptr;
    QAction *m_aiAct = nullptr;
    QAction *m_claudeCodeAct = nullptr; // the chat area's Claude Code page
    // "QODE finished": shown in the top bar when a QODE chat run ends while the chat is hidden; opens the chat.
    QToolButton *m_qodeChip = nullptr;
    QAction *m_qodeChipAct = nullptr;
    void styleQodeChip();
    void showQodeChat();
    QAction *m_mcpAct = nullptr;        // the QODE chat's MCP servers dialog
    QAction *m_editorPaneAct = nullptr;
    QSplitter *m_workSplit;        // the agent (centre, the main view) | the editor column on its right
    QWidget *m_agentIsland;
    QWidget *m_editorColumn;       // the editor island inside m_workSplit
    int m_editorColWidth = 0;      // width of the editor column beside the agent; 0 = not chosen yet
    bool m_editorHiddenByUser = false; // the editor column was closed by hand: files the agent opens do not bring it back
    bool m_launching = false;          // opening the startup paths / last session: the chat stays closed whatever the layout says
    QStackedWidget *m_rightStack; // media panel | markdown preview | Gradle tasks | Spring Boot | Ktor | web preview | HTTP client | game
    QPointer<Document> m_previewDoc; // the Markdown / SVG file the right panel is previewing live
    QMetaObject::Connection m_previewConn;
    QMetaObject::Connection m_previewScrollConn;
    bool m_scrollSync = false; // a scroll we caused ourselves while keeping editor and preview aligned
    QTimer *m_previewTimer;
    int m_mediaWidth = 420;
    int m_sideWidth = 250;
    QSplitter *m_vsplit; // m_workSplit above, the terminal below
    int m_terminalHeight = 240;

    QAction *m_newWindowAct, *m_newProjectAct, *m_openProjectAct, *m_closeProjectAct, *m_exitAct;
    QAction *m_newFileAct, *m_openFileAct, *m_saveAct, *m_saveAsAct, *m_saveAllAct, *m_closeFileAct;
    QAction *m_undoAct, *m_redoAct, *m_cutAct, *m_copyAct, *m_pasteAct, *m_selectAllAct, *m_findAct, *m_replaceAct;
    QAction *m_projNewFileAct, *m_projNewFolderAct, *m_openProjectFolderAct;
    QPointer<QDialog> m_themeEditor;
    void showThemeEditor();
    QAction *m_explorerAct, *m_terminalAct, *m_runAct, *m_runConfigAct, *m_pythonPkgAct, *m_gradleAct, *m_venvAct, *m_fullscreenAct, *m_wordWrapAct, *m_zoomInAct, *m_zoomOutAct, *m_zoomResetAct;
    QAction *m_nextTabAct, *m_prevTabAct, *m_splitRightAct, *m_splitDownAct, *m_aboutAct, *m_paletteAct, *m_quickOpenAct, *m_gotoLineAct, *m_gotoSymbolAct, *m_gotoDefinitionAct, *m_renameAct, *m_findRefsAct, *m_searchAct, *m_matchBracketAct, *m_indentGuidesAct, *m_stickyAct, *m_predictAct, *m_blameInlineAct, *m_bookmarkToggleAct, *m_bookmarkNextAct, *m_bookmarkPrevAct, *m_showBookmarksAct, *m_showTodosAct, *m_previewAct, *m_newTerminalAct, *m_blameGutterAct, *m_minimapAct, *m_breadcrumbsAct, *m_hiddenFilesAct;
    QMenu *m_recentMenu;
    DevServerBar *m_serverBar = nullptr;
    ExpoBar *m_expoBar = nullptr;
    QAction *m_expoBarAct = nullptr;
    ExpoSchema *m_expoSchema = nullptr;
    QPointer<ExpoConfigDialog> m_expoDialog;
    bool m_metroStarted = false; // an `expo start` was launched from the toolbar this session (DevTools needs it)
    QAction *m_serverBarAct = nullptr;
    SpringBar *m_springBar = nullptr;
    QAction *m_springBarAct = nullptr;
    QAction *m_springAct = nullptr;
    QAction *m_springStarterAct = nullptr;
    KtorBar *m_ktorBar = nullptr;
    QAction *m_ktorBarAct = nullptr;
    QAction *m_ktorAct = nullptr;
    QAction *m_ktorPluginAct = nullptr;
    QAction *m_httpAct = nullptr;
    QAction *m_newHttpAct = nullptr;
    QToolBar *m_mainToolBar = nullptr;
    QAction *m_autoSaveOffAct, *m_autoSaveDelayAct, *m_autoSaveFocusAct, *m_autoSaveDelayMsAct, *m_trimAct, *m_finalNewlineAct, *m_formatOnSaveAct, *m_formatAct;
    QAction *m_foldAct, *m_unfoldAct, *m_foldAllAct, *m_unfoldAllAct;

    QAction *m_scmAct, *m_gitRefreshAct, *m_gitFetchAct, *m_gitPullAct, *m_gitPushAct, *m_gitInitAct, *m_gitNewBranchAct;
    QAction *m_gitStageFileAct, *m_gitUnstageFileAct, *m_gitDiscardFileAct, *m_gitDiffFileAct, *m_nextChangeAct, *m_prevChangeAct;
    QWidget *m_gitStatusWidget;
    BranchButton *m_branchButton;
    QToolButton *m_aheadBtn, *m_behindBtn;
    QLabel *m_changesPill;
    QString m_lastHead, m_lastRoot;
    QHash<QString, QPointer<DiffDialog>> m_diffs;

    QToolButton *m_zoomButton = nullptr;
    void updateZoomButton();
    // Suggested next lines (MainWindowInline.cpp)
    GhostText *m_ghost = nullptr;
    QAction *m_ghostAct = nullptr;
    QToolButton *m_ghostButton = nullptr;
    void createGhostStatus();
    void updateGhostButton();
    QLabel *m_fileLabel, *m_langLabel, *m_encLabel, *m_eolLabel, *m_posLabel, *m_modeLabel;
};
