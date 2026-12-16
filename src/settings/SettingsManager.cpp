#include "SettingsManager.h"
#include "platform/AppPaths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

SettingsManager::SettingsManager()
    // ~/.config/QODE-AGENTIC/QODE.conf (the same file QSettings("QODE-AGENTIC", "QODE") uses on Unix), or
    // %APPDATA%\QODE-AGENTIC\QODE.ini on Windows, where that constructor would use the registry.
    : m_settings(AppPaths::settingsFile(), QSettings::IniFormat)
{
}

SettingsManager &SettingsManager::instance()
{
    static SettingsManager s;
    return s;
}

QFont SettingsManager::editorFont() const
{
    QFont f(m_settings.value(QStringLiteral("editor/fontFamily"), QStringLiteral("JetBrains Mono")).toString());
    if (!QFontDatabase::families().contains(f.family()))
        f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSizeF(baseEditorFontSize() * uiZoom() / 100.0);
    f.setStyleHint(QFont::Monospace);
    return f;
}

int SettingsManager::baseEditorFontSize() const
{
    return m_settings.value(QStringLiteral("editor/fontSize"), 11).toInt();
}

void SettingsManager::setEditorFont(const QFont &font)
{
    m_settings.setValue(QStringLiteral("editor/fontFamily"), font.family());
    m_settings.setValue(QStringLiteral("editor/fontSize"), font.pointSize());
    emit editorSettingsChanged();
}

int SettingsManager::uiZoom() const
{
    return qBound(50, projectValue(QStringLiteral("uiZoom"), m_settings.value(QStringLiteral("ui/zoom"), 100)).toInt(), 400);
}

void SettingsManager::setUiZoom(int percent)
{
    percent = qBound(50, percent, 400);
    if (percent == uiZoom())
        return;
    setScopedValue(QStringLiteral("ui/zoom"), QStringLiteral("uiZoom"), percent);
    emit editorSettingsChanged();
}

int SettingsManager::tabSize() const
{
    return qBound(1, projectValue(QStringLiteral("tabSize"), m_settings.value(QStringLiteral("editor/tabSize"), 4)).toInt(), 16);
}

void SettingsManager::setTabSize(int size)
{
    setScopedValue(QStringLiteral("editor/tabSize"), QStringLiteral("tabSize"), size);
    emit editorSettingsChanged();
}

bool SettingsManager::useSpaces() const
{
    return projectValue(QStringLiteral("useSpaces"), m_settings.value(QStringLiteral("editor/useSpaces"), true)).toBool();
}

