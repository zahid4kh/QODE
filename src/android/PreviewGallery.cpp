#include "android/PreviewGallery.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

namespace PreviewGallery {

namespace {

bool testSourceSet(const QString &set)
{
    return set.startsWith(QLatin1String("test")) || set.startsWith(QLatin1String("androidTest")) || set.contains(QLatin1String("Test"));
}

// Names a file declares: at the top level (functions, properties, classes, type aliases; an extension function's own
// name) and classes / objects at any depth.
QSet<QString> declarations(const QString &text)
{
    static const char kTopLevel[] =
        R"re(^(?:[@\w][@\w.()"=, ]*\s)?(?:fun|val|var|class|object|interface|typealias)\s+(?:<[^>]*>\s*)?(?:[A-Za-z_]\w*(?:<[^>]*>)?\??\.)?([A-Za-z_]\w*))re";
    static const QRegularExpression topLevel(QString::fromLatin1(kTopLevel), QRegularExpression::MultilineOption);
    static const QRegularExpression nested(QStringLiteral(R"(\b(?:class|object|interface)\s+([A-Za-z_]\w*))"));
    QSet<QString> out;
    auto it = topLevel.globalMatch(text);
    while (it.hasNext())
        out.insert(it.next().captured(1));
    it = nested.globalMatch(text);
    while (it.hasNext())
        out.insert(it.next().captured(1));
    return out;
}

QSet<QString> identifiers(const QString &text)
{
    QSet<QString> out;
    const int n = int(text.size());
    int i = 0;
    while (i < n) {
        const QChar c = text.at(i);
        if (c.isLetter() || c == QLatin1Char('_')) {
            const int start = i;
            while (i < n && (text.at(i).isLetterOrNumber() || text.at(i) == QLatin1Char('_')))
                ++i;
            out.insert(text.mid(start, i - start));
        } else if (c.isDigit()) {
            while (i < n && (text.at(i).isLetterOrNumber() || text.at(i) == QLatin1Char('_')))
                ++i;
        } else {
            ++i;
        }
    }
    return out;
}

} // namespace

