#include "JarSource.h"
#include "filesystem/ZipReader.h"
#include "platform/AppPaths.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPair>
#include <QRegularExpression>
#include <QVector>
#include <QStandardPaths>
#include <QUrl>

#include <zlib.h>

namespace {

QHash<QString, QString> &unpacked() // cached file -> jar URI
{
    static QHash<QString, QString> map;
    return map;
}

// "jar:///a/b.jar!/p/X.kt" or "jar:file:///a/b.jar!/p/X.kt" -> jar file, entry name
bool split(const QString &uri, QString *jar, QString *entry)
{
    QString rest = uri.mid(4); // after "jar:"
    if (rest.startsWith(QLatin1String("file:")))
        rest.remove(0, 5);
    if (rest.startsWith(QLatin1String("//")))
        rest.remove(0, 2);
    const int bang = rest.indexOf(QLatin1String("!/"));
    if (bang < 0)
        return false;
    *jar = QUrl::fromPercentEncoding(rest.left(bang).toUtf8());
    // Windows: /C:/x.jar (or /c:/…) -> C:/x.jar. A Unix path never starts with /<letter>:/.
    if (jar->size() > 3 && jar->at(0) == QLatin1Char('/') && jar->at(1).isLetter() && jar->at(2) == QLatin1Char(':')
        && jar->at(3) == QLatin1Char('/')) {
        jar->remove(0, 1);
        (*jar)[0] = jar->at(0).toUpper();
    }
    *entry = QUrl::fromPercentEncoding(rest.mid(bang + 2).toUtf8());
    return !jar->isEmpty() && !entry->isEmpty();
}

// Name, CRC-32 and uncompressed size of every entry of a zip/jar.
using ZipEntry = ZipReader::Entry;

bool listEntries(const QString &jarPath, QVector<ZipEntry> *out)
{
    QList<ZipEntry> list;
    if (!ZipReader::list(jarPath, &list))
        return false;
    *out = list;
    return true;
}

// Reads one entry out of a zip/jar (stored or deflated).
bool readEntry(const QString &jarPath, const QString &entry, QByteArray *out, QString *error)
{
    return ZipReader::read(jarPath, entry, out, error, 64 * 1024 * 1024);
}

// Value of the SourceFile attribute of a class file (the .kt / .java it was compiled from), or "".
QString sourceFileOf(const QByteArray &c)
{
    if (c.size() < 10 || quint8(c[0]) != 0xCA || quint8(c[1]) != 0xFE || quint8(c[2]) != 0xBA || quint8(c[3]) != 0xBE)
        return {};
    auto be16 = [&](int o) { return o + 2 <= c.size() ? (quint16(quint8(c[o])) << 8 | quint8(c[o + 1])) : 0; };
    auto be32 = [&](int o) { return o + 4 <= c.size() ? (quint32(be16(o)) << 16 | be16(o + 2)) : 0u; };
    const int count = be16(8);
    QVector<QPair<int, int>> utf(count + 1, {-1, 0}); // offset, length of each Utf8 constant
    int p = 10;
    for (int i = 1; i < count && p < c.size(); ++i) {
        switch (quint8(c[p])) {
        case 1: utf[i] = {p + 3, be16(p + 1)}; p += 3 + be16(p + 1); break;
        case 3: case 4: case 9: case 10: case 11: case 12: case 17: case 18: p += 5; break;
        case 5: case 6: p += 9; ++i; break;
        case 15: p += 4; break;
        default: p += 3; break; // 7 8 16 19 20
        }
    }
    p += 6; // access, this, super
    p += 2 + 2 * be16(p); // interfaces
    for (int pass = 0; pass < 2; ++pass) { // fields, methods
        int n = be16(p);
        p += 2;
        while (n-- > 0 && p < c.size()) {
            int attrs = be16(p + 6);
            p += 8;
            while (attrs-- > 0 && p < c.size())
                p += 6 + int(be32(p + 2));
        }
    }
    int attrs = be16(p);
    p += 2;
    while (attrs-- > 0 && p + 6 <= c.size()) {
        const int name = be16(p);
        if (name > 0 && name <= count && utf[name].first >= 0 && c.mid(utf[name].first, utf[name].second) == "SourceFile") {
            const int v = be16(p + 6);
            if (v > 0 && v <= count && utf[v].first >= 0)
                return QString::fromUtf8(c.mid(utf[v].first, utf[v].second));
            return {};
        }
        p += 6 + int(be32(p + 2));
    }
    return {};
}

QString g_failure, g_missingJar;
bool g_class = false;

// The sources jar belonging to `jar`: next to it (Maven, and Gradle's own copies), or in a sibling folder of the
// version directory (Gradle's cache keeps every file in a folder named by its hash). In Gradle's cache the name may
// differ from the binary's: Google's Kotlin Multiplatform libraries ship `material3.aar` with
// `material3-android-1.4.0-sources.jar`, so any `-sources.jar` there counts (the `<artifact>-<version>` one first;
// `-samples-sources.jar` never).
QString findSourcesJar(const QString &jar)
{
    const QFileInfo fi(jar);
    const QString name = fi.completeBaseName() + QStringLiteral("-sources.jar");
    if (QFile::exists(fi.absolutePath() + QLatin1Char('/') + name))
        return fi.absolutePath() + QLatin1Char('/') + name;
    QDir version(fi.absolutePath());
    if (!version.cdUp())
        return {};
    const QStringList hashes = version.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &h : hashes)
        if (QFile::exists(version.filePath(h + QLatin1Char('/') + name)))
            return version.filePath(h + QLatin1Char('/') + name);
    if (!jar.contains(QLatin1String("/files-2.1/")))
        return {};
    const JarSource::Coordinates c = JarSource::coordinatesOf(jar);
    const QString preferred = c.artifact + QLatin1Char('-') + c.version + QStringLiteral("-sources.jar");
    QString any;
    for (const QString &h : hashes) {
        const QStringList jars = QDir(version.filePath(h)).entryList({QStringLiteral("*-sources.jar")}, QDir::Files);
        for (const QString &j : jars) {
            if (j == preferred)
                return version.filePath(h + QLatin1Char('/') + j);
            if (any.isEmpty() && !j.endsWith(QLatin1String("-samples-sources.jar")))
                any = version.filePath(h + QLatin1Char('/') + j);
        }
    }
    return any;
}

