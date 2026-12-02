#include "explorer/AndroidTreeModel.h"

#include "explorer/FileIcons.h"
#include "filesystem/WatchGuard.h"
#include "platform/Platform.h"
#include "project/ProjectModel.h"

#include <QCollator>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QSet>
#include <QTimer>

#include <functional>
#include <map>

namespace {

QStringList naturalSorted(QStringList names)
{
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(names.begin(), names.end(), [&collator](const QString &a, const QString &b) { return collator.compare(a, b) < 0; });
    return names;
}

QStringList entries(const QString &dir, QDir::Filters filter, bool hidden)
{
    QStringList out;
    for (const QString &name : QDir(dir).entryList(filter | QDir::NoDotAndDotDot | QDir::Hidden))
        if (hidden || !name.startsWith(QLatin1Char('.')))
            out << name;
    return naturalSorted(out);
}

QString buildFileIn(const QString &dir)
{
    for (const char *name : {"build.gradle.kts", "build.gradle"}) {
        const QString f = dir + QLatin1Char('/') + QLatin1String(name);
        if (QFileInfo(f).isFile())
            return f;
    }
    return {};
}

// main first, then the build types and flavors, then the test sets, each alphabetical.
QStringList sourceSets(const QString &moduleDir, bool hidden)
{
    QStringList sets = entries(moduleDir + QStringLiteral("/src"), QDir::Dirs, hidden);
    auto rank = [](const QString &s) {
        if (s == QLatin1String("main"))
            return 0;
        if (s.startsWith(QLatin1String("androidTest")) || s.startsWith(QLatin1String("test")))
            return 2;
        return 1;
    };
    std::stable_sort(sets.begin(), sets.end(), [&rank](const QString &a, const QString &b) { return rank(a) < rank(b); });
    return sets;
}

// Which part of kotlin+java a source set's packages go to: "" (the app's code), "androidTest", "test", "testFixtures".
QString testCategory(const QString &set)
{
    if (set.startsWith(QLatin1String("androidTest")))
        return QStringLiteral("androidTest");
    if (set.startsWith(QLatin1String("testFixtures")))
        return QStringLiteral("testFixtures");
    if (set.startsWith(QLatin1String("test")))
        return QStringLiteral("test");
    return {};
}

bool isCategorySet(const QString &set)
{
    return set == QLatin1String("main") || set == QLatin1String("test") || set == QLatin1String("androidTest") || set == QLatin1String("testFixtures");
}

// The packages of one kotlin+java part, merged over its source roots.
struct Pkg {
    QStringList dirs;
    struct File {
        QString name, path, set;
    };
    QList<File> files;
    std::map<QString, std::unique_ptr<Pkg>> sub;
    Pkg *child(const QString &name)
    {
        auto &p = sub[name];
        if (!p)
            p = std::make_unique<Pkg>();
        return p.get();
    }
};

void walk(const QString &dir, Pkg *pkg, const QString &set, bool hidden, QStringList *watched, int depth)
{
    if (depth > 30)
        return;
    watched->append(dir);
    for (const QString &d : entries(dir, QDir::Dirs, hidden)) {
        Pkg *c = pkg->child(d);
        c->dirs << dir + QLatin1Char('/') + d;
        walk(dir + QLatin1Char('/') + d, c, set, hidden, watched, depth + 1);
    }
    for (const QString &f : entries(dir, QDir::Files, hidden))
        pkg->files.append({f, dir + QLatin1Char('/') + f, set});
}

} // namespace

AndroidTreeModel::Node *AndroidTreeModel::Node::add(Kind k, const QString &label, const QString &path, const QString &suffix)
{
    auto n = std::make_unique<Node>();
    n->kind = k;
    n->label = label;
    n->path = path;
    n->suffix = suffix;
    n->parent = this;
    n->row = int(children.size());
    n->key = key + QLatin1Char('/') + QString::number(int(k)) + label + QLatin1Char('|') + suffix;
    children.push_back(std::move(n));
    return children.back().get();
}

