#pragma once

#include "git/GitTypes.h"

#include <QWidget>
#include <functional>

class QFileSystemModel;
class QMenu;
class QLabel;
class QTreeView;
class ExplorerTree;
class QFrame;
class QTimer;
class QToolButton;
class ProjectModel;
class GitRepository;
class AndroidProject;
class AndroidTreeModel;

class ProjectExplorer : public QWidget
{
    Q_OBJECT
public:
    explicit ProjectExplorer(QWidget *parent = nullptr);

    void setProjectRoot(const QString &root); // empty => no project
    void setGitRepository(GitRepository *repo); // enables status colours/badges and Git context actions
    void setShowHidden(bool on); // dot files/folders (except .env*)
    QString projectRoot() const { return m_root; }
    // An Android build (valid project) offers the Android view (AndroidTreeModel) beside the folders, picked with
    // viewButton(); an invalid one goes back to the folders.
    void setAndroidProject(const AndroidProject &project);
    QToolButton *viewButton() const { return m_viewButton; } // "Android ⌄" / "Project ⌄", for the section header
    bool androidViewShown() const { return m_androidView; }

    // Directory that "New File"/"New Folder" should target by default.
    QString currentDirectory() const;

    void refresh();
    // A small bar over the bottom of the tree: what just happened, with an optional action (Undo) and a list of details.
    struct Notice {
        QString text;
        bool error = false;
        QString actionLabel;
        std::function<void()> action;
        QList<QPair<QString, std::function<void()>>> details; // menu entries ("" text = separator)
        int timeoutMs = 14000;                                 // 0 = stays until dismissed
    };
    void showNotice(const Notice &notice);
    void hideNotice();
    void notifyMoved(const QString &from, const QString &to); // after the files were moved on disk
    void revealPaths(const QStringList &paths);               // select and scroll to them as soon as the model knows them
    void createFileIn(const QString &dir);
    // Lets other modules add entries to the "New" part of the context menu (folder it was opened on).
    using NewMenuHook = std::function<void(QMenu *menu, const QString &dir)>;
    void setNewMenuHook(NewMenuHook hook) { m_newMenuHook = std::move(hook); }
    void createFolderIn(const QString &dir);
    void copyToClipboard(const QStringList &paths); // as files, so they paste here and in file managers
    void pasteInto(const QString &dir);             // files or an image from the clipboard
    void copyInto(const QStringList &sources, const QString &dir); // dropped or pasted files

signals:
    void moveRequested(const QStringList &sources, const QString &targetDir); // dropped on a folder
    // Rename chosen in the dialog (not done yet): whoever handles it renames on disk and may update references. Without a
    // handler the explorer renames the file itself.
    void renameRequested(const QString &from, const QString &to);
    void fileActivated(const QString &path);
    void fileCreated(const QString &path);
    void pathRenamed(const QString &oldPath, const QString &newPath);
    void pathDeleted(const QString &path);
    void closeProjectRequested();
    void contentsChanged(); // the file system model saw files appear/disappear/change
    // Git context-menu actions
    void gitStageRequested(const QStringList &paths);
    void gitUnstageRequested(const QStringList &paths);
    void gitDiscardRequested(const QStringList &paths);
    void gitDiffRequested(const QString &path, GitDiffMode mode);
    void gitIgnoreRequested(const QString &path);
    void localHistoryRequested(const QString &path); // a file or a folder

protected:
    void resizeEvent(QResizeEvent *e) override;
public:
    void renameSelected();


private:
    ExplorerTree *view() const; // the tree shown: the folders or the Android view
    void setupTree(ExplorerTree *tree);
    void showAndroidView(bool on);
    void updateViewButton();
    void expandPath(const QString &dir);
    QModelIndex indexForPath(const QString &path) const; // in the shown tree
    void saveAndroidState();
    void restoreAndroidState();
    void onDoubleClicked(const QModelIndex &proxyIndex);
    void showContextMenu(const QPoint &pos);
    QString pathFor(const QModelIndex &proxyIndex) const;
    void renamePath(const QString &path);
    void deletePath(const QString &path);
    void deletePaths(const QStringList &paths);
    void addScriptActions(QMenu *menu, const QString &path);
    void addClipboardActions(QMenu *menu, const QString &path, const QString &dir);
    bool clipboardHasContent() const;
    void showError(const QString &title, const QString &text);
    void addGitActions(QMenu *menu, const QString &path);

    NewMenuHook m_newMenuHook;
    QString m_root;
    QLabel *m_title;
    QLabel *m_placeholder;
    ExplorerTree *m_tree;
    QFileSystemModel *m_fsModel;
    ProjectModel *m_proxy;
    GitRepository *m_git = nullptr;

    AndroidTreeModel *m_android = nullptr;
    ExplorerTree *m_androidTree = nullptr;
    QToolButton *m_viewButton = nullptr;
    bool m_androidView = false;
    bool m_androidFresh = true; // the next reset opens the default rows instead of the saved ones
    QString m_androidKey;       // the build the model shows (root + modules), to skip identical updates
    QString m_androidRoot;      // its root ("" = none): it may come before setProjectRoot
    QStringList m_androidExpanded, m_androidExpandedPaths; // paths: rows whose label changed (Compact Middle Packages)
    QString m_androidCurrent;
    int m_androidScroll = 0;

    void layoutNotice();
    QFrame *m_notice = nullptr;
    QLabel *m_noticeText = nullptr;
    QToolButton *m_noticeAction = nullptr;
    QToolButton *m_noticeDetails = nullptr;
    QToolButton *m_noticeClose = nullptr;
    QTimer *m_noticeTimer = nullptr;
    Notice m_currentNotice;
    QStringList m_revealPaths;
    QTimer *m_revealTimer = nullptr;
    int m_revealTries = 0;
};
