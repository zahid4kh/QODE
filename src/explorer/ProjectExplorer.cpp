#include "ProjectExplorer.h"
#include "filesystem/WatchGuard.h"
#include "platform/Platform.h"

#include "cpp/CppTools.h"

#include "AndroidTreeModel.h"
#include "ExplorerTree.h"
#include "GitItemDelegate.h"
#include "dialogs/NewFileDialog.h"
#include "filesystem/FileManager.h"
#include "git/GitRepository.h"
#include "project/ProjectModel.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QImage>
#include <QMimeData>
#include <QUrl>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QScrollBar>
#include <QShortcut>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QTreeView>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QActionGroup>

ProjectExplorer::ProjectExplorer(QWidget *parent)
    : QWidget(parent)
{
    m_title = new QLabel(tr("PROJECT"), this);
    m_title->setObjectName(QStringLiteral("panelTitle"));

    m_fsModel = new QFileSystemModel(this);
    m_fsModel->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    m_fsModel->setReadOnly(true);
    // Windows: the model's watches on expanded folders pin their parents; let go around a folder rename or move, then
    // rescan (watching again only covers folders fetched from then on).
    WatchGuard::registerOwner(
        this, [this](const QString &) { m_fsModel->setOption(QFileSystemModel::DontWatchForChanges, true); },
        [this] {
            m_fsModel->setOption(QFileSystemModel::DontWatchForChanges, false);
            refresh();
        });

    m_proxy = new ProjectModel(this);
    m_proxy->setSourceModel(m_fsModel);
    m_proxy->setSortCaseSensitivity(Qt::CaseInsensitive);

    m_tree = new ExplorerTree(this);
    m_tree->setModel(m_proxy);
    m_tree->setSortingEnabled(true);
    m_tree->sortByColumn(0, Qt::AscendingOrder);
    setupTree(m_tree);
    for (int c = 1; c < m_fsModel->columnCount(); ++c)
        m_tree->hideColumn(c);
    m_tree->setVisible(false);

    // "Android ⌄" in the Explorer's section header: Android view or folders (Android builds only).
    m_viewButton = new QToolButton(this);
    m_viewButton->setObjectName(QStringLiteral("sectionHeader"));
    m_viewButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_viewButton->setLayoutDirection(Qt::RightToLeft); // the chevron after the text
    m_viewButton->setPopupMode(QToolButton::InstantPopup);
    m_viewButton->setCursor(Qt::PointingHandCursor);
    m_viewButton->setToolTip(tr("Choose how the Explorer shows the project"));
    Icons::bind(m_viewButton, QStringLiteral(":/new-icons/chevron-down.svg"));
    m_viewButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    {
        auto *menu = new QMenu(m_viewButton);
        menu->setLayoutDirection(Qt::LeftToRight);
        auto *group = new QActionGroup(menu);
        QAction *android = menu->addAction(tr("Android"), this, [this] {
            SettingsManager::instance().setExplorerAndroidView(true);
            showAndroidView(true);
        });
        android->setToolTip(tr("Modules with their manifests, packages, resources and Gradle scripts"));
        QAction *folders = menu->addAction(tr("Project"), this, [this] {
            SettingsManager::instance().setExplorerAndroidView(false);
            showAndroidView(false);
        });
        for (QAction *a : {android, folders}) {
            a->setCheckable(true);
            group->addAction(a);
        }
        menu->addSeparator();
        QAction *compact = menu->addAction(tr("Compact Middle Packages"), this, [this](bool on) {
            SettingsManager::instance().setCompactPackages(on);
            if (m_android)
                m_android->setCompactPackages(on);
        });
        compact->setCheckable(true);
        connect(menu, &QMenu::aboutToShow, this, [this, android, folders, compact] {
            android->setChecked(m_androidView);
            folders->setChecked(!m_androidView);
            compact->setChecked(SettingsManager::instance().compactPackages());
            compact->setEnabled(m_androidView);
        });
        m_viewButton->setMenu(menu);
    }
    m_viewButton->hide();

    m_placeholder = new QLabel(tr("No project open.\n\nUse File → New Project or\nFile → Open Project."), this);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setObjectName(QStringLiteral("emptyText"));
    m_placeholder->setWordWrap(true);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_title);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_placeholder, 1);

    for (auto sig : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved})
        connect(m_fsModel, sig, this, &ProjectExplorer::contentsChanged);
    connect(m_fsModel, &QAbstractItemModel::dataChanged, this, &ProjectExplorer::contentsChanged);
    connect(m_fsModel, &QFileSystemModel::fileRenamed, this, &ProjectExplorer::contentsChanged);

}