AndroidTreeModel::AndroidTreeModel(QObject *parent)
    : QAbstractItemModel(parent)
    , m_root(std::make_unique<Node>())
    , m_watcher(new QFileSystemWatcher(this))
    , m_debounce(new QTimer(this))
{
    m_root->kind = Kind::Root;
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(250);
    connect(m_debounce, &QTimer::timeout, this, &AndroidTreeModel::rebuild);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, m_debounce, qOverload<>(&QTimer::start));
    WatchGuard::registerWatcher(m_watcher, [this] { m_debounce->start(); });
}

AndroidTreeModel::~AndroidTreeModel() = default;

void AndroidTreeModel::setProject(const AndroidProject &project)
{
    m_project = project;
    rebuild();
}

void AndroidTreeModel::setCompactPackages(bool on)
{
    if (m_compact == on)
        return;
    m_compact = on;
    rebuild();
}

void AndroidTreeModel::setShowHidden(bool on)
{
    if (m_showHidden == on)
        return;
    m_showHidden = on;
    rebuild();
}

void AndroidTreeModel::rebuild()
{
    m_debounce->stop();
    QStringList watched;
    std::unique_ptr<Node> fresh = build(&watched);
    // Watch exactly the folders shown (adding and removing the difference keeps inotify's work small).
    const QSet<QString> want(watched.cbegin(), watched.cend());
    const QStringList have = m_watcher->directories();
    QStringList drop, add;
    for (const QString &d : have)
        if (!want.contains(d))
            drop << d;
    for (const QString &d : want)
        if (!have.contains(d) && QFileInfo(d).isDir())
            add << d;
    if (!drop.isEmpty())
        m_watcher->removePaths(drop);
    if (!add.isEmpty())
        m_watcher->addPaths(add);

    const QString sig = signature(fresh.get());
    if (sig == m_signature)
        return;
    beginResetModel();
    m_root = std::move(fresh);
    m_signature = sig;
    m_byKey.clear();
    m_byPath.clear();
    index(m_root.get());
    endResetModel();
}

void AndroidTreeModel::index(Node *n)
{
    if (!n->key.isEmpty())
        m_byKey.insert(n->key, n);
    if (!n->path.isEmpty() && !m_byPath.contains(Platform::pathKey(n->path)))
        m_byPath.insert(Platform::pathKey(n->path), n);
    for (const QString &p : std::as_const(n->more))
        if (!m_byPath.contains(Platform::pathKey(p)))
            m_byPath.insert(Platform::pathKey(p), n);
    for (const auto &c : n->children)
        index(c.get());
}

QString AndroidTreeModel::signature(const Node *n)
{
    QString s = QString::number(int(n->kind)) + n->label + QLatin1Char('|') + n->suffix + QLatin1Char('|') + n->path + QLatin1Char('{');
    for (const auto &c : n->children)
        s += signature(c.get());
    return s + QLatin1Char('}');
}

std::unique_ptr<AndroidTreeModel::Node> AndroidTreeModel::build(QStringList *watched) const
{
    auto root = std::make_unique<Node>();
    root->kind = Kind::Root;
    if (!m_project.isValid())
        return root;
    const QString projectRoot = m_project.root();
    watched->append(projectRoot);
    watched->append(projectRoot + QStringLiteral("/gradle"));

    struct Entry {
        QString path, dir;
        const AndroidProject::Module *android = nullptr;
    };
    QList<Entry> modules;
    for (const AndroidProject::Module &m : m_project.modules())
        modules.append({m.path, m.dir, &m});
    for (const AndroidProject::GradleModule &m : m_project.otherModules())
        modules.append({m.path, m.dir, nullptr});
    // The root project first (a one-module build), then by Gradle path.
    std::sort(modules.begin(), modules.end(), [](const Entry &a, const Entry &b) {
        if ((a.path == QLatin1String(":")) != (b.path == QLatin1String(":")))
            return a.path == QLatin1String(":");
        return a.path < b.path;
    });
    for (const Entry &e : std::as_const(modules)) {
        const QString label = e.path == QLatin1String(":") ? QFileInfo(projectRoot).fileName() : e.path.mid(1);
        addModule(root.get(), label, e.dir, e.android, watched);
    }
    addScripts(root.get());
    return root;
}

