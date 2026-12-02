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
#include "android/PreviewRenderer.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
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
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>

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
    connect(m_previewPanel, &ComposePreviewPanel::refreshRequested, this, &MainWindow::refreshComposePreview);
    connect(m_previewPanel, &ComposePreviewPanel::noticeActionRequested, this, &MainWindow::composePreviewNoticeAction);
    connect(m_previewPanel, &ComposePreviewPanel::sourceRequested, this, open);
    connect(m_previewPanel, &ComposePreviewPanel::functionRequested, this, [this, open](int line) {
        if (!m_previewFile.isEmpty())
            open(m_previewFile, line + 1);
    });
    connect(m_previewPanel, &ComposePreviewPanel::runRequested, this, [this](const QString &key) {
        for (const PreviewItem &it : std::as_const(m_previewItems))
            if (it.key == key) {
                if (!m_editors->openFile(m_previewFile))
                    return;
                if (Document *doc = m_editors->documentForPath(m_previewFile))
                    runComposePreview(doc, it.composable.section(QLatin1Char('.'), 0, -2), it.composable.section(QLatin1Char('.'), -1),
                                      it.provider, false);
                return;
            }
    });

    m_previewRenderer = new PreviewRenderer(this);
    connect(m_previewRenderer, &PreviewRenderer::rendered, this, &MainWindow::composePreviewRendered);
    connect(m_previewRenderer, &PreviewRenderer::failed, this, [this](const QString &message) {
        m_previewNotice = NoticeRetry;
        m_previewPanel->setNotice(message.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")), tr("Try Again"), true);
        m_previewPanel->setStatus(QString());
    });
    connect(m_previewRenderer, &PreviewRenderer::stateChanged, this, [this](const QString &text) {
        if (!m_previewBuildPending && !m_androidCheck->isRunning())
            m_previewPanel->setStatus(text);
    });

    connect(m_androidCheck, &AndroidCheck::started, this, [this] {
        if (composePreviewShown() && !m_previewItems.isEmpty())
            m_previewPanel->setStatus(tr("Building…"), tr("Compiling the module with Gradle (the Android build check), then drawing the previews"));
    });
    // Live reload compiles the same variant on every save (and the check waits for it): draw from its classes.
    connect(m_androidRunner, &AndroidRunner::buildFinished, this, [this](bool failed) {
        if (!failed && composePreviewShown())
            renderComposePreviews();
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
    Document *d = m_editors->documentForPath(m_previewFile);
    QString text;
    if (d)
        text = d->text();
    else {
        QFile f(m_previewFile);
        if (f.open(QIODevice::ReadOnly))
            text = QString::fromUtf8(f.readAll());
    }
    QList<PreviewItem> items;
    QList<ComposePreviewPanel::Card> cards;
    for (const ComposePreview::Entry &e : ComposePreview::find(m_previewFile, text)) {
        for (int c = 0; c < e.configs.size(); ++c) {
            const ComposePreview::Config &cfg = e.configs.at(c);
            const QString base = e.composable() + QLatin1Char('#') + QString::number(c);
            const int values = e.provider.isEmpty() ? 1 : qMax(1, m_previewCounts.value(base, 1));
            for (int v = 0; v < values; ++v) {
                PreviewItem it;
                it.key = base + QLatin1Char('@') + QString::number(v);
                it.composable = e.composable();
                it.provider = e.provider;
                it.providerIndex = v;
                it.config = cfg;
                it.line = e.line;
                it.title = e.function;
                items << it;
                QString detail = cfg.label();
                if (!e.provider.isEmpty())
                    detail = (detail.isEmpty() ? QString() : detail + QStringLiteral(" · ")) + tr("value %1").arg(v + 1);
                cards << ComposePreviewPanel::Card{it.key, e.function, detail.toHtmlEscaped(), e.line};
            }
        }
    }
    m_previewItems = items;
    m_previewPanel->setCards(m_previewFile, cards);
    m_previewPanel->setEmptyText(tr("No @Preview functions in %1.").arg(QFileInfo(m_previewFile).fileName()));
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

void MainWindow::refreshComposePreview()
{
    if (!m_previewPanel || !m_projects->hasProject())
        return;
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
        return;
    }
    if (!compiled) {
        m_previewPanel->setStatus(tr("The build failed: the previews show the last successful build (Tasks > Problems lists the errors)"));
        return;
    }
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
        return;
    }
    if (m_previewItems.isEmpty() || m_previewModule.isEmpty())
        return;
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
    for (const PreviewItem &it : std::as_const(m_previewItems)) {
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