QStringList sourceFiles(const QString &moduleDir)
{
    QStringList out;
    const QDir src(moduleDir + QStringLiteral("/src"));
    for (const QString &set : src.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (testSourceSet(set))
            continue;
        for (const char *lang : {"kotlin", "java"}) {
            const QString dir = src.filePath(set + QLatin1Char('/') + QLatin1String(lang));
            if (!QFileInfo(dir).isDir())
                continue;
            QDirIterator it(dir, {QStringLiteral("*.kt")}, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                out << QDir::cleanPath(it.next());
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void SourceIndex::build(const QHash<QString, QString> &texts)
{
    m_hash.clear();
    m_uses.clear();
    QHash<QString, QSet<QString>> declaredBy; // name → files
    QHash<QString, QSet<QString>> used;
    for (auto it = texts.begin(); it != texts.end(); ++it) {
        m_hash.insert(it.key(), QCryptographicHash::hash(it.value().toUtf8(), QCryptographicHash::Sha1));
        for (const QString &name : declarations(it.value()))
            declaredBy[name].insert(it.key());
        used.insert(it.key(), identifiers(it.value()));
    }
    for (auto it = used.begin(); it != used.end(); ++it) {
        QSet<QString> files;
        for (const QString &name : std::as_const(it.value())) {
            const auto d = declaredBy.constFind(name);
            if (d != declaredBy.constEnd())
                files.unite(d.value());
        }
        files.remove(it.key());
        m_uses.insert(it.key(), files);
    }
}

QSet<QString> SourceIndex::closure(const QString &file) const
{
    QSet<QString> seen;
    if (!m_hash.contains(file))
        return seen;
    QStringList todo{file};
    while (!todo.isEmpty()) {
        const QString f = todo.takeLast();
        if (seen.contains(f))
            continue;
        seen.insert(f);
        for (const QString &d : m_uses.value(f))
            if (!seen.contains(d))
                todo << d;
    }
    return seen;
}

QByteArray SourceIndex::closureHash(const QString &file) const
{
    const QSet<QString> files = closure(file);
    if (files.isEmpty())
        return {};
    QStringList sorted(files.begin(), files.end());
    std::sort(sorted.begin(), sorted.end());
    QCryptographicHash h(QCryptographicHash::Sha1);
    for (const QString &f : std::as_const(sorted)) {
        h.addData(f.toUtf8());
        h.addData(m_hash.value(f));
    }
    return h.result().toHex();
}

QStringList SourceIndex::dependencies(const QString &file) const
{
    QSet<QString> files = closure(file);
    files.remove(file);
    QStringList out(files.begin(), files.end());
    std::sort(out.begin(), out.end());
    return out;
}

QByteArray sharedStamp(const QString &moduleDir, const QString &buildFile, const QJsonObject &project)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    QStringList res;
    const QDir src(moduleDir + QStringLiteral("/src"));
    for (const QString &set : src.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (testSourceSet(set))
            continue;
        const QString dir = src.filePath(set + QStringLiteral("/res"));
        if (!QFileInfo(dir).isDir())
            continue;
        QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            res << QStringLiteral("%1|%2|%3").arg(fi.filePath()).arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
        }
    }
    std::sort(res.begin(), res.end());
    h.addData(res.join(QLatin1Char('\n')).toUtf8());
    QFile f(buildFile);
    if (f.open(QIODevice::ReadOnly))
        h.addData(f.readAll());
    h.addData(QJsonDocument(project).toJson(QJsonDocument::Compact));
    // Other modules of the project come as jars Gradle rewrites when they change.
    for (const QJsonValue &v : project.value(QStringLiteral("projectJars")).toArray()) {
        const QFileInfo fi(v.toString());
        h.addData(QStringLiteral("%1|%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch()).toUtf8());
    }
    return h.result().toHex();
}

QList<Variant> variants(const QList<ComposePreview::Config> &configs, bool dark, bool largeFont)
{
    // The same rendering whatever its name: a variant equal to one of the function's own configurations is left out.
    auto same = [](ComposePreview::Config a, ComposePreview::Config b) {
        a.name.clear();
        b.name.clear();
        a.group.clear();
        b.group.clear();
        return a == b;
    };
    QList<Variant> out;
    for (int i = 0; i < configs.size(); ++i)
        out << Variant{configs.at(i), i, QString()};
    for (int i = 0; i < configs.size(); ++i) {
        const ComposePreview::Config &c = configs.at(i);
        QList<Variant> extra;
        if (dark && (c.uiMode & 0x30) != 0x20) {
            ComposePreview::Config d = c;
            d.uiMode = (c.uiMode & ~0x30) | 0x20 | ((c.uiMode & 0x0f) ? 0 : 0x01); // night, type normal (as @PreviewLightDark)
            if (d.name.contains(QLatin1String("Light")))
                d.name.clear(); // "Light · Dark" would read oddly
            extra << Variant{d, i, QStringLiteral("dark")};
        }
        if (largeFont && c.fontScale < 1.5) {
            ComposePreview::Config l = c;
            l.fontScale = 1.5;
            extra << Variant{l, i, QStringLiteral("font")};
        }
        for (const Variant &v : std::as_const(extra)) {
            const bool dup = std::any_of(out.begin(), out.end(), [&](const Variant &o) { return same(o.config, v.config); });
            if (!dup)
                out << v;
        }
    }
    // Each configuration's variants right after it.
    std::stable_sort(out.begin(), out.end(), [](const Variant &a, const Variant &b) { return a.index < b.index; });
    return out;
}

void Cache::load(const QString &file)
{
    m_file = file;
    m_dirty = false;
    m_entries = {};
    QFile f(file);
    if (f.open(QIODevice::ReadOnly))
        m_entries = QJsonDocument::fromJson(f.readAll()).object();
}

void Cache::save() const
{
    if (!m_dirty || m_file.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile out(m_file);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(m_entries).toJson(QJsonDocument::Compact));
        if (out.commit())
            m_dirty = false;
    }
}

bool Cache::lookup(const QString &key, const QByteArray &hash, PreviewRenderer::Result *result) const
{
    const QJsonObject e = m_entries.value(key).toObject();
    if (e.isEmpty() || hash.isEmpty() || e.value(QStringLiteral("hash")).toString().toLatin1() != hash)
        return false;
    const QString image = e.value(QStringLiteral("image")).toString();
    if (image.isEmpty() || !QFileInfo::exists(image))
        return false;
    PreviewRenderer::Result r;
    r.key = key;
    r.ok = true;
    r.image = image;
    r.size = QSize(e.value(QStringLiteral("w")).toInt(), e.value(QStringLiteral("h")).toInt());
    r.count = qMax(1, e.value(QStringLiteral("count")).toInt(1));
    r.ms = 0; // not drawn now
    for (const QJsonValue &v : e.value(QStringLiteral("views")).toArray()) {
        const QJsonArray a = v.toArray();
        if (a.size() < 7)
            continue;
        PreviewRenderer::View view;
        view.rect = QRect(a.at(0).toInt(), a.at(1).toInt(), a.at(2).toInt(), a.at(3).toInt());
        view.file = a.at(4).toString();
        view.line = a.at(5).toInt();
        view.depth = a.at(6).toInt();
        r.views << view;
    }
    *result = r;
    return true;
}

void Cache::store(const QString &key, const QByteArray &hash, const PreviewRenderer::Result &result)
{
    if (hash.isEmpty() || !result.ok || !result.errors.isEmpty() || result.image.isEmpty())
        return;
    QJsonArray views;
    for (const PreviewRenderer::View &v : result.views)
        views.append(QJsonArray{v.rect.x(), v.rect.y(), v.rect.width(), v.rect.height(), v.file, v.line, v.depth});
    m_entries.insert(key, QJsonObject{{QStringLiteral("hash"), QString::fromLatin1(hash)},
                                      {QStringLiteral("image"), result.image},
                                      {QStringLiteral("w"), result.size.width()},
                                      {QStringLiteral("h"), result.size.height()},
                                      {QStringLiteral("count"), result.count},
                                      {QStringLiteral("views"), views},
                                      {QStringLiteral("at"), QDateTime::currentMSecsSinceEpoch()}});
    if (m_entries.size() > 400) { // the oldest go
        QList<QPair<qint64, QString>> ages;
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
            ages.append({qint64(it.value().toObject().value(QStringLiteral("at")).toDouble()), it.key()});
        std::sort(ages.begin(), ages.end());
        for (int i = 0; i < ages.size() - 400; ++i)
            m_entries.remove(ages.at(i).second);
    }
    m_dirty = true;
}

void Cache::remove(const QString &key)
{
    if (m_entries.contains(key)) {
        m_entries.remove(key);
        m_dirty = true;
    }
}

} // namespace PreviewGallery