void AndroidTreeModel::addModule(Node *root, const QString &label, const QString &dir, const AndroidProject::Module *android, QStringList *watched) const
{
    Node *module = root->add(Kind::Module, label, dir);
    module->app = android && android->isApp();
    module->open = module->app;
    watched->append(dir);
    watched->append(dir + QStringLiteral("/src"));
    const QStringList sets = sourceSets(dir, m_showHidden);
    for (const QString &set : sets)
        watched->append(dir + QStringLiteral("/src/") + set);

    if (android) {
        Node *manifests = nullptr;
        QSet<QString> seen;
        auto addManifest = [&](const QString &file, const QString &set) {
            if (!QFileInfo(file).isFile() || seen.contains(Platform::pathKey(file)))
                return;
            seen.insert(Platform::pathKey(file));
            if (!manifests)
                manifests = module->add(Kind::Group, QStringLiteral("manifests"));
            manifests->add(Kind::File, QFileInfo(file).fileName(), file, set == QLatin1String("main") ? QString() : QStringLiteral("(%1)").arg(set));
        };
        if (!android->manifest.file.isEmpty())
            addManifest(android->manifest.file, QStringLiteral("main"));
        for (const QString &set : sets)
            addManifest(dir + QStringLiteral("/src/") + set + QStringLiteral("/AndroidManifest.xml"), set);
    }
    addSources(module, dir, watched);
    if (android)
        addRes(module, dir, watched);

    // The main source set's other folders and files (assets, keepRules, aidl, cpp, resources …) as they are.
    const QString main = dir + QStringLiteral("/src/main");
    static const QSet<QString> shown = {QStringLiteral("java"), QStringLiteral("kotlin"), QStringLiteral("res"), QStringLiteral("AndroidManifest.xml")};
    for (const QString &d : entries(main, QDir::Dirs, m_showHidden))
        if (!shown.contains(d) || (!android && d == QLatin1String("res")))
            addPlainFolder(module, main + QLatin1Char('/') + d, watched);
    for (const QString &f : entries(main, QDir::Files, m_showHidden))
        if (!shown.contains(f) || !android)
            module->add(Kind::File, f, main + QLatin1Char('/') + f);
}

