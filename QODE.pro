# QODE needs Qt 6 (Core, Gui, Widgets only)
lessThan(QT_MAJOR_VERSION, 6): error("QODE requires Qt 6 - build with qmake6.")

QT += core gui widgets network

# Video playback needs Qt Multimedia; without it the media panel still shows images.
qtHaveModule(multimedia) {
    QT += multimedia multimediawidgets
    DEFINES += QODE_HAS_MULTIMEDIA
}

# The live web preview embeds Chromium through Qt WebEngine; without it there is no web / Expo preview at all.
# CONFIG+=no_webengine leaves it out even when this Qt has it (scripts/build-deb-qt.sh --no-webengine, a smaller bundle).
!no_webengine:qtHaveModule(webenginewidgets) {
    QT += webenginewidgets
    DEFINES += QODE_HAS_WEBENGINE
}

# Desktop notifications (Claude Code finished or waiting) go over D-Bus; without it only the taskbar entry is flagged.
# Not on Windows: its Qt kit ships QtDBus, but there is no session bus to talk to.
!win32:qtHaveModule(dbus) {
    QT += dbus
    DEFINES += QODE_HAS_DBUS
}

CONFIG += c++17 warn_on
CONFIG -= app_bundle

TEMPLATE = app
TARGET = qode
VERSION = 2.4.0
# JarSource reads library source jars with zlib: the system's on Unix, the copy inside Qt Core on Windows.
unix: LIBS += -lz
win32: QT += zlib-private
DEFINES += QT_DEPRECATED_WARNINGS QT_NO_CAST_TO_ASCII QT_NO_CAST_FROM_BYTEARRAY
DEFINES += QODE_VERSION=\\\"$$VERSION\\\"

INCLUDEPATH += $$PWD/src

