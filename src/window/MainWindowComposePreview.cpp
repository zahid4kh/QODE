// The Compose Preview panel: the @Preview functions of the Kotlin file in the editor, drawn with layoutlib.
//
// The Android build check (AndroidCheck) compiles the module after a save; while the panel shows, the check also runs
// QODE's init script task qodePreviewInfo for the file's module, which writes its classes, libraries and resource
// folders to a JSON file in the cache. After a check that compiled, PreviewRenderer draws every preview of the file
// again from the new classes. The rendering library is downloaded on the user's click (LayoutlibSetup).
#include "MainWindow.h"

#include "android/AndroidCheck.h"
#include "android/AndroidProject.h"
#include "android/AndroidRunner.h"
#include "android/ComposePreview.h"
#include "android/ComposePreviewPanel.h"
#include "android/LayoutlibSetup.h"
#include "android/PreviewGallery.h"
#include "android/PreviewRenderer.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "jvm/JvmTools.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "project/ProjectFiles.h"
#include "project/ProjectManager.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QBuffer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>

#include <utility>

namespace {

enum PreviewNotice { NoticeNone, NoticeDownload, NoticeCancelDownload, NoticeRetry, NoticeAddTooling };

QString previewInitScript()
{
    QFile res(QStringLiteral(":/compose-preview/qode-preview.init.gradle"));
    if (!res.open(QIODevice::ReadOnly))
        return {};
    const QByteArray body = res.readAll();
    const QString dir = AppPaths::cache(QStringLiteral("compose-preview"));
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/qode-preview.init.gradle");
    QFile cur(path);
    if (!cur.open(QIODevice::ReadOnly) || cur.readAll() != body) {
        cur.close();
        QSaveFile out(path);
        if (out.open(QIODevice::WriteOnly)) {
            out.write(body);
            out.commit();
        }
    }
    return path;
}

// ui-tooling (ComposeViewAdapter) among the libraries: its jar is named after it (Gradle's transforms keep the
// artifact's name: ui-tooling-runtime.jar, ui-tooling-android-1.9.0/jars/classes.jar …); ui-tooling-preview and
// ui-tooling-data are other artifacts.
bool hasTooling(const QJsonArray &jars)
{
    for (const QJsonValue &v : jars) {
        const QString p = QDir::fromNativeSeparators(v.toString());
        int at = -1;
        while ((at = int(p.indexOf(QLatin1String("ui-tooling"), at + 1))) >= 0) {
            const QStringView rest = QStringView(p).mid(at + 10);
            if (!rest.startsWith(QLatin1String("-preview")) && !rest.startsWith(QLatin1String("-data")))
                return true;
        }
    }
    return false;
}

// A Kotlin file's saved text (the classes the renderer loads were compiled from it).
QString savedText(const QString &path)
{
    QString text;
    FileManager::readText(path, &text);
    return text;
}

QHash<QString, QString> savedTexts(const QStringList &files)
{
    QHash<QString, QString> out;
    for (const QString &f : files)
        out.insert(f, savedText(f));
    return out;
}

QString imageFile(const QString &key)
{
    const QByteArray h = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    return AppPaths::cache(QStringLiteral("compose-preview/images/") + QString::fromLatin1(h) + QStringLiteral(".png"));
}

} // namespace