void AndroidTreeModel::addSources(Node *module, const QString &dir, QStringList *watched) const
{
    // One merged package tree per part: the app's code, then androidTest, test and testFixtures.
    const QStringList parts = {QString(), QStringLiteral("androidTest"), QStringLiteral("test"), QStringLiteral("testFixtures")};
    std::map<QString, Pkg> trees;
    bool kotlin = false;
    for (const QString &set : sourceSets(dir, m_showHidden)) {
        for (const char *lang : {"java", "kotlin"}) {
            const QString src = dir + QStringLiteral("/src/") + set + QLatin1Char('/') + QLatin1String(lang);
            if (!QFileInfo(src).isDir())
                continue;
            kotlin = kotlin || qstrcmp(lang, "kotlin") == 0;
            Pkg &top = trees[testCategory(set)];
            top.dirs << src;
            walk(src, &top, set, m_showHidden, watched, 0);
        }
    }
    bool any = false;
    for (const auto &t : trees)
        any = any || !t.second.files.isEmpty() || !t.second.sub.empty();
    if (!any)
        return;
    std::function<bool(const Pkg *)> hasKt = [&](const Pkg *p) {
        for (const Pkg::File &f : p->files)
            if (f.name.endsWith(QLatin1String(".kt")))
                return true;
        for (const auto &s : p->sub)
            if (hasKt(s.second.get()))
                return true;
        return false;
    };
    for (const auto &t : trees)
        kotlin = kotlin || hasKt(&t.second);
    Node *group = module->add(Kind::Group, kotlin ? QStringLiteral("kotlin+java") : QStringLiteral("java"));
    group->open = module->app;

    auto fileSuffix = [](const QString &set) { return isCategorySet(set) ? QString() : QStringLiteral("(%1)").arg(set); };
    auto partSuffix = [](const QString &part) { return part.isEmpty() ? QString() : QStringLiteral("(%1)").arg(part); };
    std::function<void(Node *, const Pkg *, const QString &, bool)> put = [&](Node *parent, const Pkg *pkg, const QString &topSuffix, bool top) {
        for (const auto &s : pkg->sub) {
            QString name = s.first;
            const Pkg *p = s.second.get();
            QStringList more = p->dirs;
            while (m_compact && p->files.isEmpty() && p->sub.size() == 1) {
                name += QLatin1Char('.') + p->sub.begin()->first;
                p = p->sub.begin()->second.get();
                more << p->dirs;
            }
            Node *n = parent->add(Kind::Package, name, p->dirs.value(0), top ? topSuffix : QString());
            n->more = more;
            n->open = top && topSuffix.isEmpty() && parent->open;
            put(n, p, QString(), false);
        }
        QStringList names;
        for (const Pkg::File &f : pkg->files)
            names << f.name;
        names = naturalSorted(names);
        names.removeDuplicates();
        for (const QString &name : std::as_const(names))
            for (const Pkg::File &f : pkg->files)
                if (f.name == name)
                    parent->add(Kind::File, f.name, f.path, top && !topSuffix.isEmpty() ? topSuffix : fileSuffix(f.set));
    };
    for (const QString &part : parts) {
        auto it = trees.find(part);
        if (it != trees.end())
            put(group, &it->second, partSuffix(part), true);
    }
}

void AndroidTreeModel::addRes(Node *module, const QString &dir, QStringList *watched) const
{
    struct Item {
        QString set, qualifier, path;
    };
    std::map<QString, std::map<QString, QList<Item>>> byType; // type → file name → its copies
    QHash<QString, QString> typeDir;
    QString resDir;
    for (const QString &set : sourceSets(dir, m_showHidden)) {
        const QString res = dir + QStringLiteral("/src/") + set + QStringLiteral("/res");
        if (!QFileInfo(res).isDir())
            continue;
        watched->append(res);
        if (resDir.isEmpty() || set == QLatin1String("main"))
            resDir = res;
        for (const QString &folder : entries(res, QDir::Dirs, m_showHidden)) {
            const QString type = folder.section(QLatin1Char('-'), 0, 0);
            const QString qualifier = folder.mid(type.size() + 1);
            const QString path = res + QLatin1Char('/') + folder;
            watched->append(path);
            auto &files = byType[type];
            if (!typeDir.contains(type) || (set == QLatin1String("main") && qualifier.isEmpty()))
                typeDir.insert(type, path);
            for (const QString &f : entries(path, QDir::Files, m_showHidden))
                files[f].append({set, qualifier, path + QLatin1Char('/') + f});
        }
    }
    if (resDir.isEmpty())
        return;
    Node *res = module->add(Kind::Folder, QStringLiteral("res"), resDir);
    auto describe = [](const Item &i) {
        QStringList parts;
        if (!i.qualifier.isEmpty())
            parts << i.qualifier;
        if (i.set != QLatin1String("main"))
            parts << i.set;
        return parts.isEmpty() ? QString() : QStringLiteral("(%1)").arg(parts.join(QStringLiteral(", ")));
    };
    for (const auto &t : byType) {
        Node *type = res->add(Kind::ResType, t.first, typeDir.value(t.first));
        QStringList names;
        for (const auto &f : t.second)
            names << f.first;
        for (const QString &name : naturalSorted(names)) {
            QList<Item> items = t.second.at(name);
            if (items.size() == 1) {
                type->add(Kind::File, name, items.first().path, describe(items.first()));
                continue;
            }
            // The plain folder first, then the qualifiers in order, then other source sets.
            std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
                const bool am = a.set == QLatin1String("main"), bm = b.set == QLatin1String("main");
                if (am != bm)
                    return am;
                if (a.qualifier.isEmpty() != b.qualifier.isEmpty())
                    return a.qualifier.isEmpty();
                QCollator c;
                c.setNumericMode(true);
                return c.compare(a.qualifier, b.qualifier) < 0;
            });
            Node *group = type->add(Kind::ResGroup, name, QString(), QStringLiteral("(%1)").arg(items.size()));
            for (const Item &i : std::as_const(items))
                group->add(Kind::File, name, i.path, describe(i));
        }
    }
}