void ProjectExplorer::setupTree(ExplorerTree *tree)
{
    tree->setHeaderHidden(true);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    tree->setAnimated(false);
    tree->setUniformRowHeights(true);
    tree->setIndentation(14);
    tree->setProjectRoot(m_root);
    if (m_git)
        tree->setItemDelegate(new GitItemDelegate(m_git, tree));
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, tree->viewport(), qOverload<>(&QWidget::update));
    connect(tree, &ExplorerTree::moveRequested, this, &ProjectExplorer::moveRequested);
    connect(tree, &ExplorerTree::copyRequested, this, &ProjectExplorer::copyInto);
    auto *deleteKey = new QShortcut(QKeySequence(Qt::Key_Delete), tree, nullptr, nullptr, Qt::WidgetShortcut);
    connect(deleteKey, &QShortcut::activated, this, [this, tree] {
        QStringList sel = tree->selectedPaths();
        sel.removeAll(m_root);
        if (sel.size() == 1)
            deletePath(sel.first());
        else if (!sel.isEmpty())
            deletePaths(sel);
    });
    connect(tree, &ExplorerTree::copyShortcut, this, [this, tree] { copyToClipboard(tree->selectedPaths()); });
    connect(tree, &ExplorerTree::pasteShortcut, this, [this] { pasteInto(currentDirectory()); });
    connect(tree, &QTreeView::doubleClicked, this, &ProjectExplorer::onDoubleClicked);
    connect(tree, &QTreeView::customContextMenuRequested, this, &ProjectExplorer::showContextMenu);
}

ExplorerTree *ProjectExplorer::view() const
{
    return m_androidView && m_androidTree ? m_androidTree : m_tree;
}

void ProjectExplorer::setAndroidProject(const AndroidProject &project)
{
    if (!project.isValid()) {
        m_androidRoot.clear();
        m_viewButton->hide();
        showAndroidView(false);
        if (m_android) {
            m_androidKey.clear();
            m_android->setProject(AndroidProject());
        }
        return;
    }
    m_androidRoot = project.root();
    if (!m_android) {
        m_android = new AndroidTreeModel(this);
        m_android->setCompactPackages(SettingsManager::instance().compactPackages());
        m_androidTree = new ExplorerTree(this);
        m_androidTree->setModel(m_android);
        setupTree(m_androidTree);
        m_androidTree->setVisible(false);
        static_cast<QVBoxLayout *>(layout())->insertWidget(layout()->indexOf(m_tree) + 1, m_androidTree, 1);
        connect(m_android, &QAbstractItemModel::modelAboutToBeReset, this, &ProjectExplorer::saveAndroidState);
        connect(m_android, &QAbstractItemModel::modelReset, this, &ProjectExplorer::restoreAndroidState);
    }
    m_android->setShowHidden(m_proxy->showHidden());
    // Only a different build is read again here; the model's own watcher follows files appearing and going.
    QString key = project.root();
    for (const AndroidProject::Module &m : project.modules())
        key += QLatin1Char('\n') + m.path + QLatin1Char('=') + m.dir + QLatin1Char('|') + m.manifest.file + QLatin1Char('|') + QString::number(int(m.kind));
    for (const AndroidProject::GradleModule &m : project.otherModules())
        key += QLatin1Char('\n') + m.path + QLatin1Char('=') + m.dir;
    if (key != m_androidKey) {
        if (m_androidKey.section(QLatin1Char('\n'), 0, 0) != project.root())
            m_androidFresh = true;
        m_androidKey = key;
        m_android->setProject(project);
    }
    m_viewButton->setVisible(!m_root.isEmpty() && Platform::samePath(m_androidRoot, m_root));
    showAndroidView(SettingsManager::instance().explorerAndroidView());
}

void ProjectExplorer::showAndroidView(bool on)
{
    on = on && m_androidTree && !m_viewButton->isHidden();
    const bool has = !m_root.isEmpty();
    const bool changed = on != m_androidView;
    const QString current = changed ? pathFor(view()->currentIndex()) : QString();
    m_androidView = on;
    m_tree->setVisible(has && !on);
    if (m_androidTree)
        m_androidTree->setVisible(has && on);
    updateViewButton();
    if (changed && !current.isEmpty() && current != m_root) // the same file stays selected in the other view
        revealPaths({current});
}

void ProjectExplorer::updateViewButton()
{
    m_viewButton->setText(m_androidView ? tr("ANDROID") : tr("PROJECT"));
}