ComposePreviewPanel *MainWindow::composePreviewPanel()
{
    if (m_previewPanel)
        return m_previewPanel;
    m_previewPanel = new ComposePreviewPanel(this);
    m_rightStack->addWidget(m_previewPanel);
    m_previewPanel->setResolvers(
        [this](const QString &fileName) {
            if (!m_previewFile.isEmpty() && QFileInfo(m_previewFile).fileName() == fileName)
                return m_previewFile;
            return resolveSource(QString(), fileName);
        },
        [this](const QString &cls, const QString &fileName) {
            const QString pkg = cls.contains(QLatin1Char('.')) ? cls.section(QLatin1Char('.'), 0, -2).replace(QLatin1Char('.'), QLatin1Char('/')) : QString();
            return resolveSource(pkg, fileName);
        });
    auto open = [this](const QString &path, int line) {
        m_editorHiddenByUser = false;
        if (m_editors->openFileAt(path, line, 1))
            setEditorColumnVisible(true);
    };
    connect(m_previewPanel, &ComposePreviewPanel::closeRequested, this, &MainWindow::hideMedia);
    connect(m_previewPanel, &ComposePreviewPanel::refreshRequested, this, [this] { refreshComposePreview(); });
    connect(m_previewPanel, &ComposePreviewPanel::noticeActionRequested, this, &MainWindow::composePreviewNoticeAction);
    connect(m_previewPanel, &ComposePreviewPanel::sourceRequested, this, open);
    connect(m_previewPanel, &ComposePreviewPanel::functionRequested, this, [this, open](const QString &file, int line) {
        const QString path = file.isEmpty() ? m_previewFile : file;
        if (!path.isEmpty())
            open(path, qMax(1, line + 1));
    });
    connect(m_previewPanel, &ComposePreviewPanel::optionsChanged, this, [this](bool gallery, bool dark, bool largeFont) {
        m_previewGallery = gallery;
        m_previewDark = dark;
        m_previewLargeFont = largeFont;
        SettingsManager::instance().setComposePreview(QJsonObject{{QStringLiteral("gallery"), gallery},
                                                                  {QStringLiteral("dark"), dark},
                                                                  {QStringLiteral("largeFont"), largeFont}});
        updateComposePreviewCards();
        renderComposePreviews();
    });
    connect(m_previewPanel, &ComposePreviewPanel::runRequested, this, [this](const QString &key) {
        for (const PreviewItem &it : std::as_const(m_previewItems))
            if (it.key == key) {
                if (!m_editors->openFile(it.file))
                    return;
                if (Document *doc = m_editors->documentForPath(it.file))
                    runComposePreview(doc, it.composable.section(QLatin1Char('.'), 0, -2), it.composable.section(QLatin1Char('.'), -1),
                                      it.provider, false);
                return;
            }
    });

    m_previewRenderer = new PreviewRenderer(this);
    connect(m_previewRenderer, &PreviewRenderer::rendered, this, &MainWindow::composePreviewRendered);
    connect(m_previewRenderer, &PreviewRenderer::failed, this, [this](const QString &message) {
        composePreviewFailed(message);
        m_previewNotice = NoticeRetry;
        m_previewPanel->setNotice(message.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")), tr("Try Again"), true);
        m_previewPanel->setStatus(QString());
    });
    connect(m_previewRenderer, &PreviewRenderer::stateChanged, this, [this](const QString &text) {
        if (!m_previewBuildPending && !m_androidCheck->isRunning())
            m_previewPanel->setStatus(text);
    });

    connect(m_androidCheck, &AndroidCheck::started, this, [this] {
        if (composePreviewShown())
            composePreviewSnapshot();
        if (composePreviewShown() && !m_previewItems.isEmpty())
            m_previewPanel->setStatus(tr("Building…"), tr("Compiling the module with Gradle (the Android build check), then drawing the previews"));
    });
    // Live reload compiles the same variant on every save (and the check waits for it): draw from its classes.
    connect(m_androidRunner, &AndroidRunner::buildFinished, this, [this](bool failed) {
        if (!failed && composePreviewShown()) {
            composePreviewSnapshot(); // just after the build: the saved text is what it compiled, short of a save meanwhile
            m_previewCompiled = std::exchange(m_previewSnapshot, {});
            m_previewCompiledModule = m_previewSnapshotModule;
            m_previewTool.building = false;
            renderComposePreviews();
        }
    });

    m_previewCardsTimer = new QTimer(this);
    m_previewCardsTimer->setSingleShot(true);
    m_previewCardsTimer->setInterval(400);
    connect(m_previewCardsTimer, &QTimer::timeout, this, &MainWindow::updateComposePreviewCards);
    connect(m_editors, &EditorManager::currentChanged, this, [this] {
        if (!composePreviewShown())
            return;
        Document *d = m_editors->currentDocument();
        if (d && d->filePath().endsWith(QLatin1String(".kt")) && !Platform::samePath(d->filePath(), m_previewFile)) {
            updateComposePreviewCards();
            renderComposePreviews();
        }
    });
    connect(m_editors, &EditorManager::documentStateChanged, this, [this] {
        if (composePreviewShown())
            m_previewCardsTimer->start(); // titles and lines follow the edits; the images wait for the next build
    });
    connect(m_projects, &ProjectManager::projectClosed, this, [this] {
        m_previewRenderer->stop();
        m_previewItems.clear();
        m_previewCounts.clear();
        m_previewFile.clear();
        m_previewModule.clear();
        m_previewSnapshot.clear();
        m_previewCompiled.clear();
        m_previewHashes.clear();
        m_previewCache.save();
        composePreviewFailed(tr("the project was closed"));
        if (m_previewPanel)
            m_previewPanel->setCards(QString(), {});
    });
    return m_previewPanel;
}

bool MainWindow::composePreviewShown() const
{
    return m_previewPanel && rightPanelShows(m_previewPanel);
}

void MainWindow::toggleComposePreview()
{
    if (!androidAvailable())
        return;
    if (composePreviewShown()) {
        hideMedia();
        return;
    }
    showComposePreview();
}

void MainWindow::showComposePreview(const QString &focusKey)
{
    Q_UNUSED(focusKey)
    if (!androidAvailable())
        return;
    showInRightPanel(composePreviewPanel());
    const QJsonObject options = SettingsManager::instance().composePreview();
    m_previewGallery = options.value(QStringLiteral("gallery")).toBool();
    m_previewDark = options.value(QStringLiteral("dark")).toBool();
    m_previewLargeFont = options.value(QStringLiteral("largeFont")).toBool();
    m_previewPanel->setOptions(m_previewGallery, m_previewDark, m_previewLargeFont);
    m_projectFiles->ensureFresh(); // clicks in a preview are matched against the project's files
    updateComposePreviewCards();
    renderComposePreviews();
}

QString MainWindow::composePreviewInfoFile(const QString &root, const QString &module) const
{
    const QByteArray h = QCryptographicHash::hash(QDir::cleanPath(root).toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
    QString name = module;
    name.replace(QLatin1Char(':'), QLatin1Char('_'));
    return AppPaths::cache(QStringLiteral("compose-preview/projects/") + QString::fromLatin1(h) + QLatin1Char('/') + name + QStringLiteral(".json"));
}

void MainWindow::updateComposePreviewCards()
{
    if (!m_previewPanel)
        return;
    Document *doc = m_editors->currentDocument();
    // Another kind of file: the panel keeps the last Kotlin file's previews.
    if (doc && doc->filePath().endsWith(QLatin1String(".kt")))
        m_previewFile = doc->filePath();
    if (m_previewFile.isEmpty() || !m_projects->hasProject()) {
        m_previewItems.clear();
        m_previewPanel->setCards(QString(), {});
        m_previewPanel->setEmptyText(tr("Open a Kotlin file with @Preview functions."));
        return;
    }
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.moduleOf(m_previewFile);
    if (!m) {
        m_previewItems.clear();
        m_previewPanel->setCards(m_previewFile, {});
        m_previewPanel->setEmptyText(tr("This file is not in an Android module."));
        return;
    }
    m_previewModule = m->path;
    m_previewVariant = m->variantLike(p.pickVariant(SettingsManager::instance().androidVariant()));
    // The editor's text where the file is open (titles and lines follow the edits), else the saved one.
    auto textOf = [this](const QString &path) {
        if (Document *d = m_editors->documentForPath(path))
            return d->text();
        return savedText(path);
    };
    const QStringList files = m_previewGallery ? PreviewGallery::sourceFiles(m->dir) : QStringList{m_previewFile};
    QList<PreviewItem> items;
    QList<ComposePreviewPanel::Card> cards;
    for (const QString &file : files) {
        const QString text = textOf(file);
        if (!text.contains(QLatin1String("Preview")))
            continue;
        for (const ComposePreview::Entry &e : ComposePreview::find(file, text)) {
            for (const PreviewGallery::Variant &var : PreviewGallery::variants(e.configs, m_previewDark, m_previewLargeFont)) {
                const QString base = e.composable() + QLatin1Char('#') + QString::number(var.index)
                                   + (var.tag.isEmpty() ? QString() : QLatin1Char('~') + var.tag);
                const int values = e.provider.isEmpty() ? 1 : qMax(1, m_previewCounts.value(base, 1));
                for (int v = 0; v < values; ++v) {
                    PreviewItem it;
                    it.key = base + QLatin1Char('@') + QString::number(v);
                    it.composable = e.composable();
                    it.provider = e.provider;
                    it.providerIndex = v;
                    it.config = var.config;
                    it.line = e.line;
                    it.title = e.function;
                    it.file = file;
                    items << it;
                    QString detail = var.config.label();
                    if (!e.provider.isEmpty())
                        detail = (detail.isEmpty() ? QString() : detail + QStringLiteral(" · ")) + tr("value %1").arg(v + 1);
                    cards << ComposePreviewPanel::Card{it.key, e.function, detail.toHtmlEscaped(), e.line, file};
                }
            }
        }
    }
    m_previewItems = items;
    const QString moduleName = m->path == QLatin1String(":") ? QFileInfo(m->dir).fileName() : m->path.mid(1);
    m_previewPanel->setCards(m_previewGallery ? tr("Module %1").arg(moduleName) : m_previewFile, cards);
    m_previewPanel->setEmptyText(m_previewGallery ? tr("No @Preview functions in the %1 module.").arg(moduleName)
                                                  : tr("No @Preview functions in %1.").arg(QFileInfo(m_previewFile).fileName()));
}

void MainWindow::composePreviewSnapshot()
{
    if (!m_projects->hasProject())
        return;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = m_previewFile.isEmpty() ? nullptr : p.moduleOf(m_previewFile);
    if (!m) {
        m_previewSnapshot.clear();
        return;
    }
    m_previewSnapshot = savedTexts(PreviewGallery::sourceFiles(m->dir));
    m_previewSnapshotModule = m->path;
}

QStringList MainWindow::composePreviewCheckArgs(const QString &root)
{
    if (!composePreviewShown() || m_previewModule.isEmpty() || !LayoutlibSetup::installed())
        return {};
    const QString script = previewInitScript();
    if (script.isEmpty())
        return {};
    const QString pre = m_previewModule == QLatin1String(":") ? QString() : m_previewModule;
    return {QStringLiteral("--init-script"), script, QStringLiteral("-Pqode.preview.module=") + m_previewModule,
            QStringLiteral("-Pqode.preview.variant=") + (m_previewVariant.isEmpty() ? QStringLiteral("debug") : m_previewVariant),
            QStringLiteral("-Pqode.preview.out=") + QDir::toNativeSeparators(composePreviewInfoFile(root, m_previewModule)),
            pre + QStringLiteral(":qodePreviewInfo")};
}

void MainWindow::refreshComposePreview(bool force)
{
    if (!m_previewPanel || !m_projects->hasProject())
        return;
    if (force)
        m_previewForce = true;
    updateComposePreviewCards();
    if (!LayoutlibSetup::installed()) {
        renderComposePreviews(); // shows the download notice
        return;
    }
    m_previewBuildPending = true;
    m_previewPanel->setStatus(tr("Building…"), tr("Compiling the module with Gradle (the Android build check), then drawing the previews"));
    if (androidBuildBusy()) {
        m_androidCheckDue = true; // after Run / live reload / the terminal's build
        m_previewPanel->setStatus(tr("Waiting for the running build…"));
        return;
    }
    runAndroidCheck();
}

void MainWindow::composePreviewBuilt(bool compiled, bool failedToRun, const QString &reason)
{
    if (!composePreviewShown())
        return;
    m_previewBuildPending = false;
    if (failedToRun) {
        m_previewPanel->setStatus(tr("The build did not run: %1").arg(reason.isEmpty() ? tr("Gradle failed before compiling") : reason));
        composePreviewFailed(tr("the build did not run: %1").arg(reason.isEmpty() ? tr("Gradle failed before compiling") : reason));
        return;
    }
    if (!compiled) {
        m_previewPanel->setStatus(tr("The build failed: the previews show the last successful build (Tasks > Problems lists the errors)"));
        composePreviewFailed(tr("the build failed: android_check lists the errors"));
        return;
    }
    if (!m_previewSnapshot.isEmpty()) {
        m_previewCompiled = std::exchange(m_previewSnapshot, {});
        m_previewCompiledModule = m_previewSnapshotModule;
    }
    m_previewTool.building = false;
    m_previewPanel->setStatus(QString());
    renderComposePreviews();
}

void MainWindow::renderComposePreviews()
{
    if (!composePreviewShown() || !m_projects->hasProject())
        return;
    if (m_layoutlibSetup && m_layoutlibSetup->isRunning())
        return;
    if (!LayoutlibSetup::installed()) {
        m_previewNotice = NoticeDownload;
        m_previewPanel->setNotice(tr("Drawing previews needs Android's rendering library, layoutlib (the one Android Studio uses): a "
                                     "one-time download of %1 from Google's Maven repository, about 350 MB on disk in QODE's data folder.")
                                      .arg(QLocale().formattedDataSize(LayoutlibSetup::downloadSize())),
                                  tr("Download"));
        composePreviewFailed(tr("drawing previews needs layoutlib, a one-time download of about %1 that the user starts with Download "
                                "in the Compose Preview panel (shown now)")
                                 .arg(QLocale().formattedDataSize(LayoutlibSetup::downloadSize())));
        return;
    }
    if (m_previewItems.isEmpty() || m_previewModule.isEmpty()) {
        if (m_previewTool.active && !m_previewTool.building)
            m_previewTool.waiting.clear(); // nothing to draw
        return;
    }
    const QString root = m_projects->root();
    QFile f(composePreviewInfoFile(root, m_previewModule));
    if (!f.open(QIODevice::ReadOnly)) {
        if (!m_previewBuildPending && !m_androidCheck->isRunning())
            refreshComposePreview(); // the module was never built for the previews
        return;
    }
    const QJsonObject info = QJsonDocument::fromJson(f.readAll()).object();
    if (!hasTooling(info.value(QStringLiteral("libraryJars")).toArray())) {
        m_previewNotice = NoticeAddTooling;
        m_previewPanel->setNotice(tr("Previews are drawn by Compose's ui-tooling library, and the %1 variant of %2 does not include it. "
                                     "Android Studio's projects add it as debugImplementation(\"androidx.compose.ui:ui-tooling\").")
                                      .arg(m_previewVariant, m_previewModule),
                                  tr("Add ui-tooling"));
        composePreviewFailed(tr("the %1 variant of %2 lacks androidx.compose.ui:ui-tooling (debugImplementation), which draws previews; "
                                "the panel offers to add it")
                                 .arg(m_previewVariant, m_previewModule));
        return;
    }
    if (m_previewNotice != NoticeNone) {
        m_previewNotice = NoticeNone;
        m_previewPanel->setNotice(QString());
    }
    const AndroidProject p = AndroidProject::detect(root);
    QJsonObject project = info;
    project.insert(QStringLiteral("extraJars"), QJsonArray{QDir::toNativeSeparators(LayoutlibSetup::animationToolingJar())});
    if (const AndroidProject::Module *m = p.moduleOf(m_previewFile)) {
        // The app's theme from its manifest (a library: the app module's), as the activity would have it.
        QString theme = m->manifest.application.value(QStringLiteral("theme"));
        if (theme.isEmpty())
            if (const AndroidProject::Module *app = p.appModule(SettingsManager::instance().androidModule()))
                theme = app->manifest.application.value(QStringLiteral("theme"));
        project.insert(QStringLiteral("theme"), theme);
        project.insert(QStringLiteral("minSdk"), m->minSdk.value.toInt());
    }
    m_previewRenderer->setProject(project);
    m_previewRenderer->cancelQueued();

    // A preview drawn before for the same sources is shown from the cache. Lookups go by the saved sources; a new
    // drawing is stored under the sources its classes were compiled from (unknown: not stored).
    const QString cacheFile = AppPaths::cache(QStringLiteral("compose-preview/gallery/")
                                              + QString::fromLatin1(QCryptographicHash::hash(QDir::cleanPath(root).toUtf8(), QCryptographicHash::Sha1).toHex().left(12))
                                              + QStringLiteral(".json"));
    if (!m_previewCache.isLoaded(cacheFile))
        m_previewCache.load(cacheFile);
    const AndroidProject::Module *mod = p.moduleOf(m_previewFile);
    QByteArray stamp;
    PreviewGallery::SourceIndex saved, compiled;
    if (mod) {
        stamp = PreviewGallery::sharedStamp(mod->dir, mod->buildFile, project);
        saved.build(savedTexts(PreviewGallery::sourceFiles(mod->dir)));
        if (m_previewCompiledModule == m_previewModule)
            compiled.build(m_previewCompiled);
    }
    auto hashOf = [&stamp](const QByteArray &closure) {
        return closure.isEmpty() || stamp.isEmpty() ? QByteArray() : QCryptographicHash::hash(closure + stamp, QCryptographicHash::Sha1).toHex();
    };
    const bool force = std::exchange(m_previewForce, false);
    const int generation = ++m_previewGeneration;
    const QList<PreviewItem> items = m_previewItems;
    if (m_previewTool.active && !m_previewTool.building) {
        m_previewTool.waiting.clear();
        for (const PreviewItem &it : items)
            if (m_previewTool.files.contains(it.file) && !m_previewTool.results.contains(it.key))
                m_previewTool.waiting.insert(it.key);
    }
    for (const PreviewItem &it : items) {
        PreviewRenderer::Result cached;
        if (!force && m_previewCache.lookup(it.key, hashOf(saved.closureHash(it.file)), &cached)) {
            composePreviewRendered(cached);
            if (generation != m_previewGeneration)
                return; // a provider's count changed: the cards were made again and drawn by a newer call
            continue;
        }
        m_previewHashes.insert(it.key, hashOf(compiled.closureHash(it.file)));
        PreviewRenderer::Request r;
        r.key = it.key;
        r.composable = it.composable;
        r.provider = it.provider;
        r.providerIndex = it.providerIndex;
        r.config = it.config;
        r.out = imageFile(root + QLatin1Char('|') + it.key);
        m_previewPanel->setRendering(it.key);
        m_previewRenderer->render(r);
    }
}

void MainWindow::composePreviewRendered(const PreviewRenderer::Result &result)
{
    if (!m_previewPanel)
        return;
    int dpi = 420;
    if (result.ok && result.errors.isEmpty()) {
        const QByteArray hash = m_previewHashes.take(result.key);
        if (!hash.isEmpty()) {
            m_previewCache.store(result.key, hash, result);
            m_previewCache.save();
        }
    }
    if (m_previewTool.active && !m_previewTool.building) {
        m_previewTool.results.insert(result.key, result);
        m_previewTool.waiting.remove(result.key);
    }
    for (const PreviewItem &it : std::as_const(m_previewItems))
        if (it.key == result.key) {
            dpi = it.config.dpi;
            // A @PreviewParameter provider: one card per value, known after the first one is drawn.
            if (!it.provider.isEmpty() && it.providerIndex == 0) {
                const QString base = result.key.section(QLatin1Char('@'), 0, 0);
                if (m_previewCounts.value(base, 1) != result.count) {
                    m_previewCounts.insert(base, result.count);
                    m_previewPanel->setResult(result, dpi);
                    updateComposePreviewCards();
                    renderComposePreviews();
                    return;
                }
            }
            break;
        }
    m_previewPanel->setResult(result, dpi);
}

void MainWindow::composePreviewNoticeAction()
{
    switch (m_previewNotice) {
    case NoticeDownload: {
        if (!m_layoutlibSetup) {
            m_layoutlibSetup = new LayoutlibSetup(this);
            connect(m_layoutlibSetup, &LayoutlibSetup::stageChanged, this, [this](const QString &text) {
                m_previewPanel->setNotice(text.toHtmlEscaped(), tr("Cancel"));
            });
            connect(m_layoutlibSetup, &LayoutlibSetup::progress, this, [this](qint64 done, qint64 total) { m_previewPanel->setProgress(done, total); });
            connect(m_layoutlibSetup, &LayoutlibSetup::failed, this, [this](const QString &error) {
                m_previewNotice = NoticeDownload;
                m_previewPanel->setNotice(error.toHtmlEscaped(), tr("Download"), true);
            });
            connect(m_layoutlibSetup, &LayoutlibSetup::finished, this, [this] {
                m_previewNotice = NoticeNone;
                m_previewPanel->setNotice(QString());
                statusBar()->showMessage(tr("Compose Preview: the rendering library is ready"), 5000);
                refreshComposePreview();
            });
        }
        m_previewNotice = NoticeCancelDownload;
        m_layoutlibSetup->start();
        break;
    }
    case NoticeCancelDownload:
        if (m_layoutlibSetup)
            m_layoutlibSetup->cancel();
        break;
    case NoticeRetry:
        m_previewNotice = NoticeNone;
        m_previewPanel->setNotice(QString());
        m_previewRenderer->stop();
        refreshComposePreview();
        break;
    case NoticeAddTooling: {
        if (!m_projects->hasProject())
            return;
        const QString root = m_projects->root();
        const AndroidProject p = AndroidProject::detect(root);
        const AndroidProject::Module *own = p.moduleOf(m_previewFile);
        if (!own)
            return;
        if (ensureComposeTooling(root, own->buildFile, own->buildFile, tr("Compose Preview"),
                                 tr("Drawing previews needs Compose's ui-tooling library in debug builds.")))
            refreshComposePreview();
        break;
    }
    default:
        break;
    }
}

// --- The chat's compose_previews ----------------------------------------------------------------------------------------

void MainWindow::composePreviewFailed(const QString &why)
{
    if (m_previewTool.active && m_previewTool.error.isEmpty())
        m_previewTool.error = why;
}

// Start: {file} or {files: [...]} (the chat's edited files) → the panel shows them (one file, or the module's grid limited
// to them), a build check runs and the previews are drawn. {state: true} until done, then the answer: one line per
// preview and small pictures.
QJsonObject MainWindow::ideComposePreviews(const QJsonObject &args)
{
    auto failure = [](const QString &message) { return QJsonObject{{"error", message}}; };
    if (args.value("state").toBool()) {
        if (!m_previewTool.active)
            return failure(QStringLiteral("no previews are being drawn"));
        if (m_previewTool.error.isEmpty() && !composePreviewShown())
            m_previewTool.error = QStringLiteral("the Compose Preview panel was closed");
        if (m_previewTool.error.isEmpty() && (m_previewTool.building || !m_previewTool.waiting.isEmpty()))
            return QJsonObject{{"running", true}};
        m_previewTool.active = false;
        if (!m_previewTool.error.isEmpty())
            return failure(m_previewTool.error);

        constexpr int kMaxPictures = 8;
        constexpr int kSide = 360; // pixels on the long side: a picture costs about 150 tokens
        QStringList lines;
        QJsonArray images;
        int drawn = 0, failed = 0, skipped = 0;
        for (const PreviewItem &it : std::as_const(m_previewItems)) {
            if (!m_previewTool.files.contains(it.file))
                continue;
            const auto found = m_previewTool.results.constFind(it.key);
            QString line = QStringLiteral("%1:%2 %3").arg(ideRelative(it.file)).arg(it.line + 1).arg(it.title);
            const QString label = it.config.label();
            if (!label.isEmpty())
                line += QStringLiteral(" (%1)").arg(label);
            if (!it.provider.isEmpty())
                line += QStringLiteral(" value %1").arg(it.providerIndex + 1);
            if (found == m_previewTool.results.constEnd()) {
                lines << line + QStringLiteral(": not drawn");
                continue;
            }
            const PreviewRenderer::Result &r = found.value();
            if (!r.errors.isEmpty()) {
                ++failed;
                QString where;
                for (const PreviewRenderer::Frame &f : r.errors.first().frames) {
                    const QString path = f.file.isEmpty() ? QString() : resolveSource(f.cls.contains(QLatin1Char('.')) ? f.cls.section(QLatin1Char('.'), 0, -2).replace(QLatin1Char('.'), QLatin1Char('/')) : QString(), f.file);
                    if (!path.isEmpty()) {
                        where = QStringLiteral(" at %1:%2").arg(ideRelative(path)).arg(f.line);
                        break;
                    }
                }
                lines << line + QStringLiteral(": error: %1%2").arg(r.errors.first().message.left(400).simplified(), where);
            }
            QImage image;
            if (!r.image.isEmpty())
                image.load(r.image);
            if (image.isNull()) {
                if (r.errors.isEmpty())
                    lines << line + QStringLiteral(": nothing drawn");
                continue;
            }
            const int dpi = qMax(1, it.config.dpi);
            const QString size = QStringLiteral("%1x%2 dp").arg(qRound(image.width() * 160.0 / dpi)).arg(qRound(image.height() * 160.0 / dpi));
            if (images.size() >= kMaxPictures) {
                ++skipped;
                if (r.errors.isEmpty())
                    lines << line + QStringLiteral(": drawn, %1 (no picture: %2 at most)").arg(size).arg(kMaxPictures);
                continue;
            }
            if (qMax(image.width(), image.height()) > kSide)
                image = image.scaled(kSide, kSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            image.save(&buffer, "PNG");
            images.append(QJsonObject{{"mimeType", "image/png"}, {"data", QString::fromLatin1(png.toBase64())}});
            ++drawn;
            if (r.errors.isEmpty())
                lines << line + QStringLiteral(": picture %1, %2").arg(images.size()).arg(size);
            else
                lines.last() += QStringLiteral(" (picture %1 shows what was drawn)").arg(images.size());
        }
        if (lines.isEmpty())
            return failure(QStringLiteral("no @Preview functions to draw in %1").arg(ideRelative(m_previewTool.files.value(0))));
        QJsonObject r{{"previews", lines.join(QLatin1Char('\n'))},
                      {"summary", QStringLiteral("%1 previews drawn%2%3")
                                      .arg(drawn)
                                      .arg(failed ? QStringLiteral(", %1 failed").arg(failed) : QString())
                                      .arg(skipped ? QStringLiteral(", %1 without a picture").arg(skipped) : QString())},
                      {"images", images}};
        return r;
    }

    if (!m_projects->hasProject() || !androidAvailable())
        return failure(QStringLiteral("this project has no Android app module"));
    const QString root = m_projects->root();
    QStringList asked;
    if (!args.value("file").toString().isEmpty())
        asked << args.value("file").toString();
    else
        for (const QJsonValue &v : args.value("files").toArray())
            asked << v.toString();
    QStringList files;
    for (const QString &f : std::as_const(asked)) {
        const QString abs = QDir::cleanPath(QDir::isAbsolutePath(f) ? f : QDir(root).filePath(f));
        if (abs.endsWith(QLatin1String(".kt")) && Platform::isUnder(abs, root) && !files.contains(abs)
            && !ComposePreview::find(abs, savedText(abs)).isEmpty())
            files << abs;
    }
    if (files.isEmpty()) {
        if (!args.value("file").toString().isEmpty())
            return failure(QStringLiteral("no @Preview functions in %1").arg(args.value("file").toString()));
        Document *d = m_editors->currentDocument();
        if (d && d->filePath().endsWith(QLatin1String(".kt")) && !ComposePreview::find(d->filePath(), d->text()).isEmpty())
            files << d->filePath();
        else
            return failure(QStringLiteral("no Kotlin file with @Preview functions was edited or is open: give file"));
    }
    const AndroidProject p = AndroidProject::detect(root);
    const AndroidProject::Module *m = p.moduleOf(files.first());
    if (!m)
        return failure(QStringLiteral("%1 is not in an Android module").arg(ideRelative(files.first())));
    QStringList other;
    for (int i = int(files.size()) - 1; i > 0; --i)
        if (const AndroidProject::Module *o = p.moduleOf(files.at(i)); !o || o->path != m->path)
            other.prepend(ideRelative(files.takeAt(i)));

    if (!m_editors->openFile(files.first()))
        return failure(QStringLiteral("cannot open %1").arg(ideRelative(files.first())));
    showComposePreview();
    // Several files: the module's grid (for this time only; the user's choice is kept in the settings).
    m_previewGallery = files.size() > 1;
    m_previewPanel->setOptions(m_previewGallery, m_previewDark, m_previewLargeFont);
    updateComposePreviewCards();
    m_previewTool = {};
    m_previewTool.active = true;
    m_previewTool.building = true;
    m_previewTool.files = files;
    if (m_androidRunner && m_androidRunner->isRunning()) {
        // Live reload: its build after each save is the module's build (the check waits until it stops).
        m_previewTool.building = false;
        renderComposePreviews();
    } else {
        refreshComposePreview(false);
    }
    QJsonObject r{{"running", true}};
    if (!other.isEmpty())
        r.insert("skipped", QStringLiteral("other modules: %1").arg(other.join(QStringLiteral(", "))));
    return r;
}