void AndroidTreeModel::addPlainFolder(Node *parent, const QString &dir, QStringList *watched, int depth) const
{
    Node *n = parent->add(Kind::Folder, QFileInfo(dir).fileName(), dir);
    watched->append(dir);
    if (depth > 20)
        return;
    for (const QString &d : entries(dir, QDir::Dirs, m_showHidden))
        addPlainFolder(n, dir + QLatin1Char('/') + d, watched, depth + 1);
    for (const QString &f : entries(dir, QDir::Files, m_showHidden))
        n->add(Kind::File, f, dir + QLatin1Char('/') + f);
}

void AndroidTreeModel::addScripts(Node *root) const
{
    const QString projectRoot = m_project.root();
    Node *g = nullptr;
    QSet<QString> seen;
    auto add = [&](const QString &file, const QString &what) {
        if (file.isEmpty() || !QFileInfo(file).isFile() || seen.contains(Platform::pathKey(file)))
            return;
        seen.insert(Platform::pathKey(file));
        if (!g)
            g = root->add(Kind::Group, tr("Gradle Scripts"));
        g->add(Kind::File, QFileInfo(file).fileName(), file, QStringLiteral("(%1)").arg(what));
    };
    add(buildFileIn(projectRoot), tr("Project: %1").arg(QFileInfo(projectRoot).fileName()));
    QStringList modulePaths;
    QHash<QString, QString> dirs;
    for (const AndroidProject::Module &m : m_project.modules())
        if (m.path != QLatin1String(":")) {
            modulePaths << m.path;
            dirs.insert(m.path, m.dir);
        }
    for (const AndroidProject::GradleModule &m : m_project.otherModules()) {
        modulePaths << m.path;
        dirs.insert(m.path, m.dir);
    }
    modulePaths.sort();
    for (const QString &p : std::as_const(modulePaths))
        add(buildFileIn(dirs.value(p)), tr("Module %1").arg(p));
    // ProGuard / R8 rules next to the module's build file (proguard-rules.pro, consumer-rules.pro).
    for (const QString &p : std::as_const(modulePaths))
        for (const QString &f : entries(dirs.value(p), QDir::Files, true))
            if (f.endsWith(QLatin1String(".pro")))
                add(dirs.value(p) + QLatin1Char('/') + f, tr("ProGuard Rules for \"%1\"").arg(p));
    add(projectRoot + QStringLiteral("/gradle.properties"), tr("Project Properties"));
    const QString userHome = qEnvironmentVariable("GRADLE_USER_HOME", QDir::homePath() + QStringLiteral("/.gradle"));
    add(userHome + QStringLiteral("/gradle.properties"), tr("Global Properties"));
    add(projectRoot + QStringLiteral("/gradle/wrapper/gradle-wrapper.properties"), tr("Gradle Version"));
    for (const QString &f : entries(projectRoot + QStringLiteral("/gradle"), QDir::Files, true))
        if (f.endsWith(QLatin1String(".versions.toml")))
            add(projectRoot + QStringLiteral("/gradle/") + f, tr("Version Catalog \"%1\"").arg(f.section(QLatin1Char('.'), 0, 0)));
    add(projectRoot + QStringLiteral("/local.properties"), tr("SDK Location"));
    for (const char *s : {"settings.gradle.kts", "settings.gradle"})
        add(projectRoot + QLatin1Char('/') + QLatin1String(s), tr("Project Settings"));
}