SOURCES += \
    src/refactor/MoveRefactor.cpp \
    src/refactor/MoveController.cpp \
    src/explorer/ExplorerTree.cpp \
    src/refactor/RefactorWeb.cpp \
    src/refactor/RefactorPython.cpp \
    src/refactor/RefactorJvm.cpp \
    src/refactor/RefactorNative.cpp \
    src/refactor/RefactorRust.cpp \
    src/expo/JsonDoc.cpp \
    src/expo/ExpoProject.cpp \
    src/expo/ExpoSchema.cpp \
    src/expo/ExpoBar.cpp \
    src/expo/ExpoRoutes.cpp \
    src/expo/ExpoWebServer.cpp \
    src/expo/ExpoConfigDialog.cpp \
    src/webdev/WebProject.cpp \
    src/webdev/WebRoutes.cpp \
    src/webdev/EnvUsage.cpp \
    src/webdev/RoutePopup.cpp \
    src/webdev/DevServer.cpp \
    src/webdev/DevServerBar.cpp \
    src/webdev/ServerDialogs.cpp \
    src/webdev/EnvDialog.cpp \
    src/webdev/WebPreview.cpp \
    src/main.cpp \
    src/app/Application.cpp \
    src/app/MachineTools.cpp \
    src/app/DesktopNotify.cpp \
    src/app/QodeFiles.cpp \
    src/app/InstanceRegistry.cpp \
    src/app/StartupProfile.cpp \
    src/app/NetworkManager.cpp \
    src/settings/SettingsManager.cpp \
    src/settings/Theme.cpp \
    src/settings/ThemeManager.cpp \
    src/settings/Icons.cpp \
    src/cpp/CppTools.cpp \
    src/format/Formatter.cpp \
    src/search/ProjectSearch.cpp \
    src/search/SearchPanel.cpp \
    src/tasks/TasksPanel.cpp \
    src/palette/FuzzyMatcher.cpp \
    src/palette/PalettePopup.cpp \
    src/filesystem/FileManager.cpp \
    src/filesystem/WatchGuard.cpp \
    src/filesystem/ZipExtract.cpp \
    src/filesystem/ZipReader.cpp \
    src/project/ProjectFiles.cpp \
    src/project/ProjectManager.cpp \
    src/project/QmakeProject.cpp \
    src/project/JvmProject.cpp \
    src/project/VersionCatalog.cpp \
    src/project/ProjectTemplates.cpp \
    src/project/GradleProject.cpp \
    src/project/ProjectModel.cpp \
    src/project/PythonEnv.cpp \
    src/project/PythonProject.cpp \
    src/project/CargoProject.cpp \
    src/media/MarkdownPreview.cpp \
    src/media/CodeImage.cpp \
    src/media/CodeImageDialog.cpp \
    src/media/CopyButton.cpp \
    src/media/MarkdownView.cpp \
    src/media/MarkdownHtml.cpp \
    src/agent/AgentJournal.cpp \
    src/agent/AgentPanel.cpp \
    src/agent/AgentPanelMcp.cpp \
    src/agent/AgentPanelApproval.cpp \
    src/agent/AgentPanelMentions.cpp \
    src/agent/CommandRules.cpp \
    src/agent/CommandRulesDialog.cpp \
    src/agent/ProjectRulesDialog.cpp \
    src/agent/AgentPanelUsage.cpp \
    src/mcp/McpClient.cpp \
    src/mcp/McpConfig.cpp \
    src/mcp/McpHttp.cpp \
    src/mcp/McpDialog.cpp \
    src/mcp/McpManager.cpp \
    src/agent/AgentRun.cpp \
    src/agent/AgentRunClaude.cpp \
    src/agent/AgentSession.cpp \
    src/agent/AgentTools.cpp \
    src/agent/AgentToolsServers.cpp \
    src/agent/AgentToolsPreview.cpp \
    src/agent/AgentToolsHttp.cpp \
    src/agent/AgentToolsDebug.cpp \
    src/agent/AgentToolsTests.cpp \
    src/agent/AgentToolsAndroid.cpp \
    src/agent/CodeChunks.cpp \
    src/agent/CodeIndex.cpp \
    src/agent/AgentTurnView.cpp \
    src/ai/AiHub.cpp \
    src/claudecode/ClaudeCodeChanges.cpp \
    src/claudecode/ClaudeCodeCli.cpp \
    src/claudecode/ClaudeCodeHistory.cpp \
    src/claudecode/ClaudeCodeInfo.cpp \
    src/claudecode/ClaudeCodePanel.cpp \
    src/claudecode/ClaudeCodePrompt.cpp \
    src/claudecode/ClaudeCodeSession.cpp \
    src/claudecode/ClaudeCodeTasks.cpp \
    src/claudecode/QodeMcp.cpp \
    src/claudecode/QodePlugin.cpp \
    src/claudecode/ContextMeter.cpp \
    src/ai/AiChat.cpp \
    src/ai/AiChangeCard.cpp \
    src/ai/AiEdits.cpp \
    src/ai/AiEnv.cpp \
    src/ai/AiInput.cpp \
    src/ai/AiQuote.cpp \
    src/ai/AiKeyDialog.cpp \
    src/ai/AiWorkspace.cpp \
    src/ai/ClaudeClient.cpp \
    src/ai/GeminiClient.cpp \
    src/gradle/GradlePanel.cpp \
    src/maven/MavenPanel.cpp \
    src/maven/MavenProject.cpp \
    src/spring/SpringProject.cpp \
    src/spring/SpringServer.cpp \
    src/spring/ActuatorView.cpp \
    src/spring/SpringProperties.cpp \
    src/spring/SpringScaffold.cpp \
    src/spring/SpringStarters.cpp \
    src/spring/AddStarterDialog.cpp \
    src/spring/SpringLogView.cpp \
    src/spring/SpringPanel.cpp \
    src/http/HttpEnv.cpp \
    src/http/HttpFile.cpp \
    src/http/HttpPanel.cpp \
    src/http/HttpResponseView.cpp \
    src/http/HttpRunner.cpp \
    src/http/HttpUi.cpp \
    src/http/HttpVars.cpp \
    src/spring/HttpClientView.cpp \
    src/spring/SpringEndpoints.cpp \
    src/spring/SpringBar.cpp \
    src/ktor/AddKtorPluginDialog.cpp \
    src/ktor/KtorBar.cpp \
    src/ktor/KtorConfigDialog.cpp \
    src/ktor/KtorConfigView.cpp \
    src/ktor/KtorLive.cpp \
    src/ktor/KtorPanel.cpp \
    src/ktor/KtorPlugins.cpp \
    src/ktor/KtorProject.cpp \
    src/ktor/KtorReloader.cpp \
    src/ktor/KtorRoutesView.cpp \
    src/ktor/KtorServer.cpp \
    src/ktor/KtorSource.cpp \
    src/project/BuildFileEdit.cpp \
    src/window/MainWindowCpp.cpp \
    src/window/MainWindowFix.cpp \
    src/window/MainWindowJvm.cpp \
    src/window/MainWindowAndroid.cpp \
    src/window/MainWindowAndroidChanges.cpp \
    src/window/MainWindowAndroidCheck.cpp \
    src/window/MainWindowAndroidLint.cpp \
    src/window/MainWindowAndroidPermissions.cpp \
    src/window/MainWindowAndroidRelease.cpp \
    src/window/MainWindowAndroidRes.cpp \
    src/window/MainWindowResources.cpp \
    src/window/MainWindowResActions.cpp \
    src/window/MainWindowCompose.cpp \
    src/window/MainWindowComposePreview.cpp \
    src/window/MainWindowAndroidDevices.cpp \
    src/window/MainWindowAndroidLaunch.cpp \
    src/window/MainWindowGradleDoctor.cpp \
    src/window/MainWindowJvmEdit.cpp \
    src/window/MainWindowMaven.cpp \
    src/window/MainWindowUi.cpp \
    src/window/MainWindowLsp.cpp \
    src/window/MainWindowGit.cpp \
    src/window/MainWindowPanels.cpp \
    src/window/MainWindowDebug.cpp \
    src/window/MainWindowDebugBreakpoints.cpp \
    src/window/MainWindowDebugNative.cpp \
    src/window/MainWindowDebugPython.cpp \
    src/window/MainWindowPythonServer.cpp \
    src/window/MainWindowInline.cpp \
    src/ai/InlineClient.cpp \
    src/ai/InlineEdit.cpp \
    src/window/MainWindowKtor.cpp \
    src/spring/SpringConfigDialog.cpp \
    src/gradle/GradleTasks.cpp \
    src/gradle/GradleEvents.cpp \
    src/gradle/GradleBuildView.cpp \
    src/gradle/BuildDoctor.cpp \
    src/gradle/BuildDoctorDialog.cpp \
    src/jvm/JvmTools.cpp \
    src/jvm/GradleProperties.cpp \
    src/android/AndroidProject.cpp \
    src/android/AndroidRunner.cpp \
    src/android/AndroidSdk.cpp \
    src/android/AppData.cpp \
    src/android/AppDataDialog.cpp \
    src/android/BuildSize.cpp \
    src/android/BuildSizeDialog.cpp \
    src/android/DexSize.cpp \
    src/android/SqliteReader.cpp \
    src/android/AndroidAppDebug.cpp \
    src/android/AndroidBar.cpp \
    src/android/AndroidCheck.cpp \
    src/android/AndroidLint.cpp \
    src/android/AndroidManifestSchema.cpp \
    src/android/AndroidResources.cpp \
    src/android/ResourceXml.cpp \
    src/android/ResourceBrowser.cpp \
    src/android/ResourcePreview.cpp \
    src/android/NewResourceDialog.cpp \
    src/android/ValuesTable.cpp \
    src/android/SvgToVector.cpp \
    src/android/DrawableImport.cpp \
    src/android/LauncherIconDialog.cpp \
    src/android/DrawableGallery.cpp \
    src/android/ResourceDialogStyle.cpp \
    src/android/ComposePreview.cpp \
    src/android/ComposePreviewPanel.cpp \
    src/android/LayoutlibSetup.cpp \
    src/android/PreviewGallery.cpp \
    src/android/StringTranslate.cpp \
    src/android/PreviewRenderer.cpp \
    src/android/AndroidDevices.cpp \
    src/android/AndroidEmulators.cpp \
    src/android/AndroidSdkDialog.cpp \
    src/android/AvdDialog.cpp \
    src/android/AppLaunch.cpp \
    src/android/LaunchDialog.cpp \
    src/android/AndroidSdkInstaller.cpp \
    src/android/LogCalls.cpp \
    src/android/PermissionCheck.cpp \
    src/android/KeepRuleCheck.cpp \
    src/android/Keystore.cpp \
    src/android/KeystoreDialog.cpp \
    src/android/ReleaseConfig.cpp \
    src/android/Retrace.cpp \
    src/android/SignedBuild.cpp \
    src/android/SignedBuildDialog.cpp \
    src/android/QrCode.cpp \
    src/android/ScreenRecorder.cpp \
    src/android/WirelessDebugDialog.cpp \
    src/android/Logcat.cpp \
    src/android/LogcatQuery.cpp \
    src/android/LogcatPanel.cpp \
    src/jvm/JvmNewFile.cpp \
    src/jvm/JvmReference.cpp \
    src/jvm/KotlinAnnotations.cpp \
    src/jvm/JdkScanner.cpp \
    src/jvm/JdkInstaller.cpp \
    src/jvm/JdkDialog.cpp \
    src/jvm/MavenCentral.cpp \
    src/jvm/ArtifactSearch.cpp \
    src/jvm/DependencyRecipes.cpp \
    src/jvm/GradleDeps.cpp \
    src/jvm/DependencyEdit.cpp \
    src/jvm/DependencyDialog.cpp \
    src/jvm/ScriptCheck.cpp \
    src/debug/DebugWorker.cpp \
    src/debug/DapClient.cpp \
    src/debug/DebugAdapters.cpp \
    src/debug/DebugSession.cpp \
    src/debug/DebugSessionDap.cpp \
    src/debug/DebugPanel.cpp \
    src/media/GifExportDialog.cpp \
    src/media/GifWriter.cpp \
    src/media/MediaPanel.cpp \
    src/explorer/ProjectExplorer.cpp \
    src/explorer/FileIcons.cpp \
    src/explorer/GitItemDelegate.cpp \
    src/explorer/AndroidTreeModel.cpp \
    src/git/GitDiff.cpp \
    src/git/GitRepository.cpp \
    src/git/GitPanel.cpp \
    src/git/BranchButton.cpp \
    src/git/BranchPopup.cpp \
    src/editor/ZoomPopup.cpp \
    src/git/DiffDialog.cpp \
    src/git/PatchDialog.cpp \
    src/dialogs/NewProjectDialog.cpp \
    src/dialogs/NewFileDialog.cpp \
    src/dialogs/NewJvmClassDialog.cpp \
    src/dialogs/UnsavedChangesDialog.cpp \
    src/dialogs/UnusedImportsDialog.cpp \
    src/dialogs/CallHierarchyDialog.cpp \
    src/dialogs/ReferencesDialog.cpp \
    src/dialogs/LspLogDialog.cpp \
    src/dialogs/RunConfigDialog.cpp \
    src/dialogs/ThemeEditorDialog.cpp \
    src/dialogs/CompilerFlagsDialog.cpp \
    src/dialogs/FileDialogs.cpp \
    src/dialogs/QodeFilesDialog.cpp \
    src/dialogs/WhatsNewDialog.cpp \
    src/dialogs/IncludePathsDialog.cpp \
    src/dialogs/LspInstallDialog.cpp \
    src/dialogs/JdtlsInstallDialog.cpp \
    src/dialogs/LspRemoveDialog.cpp \
    src/dialogs/NpmInstallDialog.cpp \
    src/dialogs/PipInstallDialog.cpp \
    src/dialogs/RustupInstallDialog.cpp \
    src/dialogs/PackagesDialog.cpp \
    src/editor/Language.cpp \
    src/editor/SyntaxHighlighter.cpp \
    src/editor/Document.cpp \
    src/editor/TextEncoding.cpp \
    src/editor/Breadcrumbs.cpp \
    src/editor/CsvData.cpp \
    src/editor/CsvTable.cpp \
    src/editor/CodeEditor.cpp \
    src/editor/CompletionPopup.cpp \
    src/editor/HoverRender.cpp \
    src/editor/SignaturePopup.cpp \
    src/editor/CodeEditorAssist.cpp \
    src/editor/CodeEditorPredict.cpp \
    src/editor/CodeEditorGhost.cpp \
    src/editor/SmoothTextEdit.cpp \
    src/editor/GhostText.cpp \
    src/editor/CodeEditorFold.cpp \
    src/editor/CodeEditorTyping.cpp \
    src/editor/CodeEditorCompletion.cpp \
    src/editor/CodeEditorGutter.cpp \
    src/editor/CodeEditorMulti.cpp \
    src/editor/CodeEditorLinks.cpp \
    src/editor/CodeEditorLens.cpp \
    src/editor/EditorConfig.cpp \
    src/history/ChangesDialog.cpp \
    src/history/LocalHistory.cpp \
    src/history/LocalHistoryDialog.cpp \
    src/game/GameArt.cpp \
    src/game/GamePanel.cpp \
    src/game/GamePicker.cpp \
    src/game/GameStore.cpp \
    src/game/SnakeGame.cpp \
    src/game/SnakeWidget.cpp \
    src/game/TeqrisGame.cpp \
    src/game/TeqrisWidget.cpp \
    src/game/Tetromino.cpp \
    src/window/MainWindowGame.cpp \
    src/git/DiffPane.cpp \
    src/window/MainWindowEditing.cpp \
    src/window/MainWindowLens.cpp \
    src/editor/EditPredict.cpp \
    src/editor/Snippets.cpp \
    src/editor/Emmet.cpp \
    src/editor/HoverPopup.cpp \
    src/editor/MiniMap.cpp \
    src/editor/FindBar.cpp \
    src/editor/EditorGroup.cpp \
    src/editor/EditorManager.cpp \
    src/editor/WelcomePage.cpp \
    src/terminal/TerminalScreen.cpp \
    src/terminal/ShellProcess.cpp \
    src/terminal/ShellIntegration.cpp \
    src/terminal/ShellSyntax.cpp \
    src/terminal/TerminalView.cpp \
    src/terminal/ProblemScanner.cpp \
    src/terminal/Terminal.cpp \
    src/terminal/TerminalPanel.cpp \
    src/lsp/LspClient.cpp \
    src/lsp/JarSource.cpp \
    src/lsp/LspInstaller.cpp \
    src/lsp/JdtlsInstaller.cpp \
    src/lsp/LspManager.cpp \
    src/lsp/LspServers.cpp \
    src/lsp/LspSync.cpp \
    src/lsp/NpmInstaller.cpp \
    src/lsp/PipInstaller.cpp \
    src/python/PythonTools.cpp \
    src/python/PackageManager.cpp \
    src/python/PythonBar.cpp \
    src/python/PythonServer.cpp \
    src/python/PythonWebApp.cpp \
    src/window/Island.cpp \
    src/window/ElidedLabel.cpp \
    src/window/WaveTabBar.cpp \
    src/window/WrapLabel.cpp \
    src/window/SideSections.cpp \
    src/window/MainWindow.cpp \
    src/window/MainWindowAssist.cpp \
    src/window/MainWindowIde.cpp \
    src/window/MainWindowIdeServers.cpp \
    src/window/MainWindowIdeWeb.cpp \
    src/window/MainWindowIdePreview.cpp \
    src/window/MainWindowIdeDebug.cpp \
    src/window/MainWindowIdeTests.cpp \
    src/window/MainWindowIdeAndroid.cpp \
    src/window/MainWindowHttp.cpp