void SettingsManager::setUseSpaces(bool on)
{
    setScopedValue(QStringLiteral("editor/useSpaces"), QStringLiteral("useSpaces"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::wordWrap() const
{
    return m_settings.value(QStringLiteral("editor/wordWrap"), false).toBool();
}

void SettingsManager::setWordWrap(bool on)
{
    m_settings.setValue(QStringLiteral("editor/wordWrap"), on);
    emit editorSettingsChanged();
}

int SettingsManager::autoSaveMode() const
{
    return qBound(0, m_settings.value(QStringLiteral("save/autoSave"), AutoSaveAfterDelay).toInt(), 2);
}

void SettingsManager::setAutoSaveMode(int mode)
{
    m_settings.setValue(QStringLiteral("save/autoSave"), mode);
    emit saveSettingsChanged();
}

int SettingsManager::autoSaveDelayMs() const
{
    return qBound(100, m_settings.value(QStringLiteral("save/autoSaveDelayMs"), 200).toInt(), 2000);
}

void SettingsManager::setAutoSaveDelayMs(int ms)
{
    m_settings.setValue(QStringLiteral("save/autoSaveDelayMs"), qBound(100, ms, 2000));
    emit saveSettingsChanged();
}

bool SettingsManager::trimTrailingWhitespace() const
{
    return m_settings.value(QStringLiteral("save/trimTrailingWhitespace"), false).toBool();
}

void SettingsManager::setTrimTrailingWhitespace(bool on)
{
    m_settings.setValue(QStringLiteral("save/trimTrailingWhitespace"), on);
    emit saveSettingsChanged();
}

bool SettingsManager::insertFinalNewline() const
{
    return m_settings.value(QStringLiteral("save/insertFinalNewline"), false).toBool();
}

void SettingsManager::setInsertFinalNewline(bool on)
{
    m_settings.setValue(QStringLiteral("save/insertFinalNewline"), on);
    emit saveSettingsChanged();
}

bool SettingsManager::autoActivateVenv() const
{
    return projectValue(QStringLiteral("autoActivateVenv"), m_settings.value(QStringLiteral("terminal/autoActivateVenv"), true)).toBool();
}

void SettingsManager::setAutoActivateVenv(bool on)
{
    setScopedValue(QStringLiteral("terminal/autoActivateVenv"), QStringLiteral("autoActivateVenv"), on);
    emit projectSettingsChanged();
}

bool SettingsManager::formatOnSave() const
{
    return projectValue(QStringLiteral("formatOnSave"), m_settings.value(QStringLiteral("save/formatOnSave"), false)).toBool();
}

void SettingsManager::setFormatOnSave(bool on)
{
    setScopedValue(QStringLiteral("save/formatOnSave"), QStringLiteral("formatOnSave"), on);
    emit saveSettingsChanged();
}

bool SettingsManager::fixOnSave() const
{
    return projectValue(QStringLiteral("fixOnSave"), m_settings.value(QStringLiteral("save/fixOnSave"), false)).toBool();
}

void SettingsManager::setFixOnSave(bool on)
{
    setScopedValue(QStringLiteral("save/fixOnSave"), QStringLiteral("fixOnSave"), on);
    emit saveSettingsChanged();
}

bool SettingsManager::organizeImportsOnSave() const
{
    return projectValue(QStringLiteral("organizeImportsOnSave"), m_settings.value(QStringLiteral("save/organizeImportsOnSave"), false)).toBool();
}

void SettingsManager::setOrganizeImportsOnSave(bool on)
{
    setScopedValue(QStringLiteral("save/organizeImportsOnSave"), QStringLiteral("organizeImportsOnSave"), on);
    emit saveSettingsChanged();
}

bool SettingsManager::inlayParameterHints() const { return m_settings.value(QStringLiteral("editor/inlayParameterHints"), false).toBool(); }
void SettingsManager::setInlayParameterHints(bool on)
{
    m_settings.setValue(QStringLiteral("editor/inlayParameterHints"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::inlayTypeHints() const { return m_settings.value(QStringLiteral("editor/inlayTypeHints"), false).toBool(); }
void SettingsManager::setInlayTypeHints(bool on)
{
    m_settings.setValue(QStringLiteral("editor/inlayTypeHints"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::symbolHighlight() const { return m_settings.value(QStringLiteral("editor/symbolHighlight"), true).toBool(); }
void SettingsManager::setSymbolHighlight(bool on)
{
    m_settings.setValue(QStringLiteral("editor/symbolHighlight"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::semanticHighlighting() const { return m_settings.value(QStringLiteral("editor/semanticHighlighting"), true).toBool(); }
void SettingsManager::setSemanticHighlighting(bool on)
{
    m_settings.setValue(QStringLiteral("editor/semanticHighlighting"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::lightBulb() const { return m_settings.value(QStringLiteral("editor/lightBulb"), true).toBool(); }
void SettingsManager::setLightBulb(bool on)
{
    m_settings.setValue(QStringLiteral("editor/lightBulb"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::codeLenses() const { return m_settings.value(QStringLiteral("editor/codeLenses"), true).toBool(); }
void SettingsManager::setCodeLenses(bool on)
{
    m_settings.setValue(QStringLiteral("editor/codeLenses"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::showBreadcrumbs() const
{
    return m_settings.value(QStringLiteral("editor/breadcrumbs"), true).toBool();
}

void SettingsManager::setShowBreadcrumbs(bool on)
{
    m_settings.setValue(QStringLiteral("editor/breadcrumbs"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::showHiddenFiles() const
{
    return m_settings.value(QStringLiteral("explorer/showHidden"), true).toBool();
}

void SettingsManager::setShowHiddenFiles(bool on)
{
    m_settings.setValue(QStringLiteral("explorer/showHidden"), on);
}

bool SettingsManager::foldLicenseHeaders() const { return m_settings.value(QStringLiteral("editor/foldLicenseHeaders"), true).toBool(); }

void SettingsManager::setFoldLicenseHeaders(bool on) { m_settings.setValue(QStringLiteral("editor/foldLicenseHeaders"), on); }

bool SettingsManager::foldDocComments() const { return m_settings.value(QStringLiteral("editor/foldDocComments"), true).toBool(); }

void SettingsManager::setFoldDocComments(bool on) { m_settings.setValue(QStringLiteral("editor/foldDocComments"), on); }

bool SettingsManager::showMinimap() const
{
    return m_settings.value(QStringLiteral("editor/minimap"), true).toBool();
}

void SettingsManager::setShowMinimap(bool on)
{
    m_settings.setValue(QStringLiteral("editor/minimap"), on);
    emit editorSettingsChanged();
}

QHash<QString, QList<int>> SettingsManager::bookmarks() const
{
    QHash<QString, QList<int>> out;
    const QJsonObject o = m_data.value(QStringLiteral("bookmarks")).toObject();
    for (auto it = o.begin(); it != o.end(); ++it) {
        QList<int> lines;
        for (const QJsonValue &v : it.value().toArray())
            lines.append(v.toInt());
        if (!lines.isEmpty())
            out.insert(it.key(), lines);
    }
    return out;
}

void SettingsManager::setBookmarks(const QHash<QString, QList<int>> &bookmarks)
{
    QJsonObject o;
    for (auto it = bookmarks.begin(); it != bookmarks.end(); ++it) {
        QJsonArray a;
        for (int l : it.value())
            a.append(l);
        if (!a.isEmpty())
            o.insert(it.key(), a);
    }
    m_data.insert(QStringLiteral("bookmarks"), o);
    saveProject();
}

QHash<QString, QList<int>> SettingsManager::breakpoints() const
{
    QHash<QString, QList<int>> out;
    const QJsonObject o = m_data.value(QStringLiteral("breakpoints")).toObject();
    for (auto it = o.begin(); it != o.end(); ++it) {
        QList<int> lines;
        for (const QJsonValue &v : it.value().toArray())
            lines.append(v.toInt());
        if (!lines.isEmpty())
            out.insert(it.key(), lines);
    }
    return out;
}

void SettingsManager::setBreakpoints(const QHash<QString, QList<int>> &breakpoints)
{
    QJsonObject o;
    for (auto it = breakpoints.begin(); it != breakpoints.end(); ++it) {
        QJsonArray a;
        for (int l : it.value())
            a.append(l);
        if (!a.isEmpty())
            o.insert(it.key(), a);
    }
    if (o.isEmpty())
        m_data.remove(QStringLiteral("breakpoints"));
    else
        m_data.insert(QStringLiteral("breakpoints"), o);
    saveProject();
}

QString SettingsManager::projectJdk() const
{
    return m_data.value(QStringLiteral("jdk")).toString();
}

void SettingsManager::setProjectJdk(const QString &home)
{
    if (home.isEmpty())
        m_data.remove(QStringLiteral("jdk"));
    else
        m_data.insert(QStringLiteral("jdk"), home);
    saveProject();
}

QString SettingsManager::androidSdk() const
{
    const QString local = m_data.value(QStringLiteral("androidSdk")).toString();
    return local.isEmpty() ? m_settings.value(QStringLiteral("android/sdk")).toString() : local;
}

QString SettingsManager::androidVariant() const
{
    return m_data.value(QStringLiteral("androidVariant")).toString();
}

void SettingsManager::setAndroidVariant(const QString &variant)
{
    if (variant.isEmpty())
        m_data.remove(QStringLiteral("androidVariant"));
    else
        m_data.insert(QStringLiteral("androidVariant"), variant);
    saveProject();
}

QJsonObject SettingsManager::stringsReview() const
{
    return m_data.value(QStringLiteral("stringsReview")).toObject();
}

void SettingsManager::setStringsReview(const QJsonObject &review)
{
    if (review.isEmpty())
        m_data.remove(QStringLiteral("stringsReview"));
    else
        m_data.insert(QStringLiteral("stringsReview"), review);
    saveProject();
}

QJsonObject SettingsManager::composePreview() const
{
    return m_data.value(QStringLiteral("composePreview")).toObject();
}

void SettingsManager::setComposePreview(const QJsonObject &options)
{
    m_data.insert(QStringLiteral("composePreview"), options);
    saveProject();
}

QJsonObject SettingsManager::androidLaunch() const
{
    return m_data.value(QStringLiteral("androidLaunch")).toObject();
}

void SettingsManager::setAndroidLaunch(const QJsonObject &state)
{
    m_data.insert(QStringLiteral("androidLaunch"), state);
    saveProject();
}

QJsonObject SettingsManager::debugProgram() const
{
    return m_data.value(QStringLiteral("debugProgram")).toObject();
}

void SettingsManager::setDebugProgram(const QJsonObject &program)
{
    if (program.isEmpty())
        m_data.remove(QStringLiteral("debugProgram"));
    else
        m_data.insert(QStringLiteral("debugProgram"), program);
    saveProject();
}

QJsonObject SettingsManager::breakpointExtras() const
{
    return m_data.value(QStringLiteral("breakpointExtras")).toObject();
}

void SettingsManager::setBreakpointExtras(const QJsonObject &extras)
{
    if (extras.value(QStringLiteral("options")).toObject().isEmpty() && extras.value(QStringLiteral("exceptions")).toArray().isEmpty())
        m_data.remove(QStringLiteral("breakpointExtras"));
    else
        m_data.insert(QStringLiteral("breakpointExtras"), extras);
    saveProject();
}

QJsonObject SettingsManager::androidSigning() const
{
    return m_data.value(QStringLiteral("androidSigning")).toObject();
}

void SettingsManager::setAndroidSigning(const QJsonObject &choices)
{
    m_data.insert(QStringLiteral("androidSigning"), choices);
    saveProject();
}

bool SettingsManager::explorerAndroidView() const
{
    return m_data.value(QStringLiteral("explorerView")).toString() != QLatin1String("project");
}

void SettingsManager::setExplorerAndroidView(bool on)
{
    if (on)
        m_data.remove(QStringLiteral("explorerView"));
    else
        m_data.insert(QStringLiteral("explorerView"), QStringLiteral("project"));
    saveProject();
}

bool SettingsManager::compactPackages() const
{
    return m_settings.value(QStringLiteral("explorer/compactPackages"), true).toBool();
}

void SettingsManager::setCompactPackages(bool on)
{
    m_settings.setValue(QStringLiteral("explorer/compactPackages"), on);
}

QString SettingsManager::androidDevice() const
{
    return m_data.value(QStringLiteral("androidDevice")).toString();
}

void SettingsManager::setAndroidDevice(const QString &serial)
{
    if (serial.isEmpty())
        m_data.remove(QStringLiteral("androidDevice"));
    else
        m_data.insert(QStringLiteral("androidDevice"), serial);
    saveProject();
}

QString SettingsManager::androidModule() const
{
    return m_data.value(QStringLiteral("androidModule")).toString();
}

void SettingsManager::setAndroidModule(const QString &path)
{
    if (path.isEmpty())
        m_data.remove(QStringLiteral("androidModule"));
    else
        m_data.insert(QStringLiteral("androidModule"), path);
    saveProject();
}

bool SettingsManager::androidLive() const
{
    return m_data.value(QStringLiteral("androidLive")).toBool(true);
}

bool SettingsManager::androidBuildCheck() const
{
    return projectValue(QStringLiteral("androidBuildCheck"), m_settings.value(QStringLiteral("android/buildCheck"), true)).toBool();
}

void SettingsManager::setAndroidBuildCheck(bool on)
{
    setScopedValue(QStringLiteral("android/buildCheck"), QStringLiteral("androidBuildCheck"), on);
}

void SettingsManager::setAndroidLive(bool on)
{
    if (on)
        m_data.remove(QStringLiteral("androidLive"));
    else
        m_data.insert(QStringLiteral("androidLive"), false);
    saveProject();
}

bool SettingsManager::androidSdkIsProjects() const
{
    return !m_data.value(QStringLiteral("androidSdk")).toString().isEmpty();
}

void SettingsManager::setAndroidSdk(const QString &path, bool forProject)
{
    if (forProject) {
        if (path.isEmpty())
            m_data.remove(QStringLiteral("androidSdk"));
        else
            m_data.insert(QStringLiteral("androidSdk"), path);
        saveProject();
    } else if (path.isEmpty()) {
        m_settings.remove(QStringLiteral("android/sdk"));
    } else {
        m_settings.setValue(QStringLiteral("android/sdk"), path);
    }
}

QStringList SettingsManager::terminalTabs() const
{
    QStringList out;
    for (const QJsonValue &v : m_data.value(QStringLiteral("terminalTabs")).toArray())
        out << v.toString();
    return out;
}

void SettingsManager::setTerminalTabs(const QStringList &names)
{
    QJsonArray a;
    for (const QString &n : names)
        a.append(n);
    m_data.insert(QStringLiteral("terminalTabs"), a);
    saveProject();
}

bool SettingsManager::importsFolded(const QString &path) const
{
    return m_data.value(QStringLiteral("importFolds")).toObject().value(path).toBool();
}

void SettingsManager::setImportsFolded(const QString &path, bool folded)
{
    QJsonObject o = m_data.value(QStringLiteral("importFolds")).toObject();
    if (o.value(path).toBool() == folded)
        return;
    if (folded)
        o.insert(path, true);
    else
        o.remove(path);
    m_data.insert(QStringLiteral("importFolds"), o);
    saveProject();
}

bool SettingsManager::blameInline() const
{
    return m_settings.value(QStringLiteral("git/blameInline"), true).toBool();
}

void SettingsManager::setBlameInline(bool on)
{
    m_settings.setValue(QStringLiteral("git/blameInline"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::blameGutter() const
{
    return m_settings.value(QStringLiteral("git/blameGutter"), false).toBool();
}

void SettingsManager::setBlameGutter(bool on)
{
    m_settings.setValue(QStringLiteral("git/blameGutter"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::stickyScroll() const
{
    return m_settings.value(QStringLiteral("editor/stickyScroll"), true).toBool();
}

void SettingsManager::setStickyScroll(bool on)
{
    m_settings.setValue(QStringLiteral("editor/stickyScroll"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::editPredictions() const
{
    return m_settings.value(QStringLiteral("editor/editPredictions"), true).toBool();
}

void SettingsManager::setEditPredictions(bool on)
{
    m_settings.setValue(QStringLiteral("editor/editPredictions"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::ghostText() const
{
    return m_settings.value(QStringLiteral("editor/ghostText"), false).toBool();
}

void SettingsManager::setGhostText(bool on)
{
    m_settings.setValue(QStringLiteral("editor/ghostText"), on);
    emit editorSettingsChanged();
}

bool SettingsManager::indentGuides() const
{
    return m_settings.value(QStringLiteral("editor/indentGuides"), true).toBool();
}

void SettingsManager::setIndentGuides(bool on)
{
    m_settings.setValue(QStringLiteral("editor/indentGuides"), on);
    emit editorSettingsChanged();
}

QString SettingsManager::theme() const
{
    const QString local = m_data.value(QStringLiteral("theme")).toString();
    if (!local.isEmpty())
        return local;
    return m_settings.value(QStringLiteral("ui/theme"), QStringLiteral("dark")).toString();
}

void SettingsManager::setTheme(const QString &theme)
{
    if (m_projectRoot.isEmpty()) {
        m_settings.setValue(QStringLiteral("ui/theme"), theme);
    } else {
        m_data.insert(QStringLiteral("theme"), theme);
        saveProject();
    }
    emit themeChanged(theme);
}

QByteArray SettingsManager::windowGeometry() const
{
    return m_settings.value(QStringLiteral("window/geometry")).toByteArray();
}

void SettingsManager::setWindowGeometry(const QByteArray &g)
{
    m_settings.setValue(QStringLiteral("window/geometry"), g);
}

QByteArray SettingsManager::windowState() const
{
    return m_settings.value(QStringLiteral("window/state")).toByteArray();
}

void SettingsManager::setWindowState(const QByteArray &s)
{
    m_settings.setValue(QStringLiteral("window/state"), s);
}

QList<bool> SettingsManager::sideSections() const
{
    const QStringList raw = m_settings.value(QStringLiteral("window/sideSections"), QStringList{QStringLiteral("1"), QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")}).toStringList();
    QList<bool> out;
    for (const QString &r : raw)
        out.append(r == QLatin1String("1"));
    return out;
}

void SettingsManager::setSideSections(const QList<bool> &expanded)
{
    QStringList raw;
    for (bool b : expanded)
        raw << (b ? QStringLiteral("1") : QStringLiteral("0"));
    m_settings.setValue(QStringLiteral("window/sideSections"), raw);
}

int SettingsManager::explorerWidth() const
{
    return m_settings.value(QStringLiteral("window/explorerWidth"), 250).toInt();
}

void SettingsManager::setExplorerWidth(int w)
{
    m_settings.setValue(QStringLiteral("window/explorerWidth"), w);
}

QString SettingsManager::terminalShell() const
{
    return m_settings.value(QStringLiteral("terminal/shell")).toString();
}

void SettingsManager::setTerminalShell(const QString &program)
{
    m_settings.setValue(QStringLiteral("terminal/shell"), program);
}

int SettingsManager::terminalHeight() const
{
    return m_settings.value(QStringLiteral("window/terminalHeight"), 240).toInt();
}

void SettingsManager::setTerminalHeight(int h)
{
    m_settings.setValue(QStringLiteral("window/terminalHeight"), h);
}

bool SettingsManager::sideBarVisible() const
{
    return m_settings.value(QStringLiteral("window/sideBarVisible"), true).toBool();
}

void SettingsManager::setSideBarVisible(bool v)
{
    m_settings.setValue(QStringLiteral("window/sideBarVisible"), v);
}

QJsonObject SettingsManager::projectLayout() const
{
    return m_data.value(QStringLiteral("layout")).toObject();
}

void SettingsManager::setProjectLayout(const QJsonObject &layout)
{
    if (m_projectRoot.isEmpty())
        return;
    m_data.insert(QStringLiteral("layout"), layout);
    saveProject();
}

bool SettingsManager::terminalVisible() const
{
    return m_settings.value(QStringLiteral("window/terminalVisible"), false).toBool();
}

void SettingsManager::setTerminalVisible(bool v)
{
    m_settings.setValue(QStringLiteral("window/terminalVisible"), v);
}

QString SettingsManager::lastProject() const
{
    return m_settings.value(QStringLiteral("session/project")).toString();
}

void SettingsManager::setLastProject(const QString &p)
{
    m_settings.setValue(QStringLiteral("session/project"), p);
}

QStringList SettingsManager::openFiles() const
{
    QStringList out;
    for (const QJsonValue &v : m_data.value(QStringLiteral("session")).toObject().value(QStringLiteral("openFiles")).toArray())
        out.append(v.toString());
    return out;
}

void SettingsManager::setOpenFiles(const QStringList &f)
{
    QJsonObject s = m_data.value(QStringLiteral("session")).toObject();
    s.insert(QStringLiteral("openFiles"), QJsonArray::fromStringList(f));
    m_data.insert(QStringLiteral("session"), s);
    saveProject();
}

QString SettingsManager::activeFile() const
{
    return m_data.value(QStringLiteral("session")).toObject().value(QStringLiteral("activeFile")).toString();
}

void SettingsManager::setActiveFile(const QString &f)
{
    QJsonObject s = m_data.value(QStringLiteral("session")).toObject();
    s.insert(QStringLiteral("activeFile"), f);
    m_data.insert(QStringLiteral("session"), s);
    saveProject();
}

QString SettingsManager::lastDirectory() const
{
    return m_settings.value(QStringLiteral("session/lastDir")).toString();
}

void SettingsManager::setLastDirectory(const QString &d)
{
    m_settings.setValue(QStringLiteral("session/lastDir"), d);
}

QString SettingsManager::lspServerPath(const QString &serverId) const
{
    return m_settings.value(QStringLiteral("lsp/%1Path").arg(serverId)).toString();
}

void SettingsManager::setLspServerPath(const QString &serverId, const QString &path)
{
    const QString key = QStringLiteral("lsp/%1Path").arg(serverId);
    if (path.isEmpty())
        m_settings.remove(key);
    else
        m_settings.setValue(key, path);
}

QString SettingsManager::lspFlagsText() const
{
    return m_data.value(QStringLiteral("lspFlags")).toString();
}

void SettingsManager::setLspFlagsText(const QString &text)
{
    if (text.trimmed().isEmpty())
        m_data.remove(QStringLiteral("lspFlags"));
    else
        m_data.insert(QStringLiteral("lspFlags"), text);
    saveProject();
}

QStringList SettingsManager::includePaths() const
{
    QStringList out;
    for (const QJsonValue &v : m_data.value(QStringLiteral("includePaths")).toArray())
        if (!v.toString().isEmpty())
            out << v.toString();
    return out;
}

void SettingsManager::setIncludePaths(const QStringList &paths)
{
    if (paths.isEmpty())
        m_data.remove(QStringLiteral("includePaths"));
    else
        m_data.insert(QStringLiteral("includePaths"), QJsonArray::fromStringList(paths));
    saveProject();
}

QString SettingsManager::pythonVenv() const
{
    return m_data.value(QStringLiteral("pythonVenv")).toString();
}

void SettingsManager::setPythonVenv(const QString &name)
{
    if (name.isEmpty())
        m_data.remove(QStringLiteral("pythonVenv"));
    else
        m_data.insert(QStringLiteral("pythonVenv"), name);
    saveProject();
    emit projectSettingsChanged();
}

QString SettingsManager::runCommand(const QString &key) const
{
    return m_data.value(QStringLiteral("run")).toObject().value(key).toString();
}

void SettingsManager::setRunCommand(const QString &key, const QString &command)
{
    QJsonObject r = m_data.value(QStringLiteral("run")).toObject();
    if (command.isEmpty())
        r.remove(key);
    else
        r.insert(key, command);
    m_data.insert(QStringLiteral("run"), r);
    saveProject();
}

QJsonObject SettingsManager::expo() const
{
    return m_data.value(QStringLiteral("expo")).toObject();
}

void SettingsManager::setExpo(const QJsonObject &config)
{
    if (config.isEmpty())
        m_data.remove(QStringLiteral("expo"));
    else
        m_data.insert(QStringLiteral("expo"), config);
    saveProject();
}

QJsonObject SettingsManager::webServer() const
{
    return m_data.value(QStringLiteral("webServer")).toObject();
}

void SettingsManager::setWebServer(const QJsonObject &config)
{
    if (config.isEmpty())
        m_data.remove(QStringLiteral("webServer"));
    else
        m_data.insert(QStringLiteral("webServer"), config);
    saveProject();
}

QStringList SettingsManager::commandRules(bool project, bool allow) const
{
    const QString key = allow ? QStringLiteral("allow") : QStringLiteral("ask");
    if (!project)
        return m_settings.value(QStringLiteral("ai/commands/") + key).toStringList();
    QStringList out;
    for (const QJsonValue &v : m_data.value(QStringLiteral("commands")).toObject().value(key).toArray())
        out << v.toString();
    return out;
}

void SettingsManager::setCommandRules(bool project, bool allow, const QStringList &prefixes)
{
    const QString key = allow ? QStringLiteral("allow") : QStringLiteral("ask");
    if (!project) {
        if (prefixes.isEmpty())
            m_settings.remove(QStringLiteral("ai/commands/") + key);
        else
            m_settings.setValue(QStringLiteral("ai/commands/") + key, prefixes);
        return;
    }
    QJsonObject o = m_data.value(QStringLiteral("commands")).toObject();
    if (prefixes.isEmpty())
        o.remove(key);
    else
        o.insert(key, QJsonArray::fromStringList(prefixes));
    if (o.isEmpty())
        m_data.remove(QStringLiteral("commands"));
    else
        m_data.insert(QStringLiteral("commands"), o);
    saveProject();
}

QJsonObject SettingsManager::codeIndexOptions() const
{
    return m_data.value(QStringLiteral("codeIndex")).toObject();
}

void SettingsManager::setCodeIndexOptions(const QJsonObject &options)
{
    if (options.isEmpty())
        m_data.remove(QStringLiteral("codeIndex"));
    else
        m_data.insert(QStringLiteral("codeIndex"), options);
    saveProject();
}

QJsonObject SettingsManager::routeValues(const QString &target) const
{
    return m_data.value(QStringLiteral("routeValues")).toObject().value(target).toObject();
}

void SettingsManager::setRouteValues(const QString &target, const QJsonObject &values)
{
    QJsonObject all = m_data.value(QStringLiteral("routeValues")).toObject();
    if (values.isEmpty())
        all.remove(target);
    else
        all.insert(target, values);
    if (all.isEmpty())
        m_data.remove(QStringLiteral("routeValues"));
    else
        m_data.insert(QStringLiteral("routeValues"), all);
    saveProject();
}

QJsonObject SettingsManager::springRequests() const
{
    return m_data.value(QStringLiteral("springRequests")).toObject();
}

void SettingsManager::setSpringRequests(const QJsonObject &state)
{
    m_data.insert(QStringLiteral("springRequests"), state);
    saveProject();
}

QString SettingsManager::httpEnvironment() const
{
    return m_data.value(QStringLiteral("httpEnvironment")).toString();
}

void SettingsManager::setHttpEnvironment(const QString &name)
{
    if (name.isEmpty())
        m_data.remove(QStringLiteral("httpEnvironment"));
    else
        m_data.insert(QStringLiteral("httpEnvironment"), name);
    saveProject();
}

QJsonObject SettingsManager::mavenOptions() const
{
    return m_data.value(QStringLiteral("maven")).toObject();
}

void SettingsManager::setMavenOptions(const QJsonObject &options)
{
    if (options.isEmpty())
        m_data.remove(QStringLiteral("maven"));
    else
        m_data.insert(QStringLiteral("maven"), options);
    saveProject();
}

QJsonObject SettingsManager::springServer() const
{
    return m_data.value(QStringLiteral("springServer")).toObject();
}

void SettingsManager::setSpringServer(const QJsonObject &config)
{
    if (config.isEmpty())
        m_data.remove(QStringLiteral("springServer"));
    else
        m_data.insert(QStringLiteral("springServer"), config);
    saveProject();
}

QJsonObject SettingsManager::ktorServer() const
{
    return m_data.value(QStringLiteral("ktorServer")).toObject();
}

void SettingsManager::setKtorServer(const QJsonObject &config)
{
    if (config.isEmpty())
        m_data.remove(QStringLiteral("ktorServer"));
    else
        m_data.insert(QStringLiteral("ktorServer"), config);
    saveProject();
}

QJsonObject SettingsManager::ktorRequests() const
{
    return m_data.value(QStringLiteral("ktorRequests")).toObject();
}

void SettingsManager::setKtorRequests(const QJsonObject &state)
{
    m_data.insert(QStringLiteral("ktorRequests"), state);
    saveProject();
}

QStringList SettingsManager::recentCommands() const
{
    return m_settings.value(QStringLiteral("session/recentCommands")).toStringList();
}

void SettingsManager::setRecentCommands(const QStringList &c)
{
    m_settings.setValue(QStringLiteral("session/recentCommands"), c);
}

QStringList SettingsManager::recentProjects() const
{
    return m_settings.value(QStringLiteral("session/recentProjects")).toStringList();
}

void SettingsManager::addRecentProject(const QString &path)
{
    QStringList list = recentProjects();
    list.removeAll(path);
    list.prepend(path);
    m_settings.setValue(QStringLiteral("session/recentProjects"), QStringList(list.mid(0, 10)));
    emit recentProjectsChanged();
}

void SettingsManager::removeRecentProject(const QString &path)
{
    QStringList list = recentProjects();
    if (list.removeAll(path) > 0) {
        m_settings.setValue(QStringLiteral("session/recentProjects"), list);
        emit recentProjectsChanged();
    }
}

void SettingsManager::clearRecentProjects()
{
    m_settings.remove(QStringLiteral("session/recentProjects"));
    emit recentProjectsChanged();
}

// --- Per-project data ---------------------------------------------------------

// Project overrides live under "settings" in the project file; `fallback` is the global value.
QVariant SettingsManager::projectValue(const QString &key, const QVariant &fallback) const
{
    const QJsonValue v = m_data.value(QStringLiteral("settings")).toObject().value(key);
    return v.isUndefined() || v.isNull() ? fallback : v.toVariant();
}

// With a project open the value becomes that project's override, otherwise the global default.
void SettingsManager::setScopedValue(const QString &globalKey, const QString &projectKey, const QVariant &value)
{
    if (m_projectRoot.isEmpty()) {
        m_settings.setValue(globalKey, value);
        return;
    }
    QJsonObject s = m_data.value(QStringLiteral("settings")).toObject();
    s.insert(projectKey, QJsonValue::fromVariant(value));
    m_data.insert(QStringLiteral("settings"), s);
    saveProject();
}

QString SettingsManager::projectFilePath() const
{
    return projectFileFor(m_projectRoot);
}

QString SettingsManager::projectFileFor(const QString &root)
{
    if (root.isEmpty())
        return {};
    QString name = QFileInfo(root).fileName();
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));
    const QString dir = AppPaths::config(QStringLiteral("projects"));
    return dir + QLatin1Char('/') + name + QLatin1Char('-') + hash + QStringLiteral(".json");
}

QString SettingsManager::projectDataDir() const
{
    QString file = projectFilePath();
    if (file.isEmpty())
        return {};
    file.chop(5); // ".json"
    return file;
}

QString SettingsManager::aiModel() const
{
    const QString m = m_settings.value(QStringLiteral("ai/model")).toString().trimmed();
    return m.isEmpty() ? QStringLiteral("gemini-3.5-flash-lite") : m;
}

void SettingsManager::setAiModel(const QString &model)
{
    m_settings.setValue(QStringLiteral("ai/model"), model.trimmed());
}

QString SettingsManager::inlineModel() const
{
    const QString m = m_settings.value(QStringLiteral("ai/inlineModel")).toString().trimmed();
    return m.isEmpty() ? QStringLiteral("gemini-3.5-flash") : m;
}

void SettingsManager::setInlineModel(const QString &model)
{
    m_settings.setValue(QStringLiteral("ai/inlineModel"), model.trimmed());
}

QString SettingsManager::aiEffort() const
{
    const QString e = m_settings.value(QStringLiteral("ai/effort")).toString().trimmed();
    return e.isEmpty() ? QStringLiteral("medium") : e;
}

void SettingsManager::setAiEffort(const QString &effort)
{
    m_settings.setValue(QStringLiteral("ai/effort"), effort.trimmed());
}

bool SettingsManager::aiExploreWithChatModel() const
{
    return m_settings.value(QStringLiteral("ai/exploreWithChatModel"), false).toBool();
}

void SettingsManager::setAiExploreWithChatModel(bool on)
{
    m_settings.setValue(QStringLiteral("ai/exploreWithChatModel"), on);
}

QString SettingsManager::aiShell() const
{
    return m_settings.value(QStringLiteral("ai/shell")).toString();
}

void SettingsManager::setAiShell(const QString &id)
{
    m_settings.setValue(QStringLiteral("ai/shell"), id);
}

QString SettingsManager::codeMeaning() const
{
    const QString mode = m_settings.value(QStringLiteral("ai/codeMeaning")).toString();
    if (mode == QLatin1String("embeddings") || mode == QLatin1String("rerank") || mode == QLatin1String("off"))
        return mode;
    return m_settings.value(QStringLiteral("ai/codeEmbeddings"), true).toBool() ? QStringLiteral("embeddings") : QStringLiteral("off");
}

void SettingsManager::setCodeMeaning(const QString &mode)
{
    m_settings.setValue(QStringLiteral("ai/codeMeaning"), mode);
}

QString SettingsManager::lastSeenVersion() const
{
    return m_settings.value(QStringLiteral("ui/lastSeenVersion")).toString();
}

void SettingsManager::setLastSeenVersion(const QString &version)
{
    m_settings.setValue(QStringLiteral("ui/lastSeenVersion"), version);
}

bool SettingsManager::chatSetupDismissed() const
{
    return m_settings.value(QStringLiteral("ui/chatSetupDismissed"), false).toBool();
}

void SettingsManager::setChatSetupDismissed(bool dismissed)
{
    m_settings.setValue(QStringLiteral("ui/chatSetupDismissed"), dismissed);
}

QString SettingsManager::claudeCode(const QString &key) const
{
    return m_settings.value(QStringLiteral("claudeCode/") + key).toString();
}

void SettingsManager::setClaudeCode(const QString &key, const QString &value)
{
    m_settings.setValue(QStringLiteral("claudeCode/") + key, value);
}

QJsonObject SettingsManager::codeImage() const
{
    return QJsonDocument::fromJson(m_settings.value(QStringLiteral("codeImage/style")).toByteArray()).object();
}

void SettingsManager::setCodeImage(const QJsonObject &style)
{
    m_settings.setValue(QStringLiteral("codeImage/style"), QJsonDocument(style).toJson(QJsonDocument::Compact));
}

QString SettingsManager::chatPage() const
{
    return m_settings.value(QStringLiteral("ai/page"), QStringLiteral("qode")).toString();
}

void SettingsManager::setChatPage(const QString &page)
{
    m_settings.setValue(QStringLiteral("ai/page"), page);
}

void SettingsManager::setProject(const QString &root)
{
    const QString before = theme();
    m_projectRoot = root;
    m_data = QJsonObject();
    if (!root.isEmpty()) {
        QFile f(projectFilePath());
        if (f.open(QIODevice::ReadOnly))
            m_data = QJsonDocument::fromJson(f.readAll()).object();
        else
            migrateLegacyProjectData(root);
        m_data.insert(QStringLiteral("version"), 1);
        m_data.insert(QStringLiteral("root"), root);
        saveProject();
    }
    if (theme() != before)
        emit themeChanged(theme());
    emit editorSettingsChanged();
    emit saveSettingsChanged();
    emit projectSettingsChanged();
}

void SettingsManager::saveProject() const
{
    if (m_projectRoot.isEmpty())
        return;
    const QString path = projectFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(m_data).toJson(QJsonDocument::Indented));
        f.commit();
    }
}

// Run commands, bookmarks and open files used to be global keys in QODE.conf. The project that
// was open last owns them; they are moved into its file and removed from the conf.
void SettingsManager::migrateLegacyProjectData(const QString &root)
{
    if (m_settings.value(QStringLiteral("session/project")).toString() != root)
        return;
    m_settings.beginGroup(QStringLiteral("run"));
    QJsonObject run;
    for (const QString &k : m_settings.childKeys())
        run.insert(k, m_settings.value(k).toString());
    m_settings.endGroup();
    if (!run.isEmpty())
        m_data.insert(QStringLiteral("run"), run);

    const QVariant raw = m_settings.value(QStringLiteral("session/bookmarks"));
    const QString json = raw.typeId() == QMetaType::QStringList ? raw.toStringList().join(QLatin1Char(',')) : raw.toString();
    const QJsonObject bm = QJsonDocument::fromJson(json.toUtf8()).object();
    if (!bm.isEmpty())
        m_data.insert(QStringLiteral("bookmarks"), bm);

    QJsonObject session;
    session.insert(QStringLiteral("openFiles"), QJsonArray::fromStringList(m_settings.value(QStringLiteral("session/openFiles")).toStringList()));
    session.insert(QStringLiteral("activeFile"), m_settings.value(QStringLiteral("session/activeFile")).toString());
    m_data.insert(QStringLiteral("session"), session);

    m_settings.remove(QStringLiteral("run"));
    m_settings.remove(QStringLiteral("session/bookmarks"));
    m_settings.remove(QStringLiteral("session/openFiles"));
    m_settings.remove(QStringLiteral("session/activeFile"));
}