// --- model ---------------------------------------------------------------------

QModelIndex AndroidTreeModel::indexOf(const Node *n) const
{
    if (!n || n == m_root.get())
        return {};
    return createIndex(n->row, 0, const_cast<Node *>(n));
}

QString AndroidTreeModel::keyOf(const QModelIndex &index) const
{
    return index.isValid() ? static_cast<Node *>(index.internalPointer())->key : QString();
}

QModelIndex AndroidTreeModel::indexOfKey(const QString &key) const
{
    return indexOf(m_byKey.value(key));
}

QModelIndex AndroidTreeModel::indexOfPath(const QString &path) const
{
    return indexOf(m_byPath.value(Platform::pathKey(path)));
}

QModelIndexList AndroidTreeModel::initiallyExpanded() const
{
    QModelIndexList out;
    std::function<void(const Node *)> visit = [&](const Node *n) {
        for (const auto &c : n->children)
            if (c->open) {
                out << indexOf(c.get());
                visit(c.get());
            }
    };
    visit(m_root.get());
    return out;
}

QModelIndex AndroidTreeModel::index(int row, int column, const QModelIndex &parent) const
{
    const Node *p = parent.isValid() ? static_cast<Node *>(parent.internalPointer()) : m_root.get();
    if (column != 0 || row < 0 || row >= int(p->children.size()))
        return {};
    return createIndex(row, 0, p->children[size_t(row)].get());
}

QModelIndex AndroidTreeModel::parent(const QModelIndex &child) const
{
    if (!child.isValid())
        return {};
    return indexOf(static_cast<Node *>(child.internalPointer())->parent);
}

int AndroidTreeModel::rowCount(const QModelIndex &parent) const
{
    if (parent.column() > 0)
        return 0;
    const Node *p = parent.isValid() ? static_cast<Node *>(parent.internalPointer()) : m_root.get();
    return int(p->children.size());
}

int AndroidTreeModel::columnCount(const QModelIndex &) const
{
    return 1;
}

Qt::ItemFlags AndroidTreeModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    const Node *n = static_cast<Node *>(index.internalPointer());
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (!n->path.isEmpty() && n->kind != Kind::Module)
        f |= Qt::ItemIsDragEnabled;
    return f;
}

QVariant AndroidTreeModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const Node *n = static_cast<Node *>(index.internalPointer());
    switch (role) {
    case Qt::DisplayRole:
        return n->label;
    case ProjectModel::SuffixRole:
        return n->suffix;
    case ProjectModel::PathRole:
        return n->path;
    case KeyRole:
        return n->key;
    case Qt::ToolTipRole:
        return n->path.isEmpty() ? QVariant() : QVariant(QDir::toNativeSeparators(n->path));
    case Qt::DecorationRole:
        switch (n->kind) {
        case Kind::Module:
            return FileIcons::module(n->app);
        case Kind::Group:
            return n->parent && n->parent->kind == Kind::Root ? FileIcons::forFile(QStringLiteral("build.gradle")) : FileIcons::folder();
        case Kind::Package:
            return FileIcons::javaPackage();
        case Kind::Folder:
        case Kind::ResType:
            return n->path.isEmpty() ? FileIcons::folder() : FileIcons::forFolder(n->path);
        case Kind::ResGroup:
        case Kind::File:
            return FileIcons::forFile(n->label);
        case Kind::Root:
            break;
        }
        return {};
    default:
        return {};
    }
}