// CRC-32 of a whole file, 0 when it cannot be read.
quint32 fileCrc(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    uLong crc = crc32(0L, Z_NULL, 0);
    while (!f.atEnd()) {
        const QByteArray chunk = f.read(1 << 20);
        crc = crc32(crc, reinterpret_cast<const Bytef *>(chunk.constData()), uInt(chunk.size()));
    }
    return quint32(crc);
}

// The library an Android dependency's classes come from. Gradle unpacks every AAR into
// <gradle home>/caches/<version>/transforms/<hash>/transformed/<name>/jars/classes.jar, a path that names neither the
// library nor its version, and servers point there. That classes.jar is the AAR's own entry, byte for byte, so the
// .aar in caches/modules-2/files-2.1 whose `classes.jar` entry has the same CRC-32 and size is the library. Returns
// that .aar (its path gives the coordinates and the sources jar's folder), or "" for any other jar or when no AAR
// matches. Folders named like the unpacked one are searched first, then the whole module cache; results are kept.
QString aarOf(const QString &jar)
{
    static const QString jarsTail = QStringLiteral("/jars/classes.jar");
    const int transforms = jar.indexOf(QLatin1String("/transforms/"));
    const int caches = jar.lastIndexOf(QLatin1String("/caches/"), transforms);
    if (transforms < 0 || caches < 0 || !jar.endsWith(jarsTail))
        return {};
    static QHash<QString, QString> found; // unpacked classes.jar -> .aar
    if (const auto it = found.constFind(jar); it != found.constEnd() && (it->isEmpty() || QFileInfo::exists(*it)))
        return *it;
    const QFileInfo fi(jar);
    const quint32 size = quint32(fi.size()), crc = fileCrc(jar);
    const QString modules = jar.left(caches) + QStringLiteral("/caches/modules-2/files-2.1");
    // "activity-compose-1.13.0" or "material3": the artifact without a trailing version.
    QString name = QFileInfo(jar.chopped(jarsTail.size())).fileName();
    static const QRegularExpression versionTail(QStringLiteral(R"(-\d[\w.+-]*$)"));
    name.remove(versionTail);
    auto matches = [&](const QString &aar) {
        static QHash<QString, QPair<qint64, ZipEntry>> entries; // .aar -> (mtime, its classes.jar entry)
        const qint64 mtime = QFileInfo(aar).lastModified().toMSecsSinceEpoch();
        auto it = entries.find(aar);
        if (it == entries.end() || it->first != mtime) {
            QVector<ZipEntry> list;
            ZipEntry classes;
            if (listEntries(aar, &list))
                for (const ZipEntry &e : std::as_const(list))
                    if (e.name == QLatin1String("classes.jar"))
                        classes = e;
            it = entries.insert(aar, qMakePair(mtime, classes));
        }
        return it->second.size == size && it->second.crc == crc;
    };
    auto search = [&](const QStringList &artifactDirs) {
        for (const QString &dir : artifactDirs) {
            QDirIterator files(dir, {QStringLiteral("*.aar")}, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const QString aar = files.next();
                if (matches(aar))
                    return aar;
            }
        }
        return QString();
    };
    QStringList likely, all;
    for (const QString &group : QDir(modules).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        for (const QString &artifact : QDir(modules + QLatin1Char('/') + group).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString dir = modules + QLatin1Char('/') + group + QLatin1Char('/') + artifact;
            (artifact == name || artifact.startsWith(name + QLatin1Char('-')) ? likely : all) << dir;
        }
    QString aar = search(likely);
    if (aar.isEmpty())
        aar = search(all);
    found.insert(jar, aar);
    return aar;
}

// The entry of `sources` holding source file `rel` ("androidx/compose/material3/Text.kt"). Kotlin Multiplatform
// libraries keep sources per source set ("commonMain/androidx/…", "androidMain/…", "jvmMain/…"): the Android / JVM
// one is the actual declaration a compiled class comes from, so those come first, then any other, `common*` last.
QString sourceEntry(const QString &sources, const QString &rel)
{
    QVector<ZipEntry> list;
    if (!listEntries(sources, &list))
        return {};
    const QString suffix = QLatin1Char('/') + rel;
    QString best;
    int bestRank = 99;
    for (const ZipEntry &e : std::as_const(list)) {
        if (e.name == rel)
            return rel;
        if (!e.name.endsWith(suffix))
            continue;
        const QString set = e.name.left(e.name.size() - suffix.size());
        const int rank = set.startsWith(QLatin1String("android")) ? 0 : set.startsWith(QLatin1String("jvm")) ? 1
                         : set.startsWith(QLatin1String("common")) ? 3 : 2;
        if (rank < bestRank) {
            best = e.name;
            bestRank = rank;
        }
    }
    return best;
}

// "21" for a JDK whose `release` file says JAVA_VERSION="21.0.9" ("1.8.0_412" -> "8"), "" when unknown.
QString jdkMajor(const QString &home)
{
    QFile f(home + QStringLiteral("/release"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression re(QStringLiteral(R"(^JAVA_VERSION="(?:1\.)?(\d+))"), QRegularExpression::MultilineOption);
    return re.match(QString::fromUtf8(f.readAll())).captured(1);
}

// The JDK's own sources: lib/src.zip (JDK 9+; a dangling link when the distro's source package is not installed),
// src.zip (JDK 8).
QString jdkSourcesOf(const QString &home)
{
    for (const QString &rel : {QStringLiteral("/lib/src.zip"), QStringLiteral("/src.zip")})
        if (QFileInfo(home + rel).isFile()) // follows links: false for a dangling one
            return home + rel;
    return {};
}

// src.zip for the JDK at `home`, else that of another JDK of the same major version beside it (/usr/lib/jvm/*,
// ~/.jdks/*): java.io.File of 21.0.8 and of 21.0.9 are read the same way.
QString jdkSourcesZip(const QString &home)
{
    const QString own = jdkSourcesOf(home);
    if (!own.isEmpty())
        return own;
    const QString major = jdkMajor(home);
    if (major.isEmpty())
        return {};
    QStringList parents{QFileInfo(home).absolutePath(), QDir::homePath() + QStringLiteral("/.jdks")};
    parents.removeDuplicates();
    for (const QString &parent : std::as_const(parents))
        for (const QFileInfo &d : QDir(parent).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString other = d.absoluteFilePath();
            if (jdkMajor(other) != major)
                continue;
            const QString zip = jdkSourcesOf(other);
            if (!zip.isEmpty())
                return zip;
        }
    return {};
}

} // namespace

namespace JarSource {

QString lastFailure() { return g_failure; }
QString lastMissingSourcesJar() { return g_missingJar; }
bool lastWasClass() { return g_class; }

QPair<int, int> declarationIn(const QString &path, const QString &word)
{
    QFile f(path);
    if (word.isEmpty() || !f.open(QIODevice::ReadOnly))
        return {-1, -1};
    const bool java = path.endsWith(QLatin1String(".java"));
    QString names = QRegularExpression::escape(word);
    if (java && word.at(0).isLower()) {
        const QString cap = word.at(0).toUpper() + word.mid(1);
        names += QStringLiteral("|get") + QRegularExpression::escape(cap) + QStringLiteral("|is") + QRegularExpression::escape(cap);
    }
    const QRegularExpression type(QStringLiteral(R"(\b(?:class|object|interface|fun|val|var|typealias|enum|record|@interface)\s+(?:<[^>]*>\s*)?(?:[\w.<>?, ]+\.)?()") +
                                  QRegularExpression::escape(word) + QStringLiteral(R"()\b)"));
    // A Java method: modifiers, a return type, the name, "(" (calls inside bodies have no modifiers before them).
    const QRegularExpression method(QStringLiteral(R"(^\s*(?:(?:public|protected|private|static|final|abstract|synchronized|native|default)\s+)+(?:<[^>]*>\s*)?[\w.<>\[\],? ]+\s+()") +
                                    names + QStringLiteral(R"()\s*\()"));
    QPair<int, int> firstMethod{-1, -1};
    for (int n = 0; !f.atEnd(); ++n) {
        const QString text = QString::fromUtf8(f.readLine());
        const QString t = text.trimmed();
        if (t.startsWith(QLatin1Char('*')) || t.startsWith(QLatin1String("/*")) || t.startsWith(QLatin1String("//")))
            continue; // "the class File" in a doc comment
        const QRegularExpressionMatch m = type.match(text);
        if (m.hasMatch())
            return {n, int(m.capturedStart(1))};
        if (java && firstMethod.first < 0) {
            const QRegularExpressionMatch mm = method.match(text);
            if (mm.hasMatch())
                firstMethod = {n, int(mm.capturedStart(1))};
        }
    }
    return firstMethod;
}

Coordinates coordinatesOf(const QString &jarPath)
{
    // ~/.gradle/caches/modules-2/files-2.1/<group>/<artifact>/<version>/<hash>/<file>.jar
    static const QString marker = QStringLiteral("/files-2.1/");
    const int i = jarPath.indexOf(marker);
    if (i >= 0) {
        const QStringList parts = jarPath.mid(i + marker.size()).split(QLatin1Char('/'));
        if (parts.size() >= 5)
            return {parts[0], parts[1], parts[2]};
    }
    // ~/.m2/repository/<group as folders>/<artifact>/<version>/<file>.jar
    static const QString m2 = QStringLiteral("/.m2/repository/");
    const int j = jarPath.indexOf(m2);
    if (j >= 0) {
        QStringList parts = jarPath.mid(j + m2.size()).split(QLatin1Char('/'));
        if (parts.size() >= 4) {
            parts.removeLast();
            const QString version = parts.takeLast(), artifact = parts.takeLast();
            return {parts.join(QLatin1Char('.')), artifact, version};
        }
    }
    return {};
}

bool isJarUri(const QString &uri) { return uri.startsWith(QLatin1String("jar:")) || uri.startsWith(QLatin1String("jrt:")); }

QString extract(const QString &uri, QString *error)
{
    QString err;
    QString *e = error ? error : &err;
    QString jar, entry;
    g_failure.clear();
    g_missingJar.clear();
    g_class = false;
    if (!split(uri, &jar, &entry)) {
        *e = QStringLiteral("Unsupported location: %1").arg(uri);
        return {};
    }
    if (uri.startsWith(QLatin1String("jrt:"))) {
        // A JDK class: "jrt:///usr/lib/jvm/java-21-openjdk-amd64!/java.base/java/io/File.class" (kotlin-lsp). Its
        // source is <module>/<package>/<Outer>.java in the JDK's src.zip ("java/io/File.java" in JDK 8's).
        const QString home = jar;
        const int slash = entry.indexOf(QLatin1Char('/'));
        QString rel = entry.mid(slash + 1);
        const QString cls = QFileInfo(rel).completeBaseName();
        const QString outer = cls.left(cls.indexOf(QLatin1Char('$')) < 0 ? cls.size() : cls.indexOf(QLatin1Char('$')));
        rel = rel.left(rel.lastIndexOf(QLatin1Char('/')) + 1) + outer + QStringLiteral(".java");
        const QString zip = jdkSourcesZip(home);
        if (zip.isEmpty()) {
            // Debian / Ubuntu ship the sources apart: /usr/lib/jvm/java-21-openjdk-amd64 -> openjdk-21-source.
            static const QRegularExpression debian(QStringLiteral(R"(^/usr/lib/jvm/java-(\d+)-openjdk)"));
            const QRegularExpressionMatch m = debian.match(home);
            g_failure = m.hasMatch() ? QStringLiteral("No JDK sources for %1: install the openjdk-%2-source package").arg(outer, m.captured(1))
                                     : QStringLiteral("No JDK sources for %1: %2 has no src.zip").arg(outer, QDir::toNativeSeparators(home));
            *e = g_failure;
            return {};
        }
        QString found = sourceEntry(zip, entry.left(slash + 1) + rel);
        if (found.isEmpty())
            found = sourceEntry(zip, rel);
        if (found.isEmpty()) {
            g_failure = QStringLiteral("%1 is not in the JDK's src.zip").arg(outer);
            *e = g_failure;
            return {};
        }
        const QString path = extract(QStringLiteral("jar://") + QString::fromLatin1(QUrl::toPercentEncoding(zip, "/")) + QStringLiteral("!/") +
                                         QString::fromLatin1(QUrl::toPercentEncoding(found, "/")),
                                     error);
        g_class = !path.isEmpty();
        return path;
    }
    if (entry.endsWith(QLatin1String(".class"))) {
        // Compiled code is unreadable: open the source file it was built from, from the library's sources jar.
        const QString cls = QFileInfo(entry).completeBaseName();
        const QString aar = aarOf(jar);         // an Android library unpacked by Gradle: the .aar it came from
        const QString library = aar.isEmpty() ? jar : aar;
        const QString sources = findSourcesJar(library);
        if (sources.isEmpty()) {
            g_failure = QStringLiteral("No sources available for %1").arg(cls);
            g_missingJar = library;
            *e = g_failure;
            return {};
        }
        QByteArray bytes;
        QString ignored;
        readEntry(jar, entry, &bytes, &ignored);
        const QString dir = entry.contains(QLatin1Char('/')) ? entry.left(entry.lastIndexOf(QLatin1Char('/')) + 1) : QString();
        QString outer = cls.left(cls.indexOf(QLatin1Char('$')) < 0 ? cls.size() : cls.indexOf(QLatin1Char('$')));
        QStringList names;
        const QString declared = sourceFileOf(bytes);
        if (!declared.isEmpty())
            names << declared;
        if (outer.endsWith(QLatin1String("Kt")))
            names << outer.chopped(2) + QStringLiteral(".kt");
        names << outer + QStringLiteral(".kt") << outer + QStringLiteral(".java");
        for (const QString &n : names) {
            const QString found = sourceEntry(sources, dir + n);
            if (!found.isEmpty()) {
                const QString path = extract(QStringLiteral("jar://") + QString::fromLatin1(QUrl::toPercentEncoding(sources, "/")) + QStringLiteral("!/") +
                                                 QString::fromLatin1(QUrl::toPercentEncoding(found, "/")),
                                             error);
                g_class = !path.isEmpty();
                return path;
            }
        }
        g_failure = QStringLiteral("%1 is not in the sources jar of this library").arg(cls);
        *e = g_failure;
        return {};
    }
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(jar.toUtf8(), QCryptographicHash::Md5).toHex().left(10));
    const QString dir = AppPaths::cache(QStringLiteral("lsp/library-sources/")) +
                        hash + QLatin1Char('-') + QFileInfo(jar).completeBaseName();
    const QString target = QDir::cleanPath(dir + QLatin1Char('/') + entry);
    if (!target.startsWith(dir + QLatin1Char('/'))) { // "../" in a hostile entry name
        *e = QStringLiteral("Unsafe entry name");
        return {};
    }
    QByteArray data;
    if (!readEntry(jar, entry, &data, e))
        return {};
    QDir().mkpath(QFileInfo(target).absolutePath());
    QFile::remove(target); // earlier copies are read-only
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size()) {
        *e = QStringLiteral("Cannot write %1").arg(target);
        return {};
    }
    out.close();
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther);
    unpacked().insert(target, uri);
    return target;
}

QString storeText(const QString &uri, const QByteArray &text)
{
    // jdt://contents/rt.jar/java.lang/String.class?=project/... : the class file's name decides the file name.
    const QString name = QFileInfo(QUrl(uri).path()).completeBaseName();
    if (name.isEmpty())
        return {};
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(uri.toUtf8(), QCryptographicHash::Md5).toHex().left(12));
    const QString dir = AppPaths::cache(QStringLiteral("lsp/library-sources/jdt/")) + hash;
    const QString target = dir + QLatin1Char('/') + name + QStringLiteral(".java");
    QDir().mkpath(dir);
    QFile::remove(target); // earlier copies are read-only
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly) || out.write(text) != text.size())
        return {};
    out.close();
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther);
    unpacked().insert(target, uri);
    return target;
}

QString uriForPath(const QString &path) { return unpacked().value(path); }

bool readJarEntry(const QString &jarPath, const QString &entry, QByteArray *out)
{
    QString ignored;
    return readEntry(jarPath, entry, out, &ignored);
}

bool isLibraryPath(const QString &path)
{
    static const QString base = AppPaths::cache(QStringLiteral("lsp/library-sources/"));
    return path.startsWith(base);
}

} // namespace JarSource
