#pragma once

#include "android/ComposePreview.h"
#include "android/PreviewRenderer.h"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

// The Compose Preview panel's gallery (Qt Core): every @Preview of a module, its variants, and a cache of drawn previews
// so that a preview whose sources did not change is not drawn again.
//
// A preview's drawing depends on more than its own file: the composables, colours and themes it calls live in other files
// of the module. SourceIndex follows that by name: a file depends on the files that declare (at the top level, or as a
// class / object anywhere) a name it uses, and so on. The hash of a preview is that closure's text plus what every
// preview shares (the module's resources, its build file, the libraries Gradle gave the build), so an edit redraws the
// previews that can show it and keeps the others. A name used only through reflection or a resource read at run time
// from elsewhere is not seen: Refresh always draws everything again.
namespace PreviewGallery {

// The module's Kotlin sources that can hold previews: src/<set>/{kotlin,java}/**.kt, without the test source sets
// (test, androidTest, testFixtures …) and build output. Sorted.
QStringList sourceFiles(const QString &moduleDir);

class SourceIndex
{
public:
    // `files` with their text (the saved text: the classes the renderer loads were compiled from it).
    void build(const QHash<QString, QString> &texts);
    // The hash of `file` and everything it depends on in the index; empty for a file not in it.
    QByteArray closureHash(const QString &file) const;
    QStringList dependencies(const QString &file) const; // the closure without the file itself, sorted (for tests)

private:
    QSet<QString> closure(const QString &file) const;
    QHash<QString, QByteArray> m_hash;          // file → hash of its text
    QHash<QString, QSet<QString>> m_uses;       // file → files declaring a name it uses
};

// What every preview of the module shares: the paths, sizes and times of its res/ files, the build file's text and the
// project information Gradle wrote (classpath, theme).
QByteArray sharedStamp(const QString &moduleDir, const QString &buildFile, const QJsonObject &project);

// The renderings of a preview function's configurations: each one, then (when asked) a dark version (uiMode night) and
// one at font scale 1.5. A variant the function already has (@PreviewLightDark's dark one) is left out. `tag` is "",
// "dark" or "font": with the configuration's index it names the rendering, whichever toggles are on.
struct Variant {
    ComposePreview::Config config;
    int index = 0;   // of the configuration it comes from
    QString tag;
};
QList<Variant> variants(const QList<ComposePreview::Config> &configs, bool dark, bool largeFont);

// Drawn previews by the panel's key: the hash they were drawn for and the result (image file, size, source boxes, time).
// Successful drawings only; kept in a JSON file per project in QODE's cache, at most 400 entries (the newest kept).
class Cache
{
public:
    void load(const QString &file);
    void save() const;
    bool lookup(const QString &key, const QByteArray &hash, PreviewRenderer::Result *result) const;
    void store(const QString &key, const QByteArray &hash, const PreviewRenderer::Result &result);
    void remove(const QString &key);
    bool isLoaded(const QString &file) const { return m_file == file; }

private:
    QString m_file;
    QJsonObject m_entries;
    mutable bool m_dirty = false;
};

} // namespace PreviewGallery