HEADERS += \
    src/refactor/MoveRefactor.h \
    src/refactor/MoveController.h \
    src/explorer/ExplorerTree.h \
    src/refactor/RefactorCtx.h \
    src/expo/JsonDoc.h \
    src/expo/ExpoProject.h \
    src/expo/ExpoSchema.h \
    src/expo/ExpoBar.h \
    src/expo/ExpoRoutes.h \
    src/expo/ExpoWebServer.h \
    src/expo/ExpoConfigDialog.h \
    src/webdev/WebProject.h \
    src/webdev/WebRoutes.h \
    src/webdev/EnvUsage.h \
    src/webdev/RoutePopup.h \
    src/webdev/DevServer.h \
    src/webdev/DevServerBar.h \
    src/webdev/ServerDialogs.h \
    src/webdev/EnvDialog.h \
    src/webdev/WebPreview.h \
    src/app/Application.h \
    src/app/MachineTools.h \
    src/platform/AppPaths.h \
    src/platform/Platform.h \
    src/platform/ProcessTree.h \
    src/app/DesktopNotify.h \
    src/app/QodeFiles.h \
    src/app/InstanceRegistry.h \
    src/app/StartupProfile.h \
    src/app/NetworkManager.h \
    src/settings/SettingsManager.h \
    src/settings/Theme.h \
    src/settings/ThemeManager.h \
    src/settings/Icons.h \
    src/cpp/CppTools.h \
    src/ai/AiModels.h \
    src/ai/AiPricing.h \
    src/ai/InlineClient.h \
    src/ai/InlineEdit.h \
    src/format/Formatter.h \
    src/search/ProjectSearch.h \
    src/search/SearchPanel.h \
    src/tasks/TasksPanel.h \
    src/palette/FuzzyMatcher.h \
    src/palette/PalettePopup.h \
    src/filesystem/FileManager.h \
    src/filesystem/WatchGuard.h \
    src/filesystem/ZipExtract.h \
    src/filesystem/ZipReader.h \
    src/project/Project.h \
    src/project/ProjectFiles.h \
    src/project/ProjectManager.h \
    src/project/QmakeProject.h \
    src/project/JvmProject.h \
    src/project/VersionCatalog.h \
    src/project/ProjectTemplates.h \
    src/project/GradleProject.h \
    src/project/ProjectModel.h \
    src/project/PythonEnv.h \
    src/project/PythonProject.h \
    src/project/CargoProject.h \
    src/media/MarkdownPreview.h \
    src/media/CodeImage.h \
    src/media/CodeImageDialog.h \
    src/media/CopyButton.h \
    src/media/MarkdownView.h \
    src/media/MarkdownHtml.h \
    src/agent/AgentJournal.h \
    src/agent/AgentPanel.h \
    src/agent/CommandRules.h \
    src/agent/CommandRulesDialog.h \
    src/agent/ProjectRulesDialog.h \
    src/mcp/McpClient.h \
    src/mcp/McpConfig.h \
    src/mcp/McpHttp.h \
    src/mcp/McpDialog.h \
    src/mcp/McpManager.h \
    src/agent/AgentRun.h \
    src/agent/AgentSession.h \
    src/agent/AgentTools.h \
    src/agent/AgentToolHelpers.h \
    src/agent/CodeChunks.h \
    src/agent/CodeIndex.h \
    src/agent/AgentTurnView.h \
    src/ai/AiHub.h \
    src/claudecode/ClaudeCodeChanges.h \
    src/claudecode/ClaudeCodeCli.h \
    src/claudecode/ClaudeCodeHistory.h \
    src/claudecode/ClaudeCodeInfo.h \
    src/claudecode/ClaudeCodePanel.h \
    src/claudecode/ClaudeCodePrompt.h \
    src/claudecode/ClaudeCodeSession.h \
    src/claudecode/ClaudeCodeTasks.h \
    src/claudecode/QodeMcp.h \
    src/claudecode/QodePlugin.h \
    src/claudecode/ContextMeter.h \
    src/ai/AiChat.h \
    src/ai/AiChangeCard.h \
    src/ai/AiEdits.h \
    src/ai/AiEnv.h \
    src/ai/AiInput.h \
    src/ai/AiQuote.h \
    src/ai/AiKeyDialog.h \
    src/ai/AiWorkspace.h \
    src/ai/ClaudeClient.h \
    src/ai/GeminiClient.h \
    src/gradle/GradlePanel.h \
    src/maven/MavenPanel.h \
    src/maven/MavenProject.h \
    src/spring/SpringProject.h \
    src/spring/SpringServer.h \
    src/spring/ActuatorView.h \
    src/spring/SpringProperties.h \
    src/spring/SpringScaffold.h \
    src/spring/SpringStarters.h \
    src/spring/AddStarterDialog.h \
    src/spring/SpringLogView.h \
    src/spring/SpringPanel.h \
    src/http/HttpEnv.h \
    src/http/HttpFile.h \
    src/http/HttpPanel.h \
    src/http/HttpResponseView.h \
    src/http/HttpRunner.h \
    src/http/HttpUi.h \
    src/http/HttpVars.h \
    src/spring/HttpClientView.h \
    src/spring/SpringEndpoints.h \
    src/spring/SpringBar.h \
    src/ktor/AddKtorPluginDialog.h \
    src/ktor/KtorBar.h \
    src/ktor/KtorConfigDialog.h \
    src/ktor/KtorConfigView.h \
    src/ktor/KtorLive.h \
    src/ktor/KtorPanel.h \
    src/ktor/KtorPlugins.h \
    src/ktor/KtorProject.h \
    src/ktor/KtorReloader.h \
    src/ktor/KtorRoutesView.h \
    src/ktor/KtorServer.h \
    src/ktor/KtorSource.h \
    src/project/BuildFileEdit.h \
    src/spring/SpringConfigDialog.h \
    src/gradle/GradleTasks.h \
    src/gradle/GradleEvents.h \
    src/gradle/GradleBuildView.h \
    src/gradle/BuildDoctor.h \
    src/gradle/BuildDoctorDialog.h \
    src/jvm/JvmTools.h \
    src/jvm/GradleProperties.h \
    src/android/AndroidProject.h \
    src/android/AndroidRunner.h \
    src/android/AndroidSdk.h \
    src/android/AppData.h \
    src/android/AppDataDialog.h \
    src/android/BuildSize.h \
    src/android/BuildSizeDialog.h \
    src/android/DexSize.h \
    src/android/SqliteReader.h \
    src/android/AndroidAppDebug.h \
    src/android/AndroidBar.h \
    src/android/AndroidCheck.h \
    src/android/AndroidLint.h \
    src/android/AndroidManifestSchema.h \
    src/android/AndroidResources.h \
    src/android/ResourceXml.h \
    src/android/ResourceBrowser.h \
    src/android/ResourcePreview.h \
    src/android/NewResourceDialog.h \
    src/android/ValuesTable.h \
    src/android/SvgToVector.h \
    src/android/DrawableImport.h \
    src/android/LauncherIconDialog.h \
    src/android/DrawableGallery.h \
    src/android/ResourceDialogStyle.h \
    src/android/ComposePreview.h \
    src/android/ComposePreviewPanel.h \
    src/android/LayoutlibSetup.h \
    src/android/PreviewGallery.h \
    src/android/StringTranslate.h \
    src/android/PreviewRenderer.h \
    src/android/AndroidDevices.h \
    src/android/AndroidEmulators.h \
    src/android/AndroidSdkDialog.h \
    src/android/AvdDialog.h \
    src/android/AppLaunch.h \
    src/android/LaunchDialog.h \
    src/android/AndroidSdkInstaller.h \
    src/android/LogCalls.h \
    src/android/PermissionCheck.h \
    src/android/KeepRuleCheck.h \
    src/android/Keystore.h \
    src/android/KeystoreDialog.h \
    src/android/ReleaseConfig.h \
    src/android/Retrace.h \
    src/android/SignedBuild.h \
    src/android/SignedBuildDialog.h \
    src/android/QrCode.h \
    src/android/ScreenRecorder.h \
    src/android/WirelessDebugDialog.h \
    src/android/Logcat.h \
    src/android/LogcatQuery.h \
    src/android/LogcatPanel.h \
    src/jvm/JvmNewFile.h \
    src/jvm/JvmReference.h \
    src/jvm/KotlinAnnotations.h \
    src/jvm/JdkScanner.h \
    src/jvm/JdkInstaller.h \
    src/jvm/JdkDialog.h \
    src/jvm/MavenCentral.h \
    src/jvm/ArtifactSearch.h \
    src/jvm/DependencyRecipes.h \
    src/jvm/GradleDeps.h \
    src/jvm/DependencyEdit.h \
    src/jvm/DependencyDialog.h \
    src/jvm/ScriptCheck.h \
    src/debug/JdwpWire.h \
    src/debug/DebugTypes.h \
    src/debug/DebugWorker.h \
    src/debug/DapClient.h \
    src/debug/DebugAdapters.h \
    src/debug/DebugSession.h \
    src/debug/DebugPanel.h \
    src/media/GifExportDialog.h \
    src/media/GifWriter.h \
    src/media/MediaPanel.h \
    src/explorer/ProjectExplorer.h \
    src/explorer/FileIcons.h \
    src/explorer/GitItemDelegate.h \
    src/explorer/AndroidTreeModel.h \
    src/git/GitTypes.h \
    src/git/GitDiff.h \
    src/git/GitRepository.h \
    src/git/GitPanel.h \
    src/git/BranchButton.h \
    src/git/BranchPopup.h \
    src/editor/ZoomPopup.h \
    src/git/DiffDialog.h \
    src/git/PatchDialog.h \
    src/dialogs/NewProjectDialog.h \
    src/dialogs/NewFileDialog.h \
    src/dialogs/NewJvmClassDialog.h \
    src/dialogs/UnsavedChangesDialog.h \
    src/dialogs/UnusedImportsDialog.h \
    src/dialogs/CallHierarchyDialog.h \
    src/dialogs/ReferencesDialog.h \
    src/dialogs/LspLogDialog.h \
    src/dialogs/RunConfigDialog.h \
    src/dialogs/ThemeEditorDialog.h \
    src/dialogs/CompilerFlagsDialog.h \
    src/dialogs/IncludePathsDialog.h \
    src/dialogs/FileDialogs.h \
    src/dialogs/QodeFilesDialog.h \
    src/dialogs/WhatsNewDialog.h \
    src/dialogs/LspInstallDialog.h \
    src/dialogs/JdtlsInstallDialog.h \
    src/dialogs/LspRemoveDialog.h \
    src/dialogs/NpmInstallDialog.h \
    src/dialogs/PipInstallDialog.h \
    src/dialogs/RustupInstallDialog.h \
    src/dialogs/PackagesDialog.h \
    src/editor/Language.h \
    src/editor/SyntaxHighlighter.h \
    src/editor/Document.h \
    src/editor/TextEncoding.h \
    src/editor/Breadcrumbs.h \
    src/editor/CsvData.h \
    src/editor/CsvTable.h \
    src/editor/CodeEditor.h \
    src/editor/SmoothTextEdit.h \
    src/editor/CodeEditorText.h \
    src/editor/EditorConfig.h \
    src/history/ChangesDialog.h \
    src/history/LocalHistory.h \
    src/history/LocalHistoryDialog.h \
    src/game/GameArt.h \
    src/game/GamePanel.h \
    src/game/GamePicker.h \
    src/game/GameStore.h \
    src/game/SnakeGame.h \
    src/game/SnakeWidget.h \
    src/game/TeqrisGame.h \
    src/game/TeqrisWidget.h \
    src/game/Tetromino.h \
    src/git/DiffPane.h \
    src/editor/CompletionPopup.h \
    src/editor/HoverRender.h \
    src/editor/SignaturePopup.h \
    src/editor/Snippets.h \
    src/editor/EditPredict.h \
    src/editor/GhostText.h \
    src/editor/Emmet.h \
    src/editor/HoverPopup.h \
    src/editor/MiniMap.h \
    src/editor/FindBar.h \
    src/editor/EditorGroup.h \
    src/editor/EditorManager.h \
    src/editor/WelcomePage.h \
    src/terminal/TerminalScreen.h \
    src/terminal/ShellProcess.h \
    src/terminal/ShellIntegration.h \
    src/terminal/ShellSyntax.h \
    src/terminal/TerminalView.h \
    src/terminal/ProblemScanner.h \
    src/terminal/Terminal.h \
    src/terminal/TerminalPanel.h \
    src/lsp/LspClient.h \
    src/lsp/JarSource.h \
    src/lsp/LspInstaller.h \
    src/lsp/JdtlsInstaller.h \
    src/lsp/LspManager.h \
    src/lsp/LspServers.h \
    src/lsp/LspSync.h \
    src/lsp/NpmInstaller.h \
    src/lsp/PipInstaller.h \
    src/python/PythonTools.h \
    src/python/PackageManager.h \
    src/python/PythonBar.h \
    src/python/PythonServer.h \
    src/python/PythonWebApp.h \
    src/lsp/LspTypes.h \
    src/window/Island.h \
    src/window/ElidedLabel.h \
    src/window/WaveTabBar.h \
    src/window/WrapLabel.h \
    src/window/SideSections.h \
    src/window/MainWindow.h

