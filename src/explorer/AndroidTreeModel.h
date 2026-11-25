#pragma once

#include "android/AndroidProject.h"

#include <QAbstractItemModel>
#include <QHash>
#include <memory>
#include <vector>

class QFileSystemWatcher;
class QTimer;

// The Explorer's Android view of a Gradle build, arranged as Android Studio's "Android" view instead of by folder:
//
//   app                                 a module (Android or plain Gradle)
//     manifests                         every source set's AndroidManifest.xml (other sets with "(debug)")
//     kotlin+java                       src/<set>/java and src/<set>/kotlin merged into packages, middle packages folded
//       com.example.app                 ("com.example.app"); the test sets' packages after them, "(androidTest)" / "(test)"
//     res                               src/<set>/res by type: values-de/strings.xml and values/strings.xml under one
//       values                          "strings.xml (2)" row, qualifiers and other source sets as a grey suffix
//     assets, keepRules, …              the main source set's other folders as they are
//   Gradle Scripts                      build files, settings, properties, wrapper, catalogs, local.properties, ProGuard
//                                       rules, each with what it is ("(Module :app)")
//
// Every file and folder row carries its real path (ProjectModel::PathRole), so the explorer's menu, drag and drop,
// rename and git colours work on it as in the folder view. Grouping rows (manifests, kotlin+java, Gradle Scripts, a
// resource with several qualifiers) have no path. The model watches the folders it shows and rebuilds itself (a model
// reset, only when something it shows changed); views keep their expanded rows through keyOf / indexOfKey.
class AndroidTreeModel : public QAbstractItemModel
{
    Q_OBJECT
public:
    enum Roles { KeyRole = Qt::UserRole + 10 };

    explicit AndroidTreeModel(QObject *parent = nullptr);
    ~AndroidTreeModel() override;

    void setProject(const AndroidProject &project); // an invalid project empties the model
    void setCompactPackages(bool on);
    bool compactPackages() const { return m_compact; }
    void setShowHidden(bool on);
    void rebuild(); // reads the folders again now

    QString keyOf(const QModelIndex &index) const; // stable across rebuilds
    QModelIndex indexOfKey(const QString &key) const;
    QModelIndex indexOfPath(const QString &path) const; // the row of a file or folder; invalid when it is not shown
    // The rows a first look should open: modules, kotlin+java and the app's top packages.
    QModelIndexList initiallyExpanded() const;

    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex &child) const override;
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;

    enum class Kind { Root, Module, Group, Package, Folder, File, ResType, ResGroup };
    struct Node {
        Kind kind = Kind::Folder;
        QString label, suffix, path, key;
        QStringList more; // other folders the row stands for (a package in java/ and kotlin/, folded middle packages)
        int row = 0;
        bool app = false; // an application module
        bool open = false; // opened on a first look
        Node *parent = nullptr;
        std::vector<std::unique_ptr<Node>> children;
        Node *add(Kind k, const QString &label, const QString &path = QString(), const QString &suffix = QString());
    };

private:
    std::unique_ptr<Node> build(QStringList *watched) const;
    void addModule(Node *root, const QString &label, const QString &dir, const AndroidProject::Module *android, QStringList *watched) const;
    void addSources(Node *module, const QString &dir, QStringList *watched) const;
    void addRes(Node *module, const QString &dir, QStringList *watched) const;
    void addPlainFolder(Node *parent, const QString &dir, QStringList *watched, int depth = 0) const;
    void addScripts(Node *root) const;
    static QString signature(const Node *n);
    void index(Node *n);
    QModelIndex indexOf(const Node *n) const;

    AndroidProject m_project;
    bool m_compact = true;
    bool m_showHidden = true;
    std::unique_ptr<Node> m_root;
    QString m_signature;
    QHash<QString, Node *> m_byKey, m_byPath;
    QFileSystemWatcher *m_watcher;
    QTimer *m_debounce;
};