void ProjectExplorer::saveAndroidState()
{
    if (!m_androidTree)
        return;
    m_androidExpanded.clear();
    m_androidExpandedPaths.clear();
    std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
        for (int r = 0; r < m_android->rowCount(parent); ++r) {
            const QModelIndex i = m_android->index(r, 0, parent);
            if (m_androidTree->isExpanded(i)) {
                m_androidExpanded << m_android->keyOf(i);
                const QString path = pathFor(i);
                if (!path.isEmpty())
                    m_androidExpandedPaths << path;
                walk(i);
            }
        }
    };
    walk(QModelIndex());
    m_androidCurrent = m_android->keyOf(m_androidTree->currentIndex());
    m_androidScroll = m_androidTree->verticalScrollBar()->value();
}

void ProjectExplorer::restoreAndroidState()
{
    if (!m_androidTree)
        return;
    if (m_androidFresh) {
        m_androidFresh = false;
        for (const QModelIndex &i : m_android->initiallyExpanded())
            m_androidTree->expand(i);
        return;
    }
    for (const QString &k : std::as_const(m_androidExpanded)) {
        const QModelIndex i = m_android->indexOfKey(k);
        if (i.isValid())
            m_androidTree->expand(i);
    }
    for (const QString &p : std::as_const(m_androidExpandedPaths))
        for (QModelIndex i = m_android->indexOfPath(p); i.isValid(); i = i.parent())
            m_androidTree->expand(i);
    const QModelIndex cur = m_android->indexOfKey(m_androidCurrent);
    if (cur.isValid())
        m_androidTree->selectionModel()->setCurrentIndex(cur, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_androidTree->verticalScrollBar()->setValue(m_androidScroll);
}

QModelIndex ProjectExplorer::indexForPath(const QString &path) const
{
    if (m_androidView && m_android)
        return m_android->indexOfPath(path);
    return m_proxy->mapFromSource(m_fsModel->index(path));
}

void ProjectExplorer::expandPath(const QString &dir)
{
    const QModelIndex idx = indexForPath(dir);
    for (QModelIndex i = idx; i.isValid(); i = i.parent())
        view()->expand(i);
}

void ProjectExplorer::setShowHidden(bool on)
{
    m_proxy->setShowHidden(on);
    if (m_android)
        m_android->setShowHidden(on);
}

void ProjectExplorer::setGitRepository(GitRepository *repo)
{
    m_git = repo;
    m_proxy->setGitRepository(repo);
    for (ExplorerTree *tree : {m_tree, m_androidTree}) {
        if (!tree)
            continue;
        tree->setItemDelegate(new GitItemDelegate(repo, tree));
    }
    connect(repo, &GitRepository::statusChanged, this, [this] {
        m_tree->viewport()->update();
        if (m_androidTree)
            m_androidTree->viewport()->update();
    });
}

void ProjectExplorer::setProjectRoot(const QString &root)
{
    const bool other = !Platform::samePath(root, m_root);
    m_root = root;
    m_tree->setProjectRoot(root);
    if (m_androidTree)
        m_androidTree->setProjectRoot(root);
    hideNotice();
    const bool has = !root.isEmpty();
    if (other) { // the Android view of this project, when setAndroidProject came first; else it comes with it
        m_viewButton->setVisible(has && !m_androidRoot.isEmpty() && Platform::samePath(m_androidRoot, root));
        m_androidView = false;
        if (m_androidTree)
            m_androidTree->setVisible(false);
    }
    m_tree->setVisible(has && !m_androidView);
    m_placeholder->setVisible(!has);
    m_title->setText(has ? tr("PROJECT — %1").arg(QFileInfo(root).fileName().toUpper()) : tr("PROJECT"));

    if (!has) {
        m_proxy->setProjectRoot({});
        m_fsModel->setRootPath(QString());
        return;
    }
    const QString parentDir = QFileInfo(root).absolutePath();
    m_proxy->setProjectRoot(root);
    m_fsModel->setRootPath(parentDir);
    m_tree->setRootIndex(m_proxy->mapFromSource(m_fsModel->index(parentDir)));
    const QModelIndex rootIdx = m_proxy->mapFromSource(m_fsModel->index(root));
    m_tree->expand(rootIdx);
    m_tree->setCurrentIndex(rootIdx);
    if (other && !m_viewButton->isHidden())
        showAndroidView(SettingsManager::instance().explorerAndroidView());
}

QString ProjectExplorer::pathFor(const QModelIndex &proxyIndex) const
{
    if (!proxyIndex.isValid())
        return {};
    return proxyIndex.data(ProjectModel::PathRole).toString();
}

QString ProjectExplorer::currentDirectory() const
{
    const QString p = pathFor(view()->currentIndex());
    if (p.isEmpty())
        return m_root;
    const QFileInfo fi(p);
    return fi.isDir() ? p : fi.absolutePath();
}

void ProjectExplorer::refresh()
{
    if (m_root.isEmpty())
        return;
    // Re-rooting forces QFileSystemModel to rescan, which also picks up changes inotify missed.
    const QString parentDir = QFileInfo(m_root).absolutePath();
    m_fsModel->setRootPath(QString());
    m_fsModel->setRootPath(parentDir);
    m_tree->setRootIndex(m_proxy->mapFromSource(m_fsModel->index(parentDir)));
    m_tree->expand(m_proxy->mapFromSource(m_fsModel->index(m_root)));
    if (m_android)
        m_android->rebuild();
}

void ProjectExplorer::onDoubleClicked(const QModelIndex &idx)
{
    const QString p = pathFor(idx);
    if (!p.isEmpty() && QFileInfo(p).isFile())
        emit fileActivated(p);
}

void ProjectExplorer::copyToClipboard(const QStringList &paths)
{
    if (paths.isEmpty())
        return;
    auto *mime = new QMimeData;
    QList<QUrl> urls;
    QByteArray gnome = "copy";
    for (const QString &p : paths) {
        urls << QUrl::fromLocalFile(p);
        gnome += '\n' + QUrl::fromLocalFile(p).toEncoded();
    }
    mime->setUrls(urls);
    mime->setData(QStringLiteral("x-special/gnome-copied-files"), gnome);
    mime->setText(paths.join(QLatin1Char('\n')));
    QApplication::clipboard()->setMimeData(mime);
}

bool ProjectExplorer::clipboardHasContent() const
{
    const QMimeData *m = QApplication::clipboard()->mimeData();
    if (!m)
        return false;
    for (const QUrl &u : m->urls())
        if (u.isLocalFile())
            return true;
    return m->hasImage();
}

void ProjectExplorer::pasteInto(const QString &dir)
{
    if (dir.isEmpty())
        return;
    const QMimeData *m = QApplication::clipboard()->mimeData();
    if (!m)
        return;
    QStringList files;
    for (const QUrl &u : m->urls())
        if (u.isLocalFile())
            files << u.toLocalFile();
    if (!files.isEmpty()) {
        copyInto(files, dir);
        return;
    }
    if (m->hasImage()) { // a picture copied from a browser or screenshot tool
        const QImage img = qvariant_cast<QImage>(m->imageData());
        const QString path = FileManager::uniquePath(dir, QStringLiteral("image.png"));
        if (img.isNull() || !img.save(path, "PNG")) {
            showError(tr("Unable to paste"), tr("Could not save the image to:\n%1").arg(FileManager::displayPath(path)));
            return;
        }
        revealPaths({path});
    }
}

void ProjectExplorer::copyInto(const QStringList &sources, const QString &dir)
{
    QStringList made;
    QString firstError;
    for (const QString &src : sources) {
        QString err;
        const QString dest = FileManager::copyInto(src, dir, &err);
        if (dest.isEmpty()) {
            if (firstError.isEmpty())
                firstError = err;
        } else {
            made << dest;
        }
    }
    if (!firstError.isEmpty())
        showError(tr("Unable to paste"), firstError);
    if (made.isEmpty())
        return;
    expandPath(dir);
    revealPaths(made);
}

void ProjectExplorer::showError(const QString &title, const QString &text)
{
    QMessageBox::warning(this, title, text);
}

void ProjectExplorer::createFileIn(const QString &dir)
{
    if (dir.isEmpty())
        return;
    NewFileDialog dlg(NewFileDialog::Kind::File, dir, {}, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString path = QDir(dir).filePath(dlg.name());
    QString err;
    if (!FileManager::createFile(path, &err)) {
        showError(tr("Unable to create file"), tr("Path:\n%1\n\nReason:\n%2").arg(FileManager::displayPath(path), err));
        return;
    }
    // C/C++: a header starts with #pragma once (or a guard, when the project's headers use them), a source with its header.
    const QString starter = CppTools::newFileText(path, m_root);
    if (!starter.isEmpty())
        FileManager::writeFile(path, starter.toUtf8(), nullptr);
    emit fileCreated(path);
}

void ProjectExplorer::createFolderIn(const QString &dir)
{
    if (dir.isEmpty())
        return;
    NewFileDialog dlg(NewFileDialog::Kind::Folder, dir, {}, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString path = QDir(dir).filePath(dlg.name());
    QString err;
    if (!FileManager::createFolder(path, &err)) {
        showError(tr("Unable to create folder"), tr("Path:\n%1\n\nReason:\n%2").arg(FileManager::displayPath(path), err));
        return;
    }
    expandPath(dir);
}

void ProjectExplorer::renamePath(const QString &path)
{
    const QFileInfo fi(path);
    NewFileDialog dlg(NewFileDialog::Kind::Rename, fi.absolutePath(), fi.fileName(), this);
    if (dlg.exec() != QDialog::Accepted || dlg.name() == fi.fileName())
        return;
    const QString target = QDir(fi.absolutePath()).filePath(dlg.name());
    if (receivers(SIGNAL(renameRequested(QString,QString))) > 0) {
        emit renameRequested(path, target);
        return;
    }
    QString err;
    if (!FileManager::renamePath(path, target, &err)) {
        showError(tr("Unable to rename"), tr("Path:\n%1\n\nReason:\n%2").arg(FileManager::displayPath(path), err));
        return;
    }
    emit pathRenamed(path, target);
}

void ProjectExplorer::deletePath(const QString &path)
{
    const QFileInfo fi(path);
    const QString what = fi.isDir() ? tr("folder \"%1\" and everything in it").arg(fi.fileName())
                                    : tr("file \"%1\"").arg(fi.fileName());
    const auto answer = QMessageBox::warning(this, tr("Delete"), tr("Permanently delete %1?\n\nText files can be restored from Local History.").arg(what),
                                             QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
        return;
    QString err;
    if (!FileManager::removePath(path, &err)) {
        showError(tr("Unable to delete"), tr("Path:\n%1\n\nReason:\n%2").arg(FileManager::displayPath(path), err));
        return;
    }
    emit pathDeleted(path);
}

void ProjectExplorer::renameSelected()
{
    const QStringList sel = view()->selectedPaths();
    if (sel.size() == 1 && sel.first() != m_root)
        renamePath(sel.first());
}

void ProjectExplorer::deletePaths(const QStringList &all)
{
    QStringList paths; // children of a selected folder go with it
    for (const QString &p : all) {
        bool nested = false;
        for (const QString &q : all)
            nested = nested || (q != p && p.startsWith(q + QLatin1Char('/')));
        if (!nested)
            paths << p;
    }
    const auto answer = QMessageBox::warning(this, tr("Delete"), tr("Permanently delete these %1 items and everything in them?\n\nText files can be restored from Local History.").arg(paths.size()),
                                             QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
        return;
    for (const QString &path : paths) {
        QString err;
        if (!FileManager::removePath(path, &err)) {
            showError(tr("Unable to delete"), tr("Path:\n%1\n\nReason:\n%2").arg(FileManager::displayPath(path), err));
            return;
        }
        emit pathDeleted(path);
    }
}

void ProjectExplorer::showContextMenu(const QPoint &pos)
{
    if (m_root.isEmpty())
        return;
    ExplorerTree *tree = view();
    QModelIndex idx = tree->indexAt(pos);
    const QString path = idx.isValid() ? pathFor(idx) : m_root;
    if (idx.isValid())
        tree->setCurrentIndex(idx);
    if (path.isEmpty()) { // a row of the Android view that only groups others (manifests, Gradle Scripts …)
        QMenu menu(this);
        const bool expanded = tree->isExpanded(idx);
        menu.addAction(expanded ? tr("Collapse") : tr("Open"), this, [tree, idx, expanded] { tree->setExpanded(idx, !expanded); });
        menu.exec(tree->viewport()->mapToGlobal(pos));
        return;
    }
    const QFileInfo fi(path);
    const bool isRoot = path == m_root;
    const bool isDir = fi.isDir();
    const QString dir = isDir ? path : fi.absolutePath();

    QMenu menu(this);
    if (isRoot) {
        menu.addAction(tr("New File"), this, [this, dir] { createFileIn(dir); });
        menu.addAction(tr("New Folder"), this, [this, dir] { createFolderIn(dir); });
        if (m_newMenuHook)
            m_newMenuHook(&menu, dir);
        menu.addSeparator();
        addClipboardActions(&menu, path, dir);
        menu.addSeparator();
        addGitActions(&menu, path);
        menu.addAction(tr("Local History…"), this, [this, path] { emit localHistoryRequested(path); });
        menu.addAction(tr("Refresh"), this, &ProjectExplorer::refresh);
        menu.addAction(tr("Open in File Manager"), this, [path] { FileManager::revealInFileManager(path); });
        menu.addSeparator();
        menu.addAction(tr("Close Project"), this, &ProjectExplorer::closeProjectRequested);
    } else {
        if (isDir) {
            const bool expanded = tree->isExpanded(idx);
            menu.addAction(expanded ? tr("Collapse") : tr("Open"), this, [tree, idx, expanded] { tree->setExpanded(idx, !expanded); });
            menu.addAction(tr("New File"), this, [this, dir] { createFileIn(dir); });
            menu.addAction(tr("New Folder"), this, [this, dir] { createFolderIn(dir); });
            if (m_newMenuHook)
                m_newMenuHook(&menu, dir);
        } else {
            menu.addAction(tr("Open"), this, [this, path] { emit fileActivated(path); });
            menu.addAction(tr("Open in New Tab"), this, [this, path] { emit fileActivated(path); });
            menu.addAction(tr("New File"), this, [this, dir] { createFileIn(dir); });
            if (m_newMenuHook)
                m_newMenuHook(&menu, dir);
            if (Platform::hasExecBit() && FileManager::isScript(path)) // chmod +x: Unix only
                addScriptActions(&menu, path);
        }
        menu.addSeparator();
        addClipboardActions(&menu, path, dir);
        menu.addSeparator();
        addGitActions(&menu, path);
        menu.addAction(Icons::tinted(QStringLiteral(":/new-icons/pencil.svg"), Theme::byName(SettingsManager::instance().theme()).editorFg), tr("Rename"), this, [this, path] { renamePath(path); })->setShortcut(QKeySequence(Qt::Key_F2));
        menu.addAction(Icons::tinted(QStringLiteral(":/new-icons/trash-2.svg"), Theme::byName(SettingsManager::instance().theme()).editorFg), tr("Delete"), this, [this, path] { deletePath(path); })->setShortcut(QKeySequence(Qt::Key_Delete));
        menu.addSeparator();
        menu.addAction(tr("Local History…"), this, [this, path] { emit localHistoryRequested(path); });
        menu.addAction(tr("Reveal in File Manager"), this, [path] { FileManager::revealInFileManager(path); });
    }
    menu.exec(tree->viewport()->mapToGlobal(pos));
}

// A script either offers chmod +x or says, in green, that it already has it.
void ProjectExplorer::addScriptActions(QMenu *menu, const QString &path)
{
    menu->addSeparator();
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    if (!QFileInfo(path).isExecutable()) {
        menu->addAction(Icons::tinted(QStringLiteral(":/new-icons/file-terminal.svg"), t.editorFg), tr("Make Executable"), this, [this, path] {
            QString error;
            if (!FileManager::makeExecutable(path, &error))
                QMessageBox::warning(this, tr("Make Executable"), tr("Could not make %1 executable:\n%2").arg(QFileInfo(path).fileName(), error));
        });
        return;
    }
    // A plain row, not an action: it states a fact and does nothing when clicked.
    auto *row = new QWidget(menu);
    auto *lay = new QHBoxLayout(row);
    const SettingsManager &s = SettingsManager::instance();
    lay->setContentsMargins(s.scaled(12), s.scaled(6), s.scaled(26), s.scaled(6));
    lay->setSpacing(s.scaled(8));
    auto *icon = new QLabel(row);
    const int px = s.scaled(16);
    icon->setPixmap(Icons::tinted(QStringLiteral(":/new-icons/check.svg"), t.success).pixmap(px, px));
    auto *text = new QLabel(tr("Executable"), row);
    text->setStyleSheet(QStringLiteral("color: %1;").arg(t.success.name()));
    lay->addWidget(icon);
    lay->addWidget(text, 1);
    row->setToolTip(tr("This file has execute permission"));
    auto *wa = new QWidgetAction(menu);
    wa->setDefaultWidget(row);
    menu->addAction(wa);
}

// Copy / Paste and the three ways to copy a path.
void ProjectExplorer::addClipboardActions(QMenu *menu, const QString &path, const QString &dir)
{
    const QColor fg = Theme::byName(SettingsManager::instance().theme()).editorFg;
    const QIcon copyIcon = Icons::tinted(QStringLiteral(":/new-icons/copy.svg"), fg);
    const bool isRoot = path == m_root;
    if (!isRoot) {
        QStringList sel = view()->selectedPaths();
        if (!sel.contains(path))
            sel = {path};
        menu->addAction(copyIcon, tr("Copy"), this, [this, sel] { copyToClipboard(sel); });
    }
    QAction *paste = menu->addAction(tr("Paste"), this, [this, dir] { pasteInto(dir); });
    paste->setEnabled(clipboardHasContent());
    menu->addSeparator();
    menu->addAction(copyIcon, tr("Copy Path"), this, [path] { QApplication::clipboard()->setText(QDir::toNativeSeparators(path)); });
    const QString rel = QDir(m_root).relativeFilePath(path);
    menu->addAction(tr("Copy Relative Path"), this, [rel] { QApplication::clipboard()->setText(rel); });
    menu->addAction(tr("Copy Name"), this, [path] { QApplication::clipboard()->setText(QFileInfo(path).fileName()); });
}

// Stage/unstage/discard/compare entries for the clicked file or folder.
void ProjectExplorer::addGitActions(QMenu *menu, const QString &path)
{
    if (!m_git || !m_git->isRepo() || m_git->relativePath(path).isEmpty())
        return;

    // Everything below a folder that has git changes, or just the file itself.
    QStringList staged, unstaged;
    const QString prefix = path + QLatin1Char('/');
    for (const GitFileChange &c : m_git->changes()) {
        if (c.path != path && !c.path.startsWith(prefix))
            continue;
        if (c.isStaged())
            staged << c.path;
        if (c.isUnstaged() || c.untracked)
            unstaged << c.path;
    }
    const GitFileChange *own = m_git->changeFor(path);
    const bool isFile = QFileInfo(path).isFile();

    QMenu *git = menu->addMenu(tr("Git"));
    QAction *stage = git->addAction(tr("Stage Changes"), this, [this, unstaged] { emit gitStageRequested(unstaged); });
    stage->setEnabled(!unstaged.isEmpty());
    QAction *unstage = git->addAction(tr("Unstage Changes"), this, [this, staged] { emit gitUnstageRequested(staged); });
    unstage->setEnabled(!staged.isEmpty());
    QAction *discard = git->addAction(tr("Discard Changes…"), this, [this, unstaged] { emit gitDiscardRequested(unstaged); });
    discard->setEnabled(!unstaged.isEmpty());
    if (isFile) {
        git->addSeparator();
        QAction *changes = git->addAction(tr("Open Changes"), this, [this, path, own] {
            emit gitDiffRequested(path, own && own->isStaged() && !own->isUnstaged() ? GitDiffMode::Staged : GitDiffMode::Unstaged);
        });
        changes->setEnabled(own != nullptr);
    }
    git->addSeparator();
    QAction *ignore = git->addAction(tr("Add to .gitignore"), this, [this, path] { emit gitIgnoreRequested(path); });
    ignore->setEnabled(!m_git->isIgnored(path) && (!own || own->untracked) && path != m_git->root());
    menu->addSeparator();
}

// --- notices ---------------------------------------------------------------------

void ProjectExplorer::notifyMoved(const QString &from, const QString &to)
{
    emit pathRenamed(from, to);
}

void ProjectExplorer::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    layoutNotice();
}

void ProjectExplorer::layoutNotice()
{
    if (!m_notice || !m_notice->isVisible())
        return;
    const int w = qMax(160, width() - 16);
    m_notice->setFixedWidth(w);
    m_notice->layout()->activate();
    m_notice->setFixedHeight(m_notice->layout()->totalHeightForWidth(w));
    m_notice->move(8, height() - m_notice->height() - 8);
    m_notice->raise();
}

void ProjectExplorer::hideNotice()
{
    if (m_noticeTimer)
        m_noticeTimer->stop();
    if (m_notice)
        m_notice->hide();
    m_currentNotice = {};
}

void ProjectExplorer::showNotice(const Notice &n)
{
    if (!m_notice) {
        m_notice = new QFrame(this);
        m_notice->setObjectName(QStringLiteral("explorerNotice"));
        auto *grid = new QGridLayout(m_notice);
        grid->setContentsMargins(12, 9, 8, 9);
        grid->setHorizontalSpacing(6);
        grid->setVerticalSpacing(8);
        m_noticeText = new QLabel(m_notice);
        m_noticeText->setWordWrap(true);
        m_noticeText->setTextFormat(Qt::PlainText);
        m_noticeText->setTextInteractionFlags(Qt::NoTextInteraction);
        grid->addWidget(m_noticeText, 0, 0, 1, 3);
        m_noticeClose = new QToolButton(m_notice);
        m_noticeClose->setObjectName(QStringLiteral("noticeSecondary"));
        Icons::bind(m_noticeClose, QStringLiteral(":/new-icons/x.svg"));
        m_noticeClose->setToolTip(tr("Dismiss"));
        grid->addWidget(m_noticeClose, 0, 3, Qt::AlignTop);
        m_noticeAction = new QToolButton(m_notice);
        m_noticeAction->setObjectName(QStringLiteral("noticeAction"));
        grid->addWidget(m_noticeAction, 1, 0);
        m_noticeDetails = new QToolButton(m_notice);
        m_noticeDetails->setObjectName(QStringLiteral("noticeSecondary"));
        m_noticeDetails->setText(tr("Details"));
        m_noticeDetails->setPopupMode(QToolButton::InstantPopup);
        grid->addWidget(m_noticeDetails, 1, 1);
        grid->setColumnStretch(2, 1);
        m_noticeTimer = new QTimer(this);
        m_noticeTimer->setSingleShot(true);
        connect(m_noticeTimer, &QTimer::timeout, this, &ProjectExplorer::hideNotice);
        connect(m_noticeClose, &QToolButton::clicked, this, &ProjectExplorer::hideNotice);
        connect(m_noticeAction, &QToolButton::clicked, this, [this] {
            const auto action = m_currentNotice.action;
            hideNotice();
            if (action)
                action();
        });
    }
    m_currentNotice = n;
    m_notice->setProperty("error", n.error);
    m_notice->style()->unpolish(m_notice);
    m_notice->style()->polish(m_notice);
    m_noticeText->setText(n.text);
    m_noticeAction->setText(n.actionLabel);
    m_noticeAction->setVisible(!n.actionLabel.isEmpty() && n.action);
    QMenu *old = m_noticeDetails->menu();
    m_noticeDetails->setMenu(nullptr);
    delete old;
    if (!n.details.isEmpty()) {
        auto *menu = new QMenu(m_noticeDetails);
        for (const auto &d : n.details) {
            if (d.first.isEmpty()) {
                menu->addSeparator();
                continue;
            }
            QAction *a = menu->addAction(d.first);
            if (d.second)
                connect(a, &QAction::triggered, this, d.second);
            else
                a->setEnabled(false);
        }
        m_noticeDetails->setMenu(menu);
    }
    m_noticeDetails->setVisible(!n.details.isEmpty());
    m_notice->show();
    layoutNotice();
    if (n.timeoutMs > 0)
        m_noticeTimer->start(n.timeoutMs);
    else
        m_noticeTimer->stop();
}

void ProjectExplorer::revealPaths(const QStringList &paths)
{
    m_revealPaths = paths;
    m_revealTries = 0;
    if (!m_revealTimer) {
        m_revealTimer = new QTimer(this);
        m_revealTimer->setInterval(90);
        connect(m_revealTimer, &QTimer::timeout, this, [this] {
            ++m_revealTries;
            QModelIndexList found;
            ExplorerTree *tree = view();
            for (const QString &p : std::as_const(m_revealPaths)) {
                if (m_androidView && m_android) { // the model lists every row: open the ones above it
                    const QModelIndex idx = m_android->indexOfPath(p);
                    for (QModelIndex i = idx.parent(); i.isValid(); i = i.parent())
                        tree->expand(i);
                    if (idx.isValid())
                        found << idx;
                    continue;
                }
                // open the folders above it so the model lists the new entry
                QStringList chain;
                for (QString d = QFileInfo(p).absolutePath(); d.startsWith(m_root); d = QFileInfo(d).absolutePath()) {
                    chain.prepend(d);
                    if (d == m_root)
                        break;
                }
                for (const QString &d : std::as_const(chain)) {
                    const QModelIndex di = m_proxy->mapFromSource(m_fsModel->index(d));
                    if (di.isValid())
                        m_tree->expand(di);
                }
                const QModelIndex idx = m_proxy->mapFromSource(m_fsModel->index(p));
                if (idx.isValid())
                    found << idx;
            }
            if (found.size() == m_revealPaths.size() || m_revealTries >= 25) {
                m_revealTimer->stop();
                if (found.isEmpty())
                    return;
                tree->clearSelection();
                for (const QModelIndex &i : std::as_const(found))
                    tree->selectionModel()->select(i, QItemSelectionModel::Select | QItemSelectionModel::Rows);
                tree->setCurrentIndex(found.first());
                tree->scrollTo(found.first(), QAbstractItemView::EnsureVisible);
            }
        });
    }
    m_revealTimer->start();
}