# The OS layer (src/platform/): one implementation per OS behind the same headers (AppPaths: one file for both).
SOURCES += src/platform/AppPaths.cpp
unix: SOURCES += src/platform/PlatformUnix.cpp src/platform/ProcessTreeUnix.cpp
win32: SOURCES += src/platform/PlatformWin.cpp src/platform/ProcessTreeWin.cpp src/platform/ConPtyWin.cpp
win32: HEADERS += src/platform/ConPty.h # the terminal's pseudo console (Windows only)
win32: LIBS += -ladvapi32 # PlatformWin: the user's SID
win32: LIBS += -lshell32 # PlatformWin: Explorer with a file selected (SHOpenFolderAndSelectItems)

RESOURCES += resources/qode.qrc

# Keep generated files out of the source tree
OBJECTS_DIR = $$OUT_PWD/.obj
MOC_DIR = $$OUT_PWD/.moc
RCC_DIR = $$OUT_PWD/.rcc
UI_DIR = $$OUT_PWD/.ui

win32 {
    # qode.exe: icon, version resource (Properties > Details) and a manifest (UTF-8 code page, long paths).
    # Qt's win32-msvc mkspec already passes -utf-8 -permissive- -Zc:__cplusplus -MP and links as a GUI app.
    RC_ICONS = resources/icons/qode.ico
    QMAKE_TARGET_PRODUCT = QODE
    QMAKE_TARGET_DESCRIPTION = QODE
    QMAKE_TARGET_COMPANY = QODE
    QMAKE_TARGET_COPYRIGHT = QODE
    # Merged by the linker into the manifest it embeds anyway (Common Controls 6, asInvoker). Not QMAKE_MANIFEST:
    # with RC_ICONS that also puts the file into the generated .rc, and the link fails on a duplicate MANIFEST resource.
    QMAKE_LFLAGS += /MANIFESTINPUT:$$shell_quote($$system_path($$PWD/resources/windows/qode.manifest))
    # Absolute paths in the Makefile: with relative ones qmake writes header dependencies one "..\" too deep
    # (..\..\..\qt from build-win\). nmake does not notice, because Windows stops ".." at the drive root, but jom does.
    QMAKE_PROJECT_DEPTH = 0
}

# make install (Linux; Windows is packaged with windeployqt and an installer instead)
unix {
    isEmpty(PREFIX): PREFIX = /usr/local
    target.path = $$PREFIX/bin
    desktop.files = resources/qode.desktop
    desktop.path = $$PREFIX/share/applications
    icon.files = resources/icons/qode.svg
    icon.path = $$PREFIX/share/icons/hicolor/scalable/apps
    INSTALLS += target desktop icon
    # Each PNG size is installed as hicolor/<size>/apps/qode.png, the name the desktop entry's Icon= looks up.
    for(sz, $$list(16 32 48 64 128 256 512)) {
        pngicon = icon$${sz}
        $${pngicon}.path = $$PREFIX/share/icons/hicolor/$${sz}x$${sz}/apps
        $${pngicon}.extra = $(INSTALL_FILE) $$PWD/resources/icons/qode-$${sz}.png $(INSTALL_ROOT)$$PREFIX/share/icons/hicolor/$${sz}x$${sz}/apps/qode.png
        $${pngicon}.uninstall = -$(DEL_FILE) $(INSTALL_ROOT)$$PREFIX/share/icons/hicolor/$${sz}x$${sz}/apps/qode.png
        INSTALLS += $$pngicon
    }
}
