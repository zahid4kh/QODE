#include "android/BuildSize.h"

#include "android/DexSize.h"
#include "android/Retrace.h"
#include "filesystem/ZipReader.h"
#include "platform/AppPaths.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QXmlStreamReader>

#include <algorithm>

namespace BuildSize {

namespace {

QString tr(const char *text) { return QCoreApplication::translate("BuildSize", text); }

// A dependency of the variant: its coordinates and the files that hold its classes and native libraries.
struct Library {
    QString key;      // "group:artifact" or ":module"
    QString label;
    QString version;
    QStringList jars; // class jars on disk
    QString aar;      // an .aar in Gradle's module cache (classes.jar and jni/ read from it)
    QString folder;   // an unpacked AAR (jni/<abi>/*.so)
};

// What a jar / aar holds, kept for the session (libraries do not change under the same path).
struct Contents {
    QStringList classes; // "com.google.gson.Gson"
    QStringList natives; // "libfoo.so"
};

QMutex g_cacheMutex;
QHash<QString, Contents> &cache()
{
    static QHash<QString, Contents> c;
    return c;
}

void classesOfZip(QIODevice *zip, Contents *out, bool aar, const QString &label)
{
    QList<ZipReader::Entry> entries;
    if (!ZipReader::list(zip, &entries))
        return;
    for (const ZipReader::Entry &e : std::as_const(entries)) {
        if (e.name.endsWith(QLatin1String(".class")) && !e.name.startsWith(QLatin1String("META-INF/"))) {
            QString n = e.name.chopped(6);
            n.replace(QLatin1Char('/'), QLatin1Char('.'));
            out->classes << n;
        } else if (aar && e.name.startsWith(QLatin1String("jni/")) && e.name.endsWith(QLatin1String(".so"))) {
            out->natives << e.name.section(QLatin1Char('/'), -1);
        } else if (aar && (e.name == QLatin1String("classes.jar") || (e.name.startsWith(QLatin1String("libs/")) && e.name.endsWith(QLatin1String(".jar"))))) {
            QByteArray inner;
            if (ZipReader::read(zip, e, &inner)) {
                QBuffer b(&inner);
                b.open(QIODevice::ReadOnly);
                classesOfZip(&b, out, false, label);
            }
        }
    }
}

Contents contentsOf(const QString &path, bool aar)
{
    {
        QMutexLocker lock(&g_cacheMutex);
        if (const auto it = cache().constFind(path); it != cache().constEnd())
            return *it;
    }
    Contents c;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly))
        classesOfZip(&f, &c, aar, path);
    QMutexLocker lock(&g_cacheMutex);
    cache().insert(path, c);
    return c;
}

// <module>/build/intermediates/lint*_model/<variant>/**/<variant>-artifact-libraries.xml; `variant` "": any variant's.
QString lintLibrariesFile(const QString &moduleDir, const QString &variant)
{
    const QString inter = moduleDir + QStringLiteral("/build/intermediates");
    QString best;
    qint64 bestTime = 0;
    const QStringList kinds = QDir(inter).entryList({QStringLiteral("lint*model*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &k : kinds) {
        QDirIterator it(inter + QLatin1Char('/') + k + (variant.isEmpty() ? QString() : QLatin1Char('/') + variant),
                        {(variant.isEmpty() ? QStringLiteral("*") : variant) + QStringLiteral("-artifact-libraries.xml")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString f = it.next();
            const qint64 t = QFileInfo(f).lastModified().toMSecsSinceEpoch();
            if (t > bestTime) {
                best = f;
                bestTime = t;
            }
        }
    }
    return best;
}

QString keyOf(const QString &coordinates) // "g:a:v[@aar]" → "g:a"
{
    QString c = coordinates.section(QLatin1Char('@'), 0, 0);
    const QStringList parts = c.split(QLatin1Char(':'));
    return parts.size() >= 2 ? parts.at(0) + QLatin1Char(':') + parts.at(1) : c;
}

QList<Library> librariesFromLintModel(const QString &file)
{
    QList<Library> out;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    QXmlStreamReader x(&f);
    while (!x.atEnd()) {
        if (x.readNext() != QXmlStreamReader::StartElement || x.name() != QLatin1String("library"))
            continue;
        const QXmlStreamAttributes a = x.attributes();
        Library l;
        const QString project = a.value(QLatin1String("project")).toString();
        const QString resolved = a.value(QLatin1String("resolved")).toString();
        if (!project.isEmpty()) {
            l.key = project;
            l.label = tr("Module %1").arg(project);
        } else {
            const QString coords = resolved.isEmpty() ? a.value(QLatin1String("name")).toString().section(QLatin1Char('@'), 0, 0) : resolved;
            l.key = keyOf(coords);
            l.label = l.key;
            l.version = coords.section(QLatin1Char(':'), 2, 2);
        }
        // jars: a path list (':' on Linux, ';' on Windows: Java's File.pathSeparator)
        for (const QString &j : a.value(QLatin1String("jars")).toString().split(QDir::listSeparator(), Qt::SkipEmptyParts))
            if (QFileInfo(j.trimmed()).isFile())
                l.jars << j.trimmed();
        l.folder = a.value(QLatin1String("folder")).toString();
        if (!l.key.isEmpty())
            out << l;
    }
    return out;
}

// outputs/sdk-dependencies/<variant>/sdkDependencies.txt (protobuf text: maven_library { groupId: "…" artifactId: … version: … }).
QStringList coordinatesFromSdkDependencies(const QString &moduleDir, const QString &variant)
{
    QFile f(moduleDir + QStringLiteral("/build/outputs/sdk-dependencies/%1/sdkDependencies.txt").arg(variant));
    QStringList out;
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QString text = QString::fromUtf8(f.readAll());
    static const QRegularExpression lib(QStringLiteral(R"re(maven_library\s*\{\s*groupId:\s*"([^"]+)"\s*artifactId:\s*"([^"]+)"\s*version:\s*"([^"]+)")re"));
    auto it = lib.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out << m.captured(1) + QLatin1Char(':') + m.captured(2) + QLatin1Char(':') + m.captured(3);
    }
    return out;
}

// The .aar / .jar of `g:a:v` in Gradle's module cache.
QString cachedArtifact(const QString &gradleHome, const QString &coords, bool *aar)
{
    const QStringList p = coords.split(QLatin1Char(':'));
    if (p.size() < 3)
        return QString();
    const QString dir = QStringLiteral("%1/caches/modules-2/files-2.1/%2/%3/%4").arg(gradleHome, p.at(0), p.at(1), p.at(2));
    const QStringList hashes = QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const char *ext : {".aar", ".jar"})
        for (const QString &h : hashes) {
            const QString f = QStringLiteral("%1/%2/%3-%4%5").arg(dir, h, p.at(1), p.at(2), QLatin1String(ext));
            if (QFileInfo(f).isFile()) {
                *aar = QLatin1String(ext) == QLatin1String(".aar");
                return f;
            }
        }
    return QString();
}

QString categoryOf(const QString &name, bool bundle, QString *sub)
{
    QString n = name;
    if (bundle) {
        if (n.startsWith(QLatin1String("BUNDLE-METADATA/")) || n == QLatin1String("BundleConfig.pb")) {
            *sub = n;
            return QStringLiteral("metadata"); // for Google Play (mapping, symbols, baseline profiles): never installed
        }
        n = n.section(QLatin1Char('/'), 1); // the module folder: base/, feature/
        if (n.startsWith(QLatin1String("dex/")))
            return QStringLiteral("code");
        if (n.startsWith(QLatin1String("lib/")))
            return QStringLiteral("native");
        if (n.startsWith(QLatin1String("res/"))) {
            *sub = n;
            return QStringLiteral("resources");
        }
        if (n == QLatin1String("resources.pb")) {
            *sub = QStringLiteral("resources.pb");
            return QStringLiteral("resources");
        }
        if (n.startsWith(QLatin1String("assets/")))
            return QStringLiteral("assets");
        if (n.startsWith(QLatin1String("root/")))
            n = n.mid(5);
    } else {
        if (n.startsWith(QLatin1String("classes")) && n.endsWith(QLatin1String(".dex")) && !n.contains(QLatin1Char('/')))
            return QStringLiteral("code");
        if (n.startsWith(QLatin1String("lib/")))
            return QStringLiteral("native");
        if (n.startsWith(QLatin1String("res/"))) {
            *sub = n;
            return QStringLiteral("resources");
        }
        if (n == QLatin1String("resources.arsc")) {
            *sub = n;
            return QStringLiteral("resources");
        }
        if (n.startsWith(QLatin1String("assets/")))
            return QStringLiteral("assets");
    }
    *sub = n.startsWith(QLatin1String("META-INF/")) ? QStringLiteral("META-INF") : n.startsWith(QLatin1String("kotlin/")) ? QStringLiteral("kotlin") : n;
    return QStringLiteral("other");
}

// "res/drawable-hdpi-v4/ic.png" → "res/drawable"; "res/aB.png" (names shortened by AGP) → "res/*.png"
QString resourceGroup(const QString &sub)
{
    if (!sub.startsWith(QLatin1String("res/")))
        return sub;
    const QStringList parts = sub.split(QLatin1Char('/'));
    if (parts.size() >= 3)
        return QStringLiteral("res/") + parts.at(1).section(QLatin1Char('-'), 0, 0);
    const QString ext = parts.last().section(QLatin1Char('.'), -1);
    return ext == parts.last() ? QStringLiteral("res/*") : QStringLiteral("res/*.") + ext;
}

// "com.app.Foo$$ExternalSyntheticLambda0" → "com.app.Foo", "com.app.Foo$Bar" → "com.app.Foo"
QString outerClass(const QString &name)
{
    const int d = name.indexOf(QLatin1Char('$'));
    return d > 0 ? name.left(d) : name;
}

QString packageGroup(const QString &cls)
{
    const QStringList parts = cls.split(QLatin1Char('.'));
    if (parts.size() <= 2)
        return parts.size() == 2 ? parts.at(0) : QString();
    return parts.mid(0, qMin(3, int(parts.size()) - 1)).join(QLatin1Char('.'));
}

QJsonArray rowsToJson(const QList<Row> &rows)
{
    QJsonArray a;
    for (const Row &r : rows)
        a.append(QJsonObject{{QStringLiteral("key"), r.key},
                             {QStringLiteral("label"), r.label},
                             {QStringLiteral("detail"), r.detail},
                             {QStringLiteral("version"), r.version},
                             {QStringLiteral("size"), double(r.size)},
                             {QStringLiteral("raw"), double(r.raw)},
                             {QStringLiteral("classes"), r.classes},
                             {QStringLiteral("methods"), r.methods}});
    return a;
}

QList<Row> rowsFromJson(const QJsonArray &a)
{
    QList<Row> out;
    for (const QJsonValue &v : a) {
        const QJsonObject o = v.toObject();
        Row r;
        r.key = o.value(QLatin1String("key")).toString();
        r.label = o.value(QLatin1String("label")).toString();
        r.detail = o.value(QLatin1String("detail")).toString();
        r.version = o.value(QLatin1String("version")).toString();
        r.size = qint64(o.value(QLatin1String("size")).toDouble());
        r.raw = qint64(o.value(QLatin1String("raw")).toDouble());
        r.classes = o.value(QLatin1String("classes")).toInt();
        r.methods = o.value(QLatin1String("methods")).toInt();
        out << r;
    }
    return out;
}

void sortBySize(QList<Row> &rows)
{
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.size != b.size ? a.size > b.size : a.label < b.label; });
}

QString number(qint64 n) { return QLocale().toString(n); }

} // namespace

QString sizeText(qint64 bytes)
{
    return QLocale().formattedDataSize(qAbs(bytes), bytes < 1024 * 1024 ? 0 : 1, QLocale::DataSizeTraditionalFormat);
}

QString deltaText(qint64 delta)
{
    if (delta == 0)
        return QStringLiteral("0");
    return (delta > 0 ? QStringLiteral("+") : QString(QChar(0x2212))) + sizeText(delta);
}

bool locate(const QString &file, QString *moduleDir, QString *variant)
{
    const QString path = QDir::fromNativeSeparators(QFileInfo(file).absoluteFilePath());
    const int at = path.lastIndexOf(QLatin1String("/build/outputs/"));
    if (at < 0)
        return false;
    QStringList rest = path.mid(at + 15).split(QLatin1Char('/'));
    if (rest.size() < 3 || (rest.first() != QLatin1String("apk") && rest.first() != QLatin1String("bundle")))
        return false;
    rest = rest.mid(1, rest.size() - 2); // the folders between apk/ and the file
    QString v;
    for (const QString &part : std::as_const(rest))
        v += v.isEmpty() ? part : part.left(1).toUpper() + part.mid(1);
    if (v.isEmpty())
        return false;
    *moduleDir = path.left(at);
    *variant = v;
    return true;
}

Report analyze(const Inputs &in)
{
    Report r;
    r.file = in.file;
    const QFileInfo fi(in.file);
    r.bundle = in.file.endsWith(QLatin1String(".aab"), Qt::CaseInsensitive);
    r.fileSize = fi.size();
    r.builtAt = fi.lastModified().toMSecsSinceEpoch();
    QFile f(in.file);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = tr("Cannot open %1").arg(QDir::toNativeSeparators(in.file));
        return r;
    }
    QList<ZipReader::Entry> entries;
    QString err;
    if (!ZipReader::list(&f, &entries, &err)) {
        r.error = err;
        return r;
    }

    QHash<QString, Row> cats, res, natives;
    const QStringList catOrder{QStringLiteral("code"), QStringLiteral("native"), QStringLiteral("resources"), QStringLiteral("assets"),
                               QStringLiteral("other"), QStringLiteral("metadata")};
    const QStringList catLabels{tr("Code (dex)"), tr("Native libraries"), tr("Resources"), tr("Assets"), tr("Other"),
                                tr("Bundle metadata (for Google Play, not installed)")};
    for (int i = 0; i < catOrder.size(); ++i) {
        Row c;
        c.key = catOrder.at(i);
        c.label = catLabels.at(i);
        cats.insert(c.key, c);
    }
    QList<ZipReader::Entry> dexEntries;
    QList<Row> all;
    qint64 dexSize = 0, dexRaw = 0;
    for (const ZipReader::Entry &e : std::as_const(entries)) {
        if (e.name.endsWith(QLatin1Char('/')))
            continue;
        QString sub;
        const QString cat = categoryOf(e.name, r.bundle, &sub);
        Row &c = cats[cat];
        c.size += e.compressedSize;
        c.raw += e.size;
        ++c.classes; // files in the category
        Row file;
        file.key = e.name;
        file.label = e.name;
        file.size = e.compressedSize;
        file.raw = e.size;
        all << file;
        if (cat == QLatin1String("code")) {
            dexEntries << e;
            dexSize += e.compressedSize;
            dexRaw += e.size;
        } else if (cat == QLatin1String("resources")) {
            const QString g = resourceGroup(sub);
            Row &rr = res[g];
            rr.key = g;
            rr.label = g;
            rr.size += e.compressedSize;
            rr.raw += e.size;
            ++rr.classes;
        } else if (cat == QLatin1String("native")) {
            // lib/<abi>/libx.so (APK) or base/lib/<abi>/libx.so (AAB)
            const QStringList parts = e.name.split(QLatin1Char('/'));
            const QString key = parts.size() >= 2 ? parts.at(parts.size() - 2) + QLatin1Char('/') + parts.last() : e.name;
            Row &n = natives[key];
            n.key = key;
            n.label = key;
            n.size += e.compressedSize;
            n.raw += e.size;
        }
    }
    for (const QString &k : catOrder)
        if (cats.value(k).raw > 0 || k == QLatin1String("code"))
            r.categories << cats.value(k);
    auto files = [](Row &x) {
        x.detail = x.classes == 1 ? tr("1 file") : tr("%1 files").arg(number(x.classes));
        x.classes = 0; // counted files here; classes is for libraries
    };
    for (Row &c : r.categories)
        files(c);
    r.resources = res.values();
    sortBySize(r.resources);
    for (Row &rr : r.resources)
        files(rr);
    r.natives = natives.values();
    sortBySize(r.natives);
    sortBySize(all);
    r.largest = all.mid(0, 30);
    r.dexFiles = int(dexEntries.size());

    // --- classes of the dex files, by library ---
    const QString mappingPath = in.moduleDir + QStringLiteral("/build/outputs/mapping/%1/mapping.txt").arg(in.variant);
    std::shared_ptr<const Retrace> mapping;
    QList<DexSize::Class> classes;
    bool sawMapId = false, mapIdMatches = false;
    if (QFileInfo(mappingPath).isFile())
        mapping = Retrace::load(mappingPath);
    for (const ZipReader::Entry &e : std::as_const(dexEntries)) {
        QByteArray dex;
        if (!ZipReader::read(&f, e, &dex))
            continue;
        if (mapping && !mapping->mapId().isEmpty()) {
            const int at = dex.indexOf("\"pg-map-id\":\"");
            if (at >= 0) {
                sawMapId = true;
                const QByteArray id = dex.mid(at + 13, mapping->mapId().size());
                if (QString::fromLatin1(id) == mapping->mapId())
                    mapIdMatches = true;
            }
        }
        classes += DexSize::classes(dex);
    }
    const bool useMapping = mapping && (!sawMapId || mapIdMatches);
    if (!mapping)
        r.mappingNote = tr("No mapping.txt for %1: class names as in the file").arg(in.variant);
    else if (!useMapping)
        r.mappingNote = tr("mapping.txt is from another build of %1: class names as in the file").arg(in.variant);
    else
        r.mappingNote = tr("Class names decoded with %1").arg(QDir::toNativeSeparators(QDir(in.moduleDir).relativeFilePath(mappingPath)));

    QList<Library> libs;
    QString lintFile = lintLibrariesFile(in.moduleDir, in.variant);
    QString listedFor = in.variant;
    if (lintFile.isEmpty()) {
        // A debug build: AGP writes the list for release builds (lint vital) and lint runs. Another variant's list has
        // the same libraries but for debugImplementation ones.
        lintFile = lintLibrariesFile(in.moduleDir, QString());
        if (!lintFile.isEmpty())
            listedFor = QFileInfo(lintFile).fileName().section(QStringLiteral("-artifact-libraries.xml"), 0, 0);
    }
    if (!lintFile.isEmpty())
        libs = librariesFromLintModel(lintFile);
    QSet<QString> known;
    for (const Library &l : std::as_const(libs))
        known.insert(l.key);
    for (const QString &coords : coordinatesFromSdkDependencies(in.moduleDir, listedFor)) {
        const QString key = keyOf(coords);
        if (known.contains(key))
            continue;
        Library l;
        l.key = key;
        l.label = key;
        l.version = coords.section(QLatin1Char(':'), 2, 2);
        bool aar = false;
        const QString file = cachedArtifact(in.gradleHome, coords, &aar);
        if (aar)
            l.aar = file;
        else if (!file.isEmpty())
            l.jars << file;
        libs << l;
        known.insert(key);
    }
    if (libs.isEmpty())
        r.librariesNote = tr("No list of the variant's libraries in the build folder (AGP writes it with each release build): classes grouped by "
                             "package");
    else if (listedFor != in.variant)
        r.librariesNote = tr("%1 libraries of %2 (AGP lists %3's only with a release build or a lint run)").arg(libs.size()).arg(listedFor, in.variant);
    else
        r.librariesNote = tr("%1 libraries of %2").arg(libs.size()).arg(in.variant);

    QHash<QString, int> libOfClass;      // original class name → index in libs
    QHash<QString, int> libOfNative;     // libfoo.so → index
    QHash<QString, QHash<int, int>> pkgVotes; // package → library → classes
    for (int i = 0; i < libs.size(); ++i) {
        Contents c;
        for (const QString &j : std::as_const(libs.at(i).jars)) {
            const Contents cj = contentsOf(j, false);
            c.classes += cj.classes;
        }
        if (!libs.at(i).aar.isEmpty()) {
            const Contents ca = contentsOf(libs.at(i).aar, true);
            c.classes += ca.classes;
            c.natives += ca.natives;
        }
        if (!libs.at(i).folder.isEmpty()) {
            QDirIterator it(libs.at(i).folder + QStringLiteral("/jni"), {QStringLiteral("*.so")}, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                c.natives << QFileInfo(it.next()).fileName();
        }
        for (const QString &cls : std::as_const(c.classes)) {
            libOfClass.insert(cls, i);
            ++pkgVotes[cls.section(QLatin1Char('.'), 0, -2)][i];
        }
        for (const QString &so : std::as_const(c.natives))
            libOfNative.insert(so, i);
    }

    QHash<QString, Row> byLib;
    auto rowFor = [&](const QString &key, const QString &label, const QString &version) -> Row & {
        Row &row = byLib[key];
        if (row.key.isEmpty()) {
            row.key = key;
            row.label = label;
            row.version = version;
        }
        return row;
    };
    const double dexRatio = dexRaw > 0 ? double(dexSize) / double(dexRaw) : 1.0;
    for (const DexSize::Class &c : std::as_const(classes)) {
        QString name = c.name;
        if (useMapping) {
            const QString orig = mapping->originalClass(name);
            if (!orig.isEmpty())
                name = orig;
        }
        int lib = libOfClass.value(name, -1);
        if (lib < 0)
            lib = libOfClass.value(outerClass(name), -1);
        if (lib < 0) {
            // A class R8 made from a library's (merged, outlined): the library most of its package's classes are in.
            const auto votes = pkgVotes.constFind(name.section(QLatin1Char('.'), 0, -2));
            if (votes != pkgVotes.constEnd()) {
                int best = -1, n = 0;
                for (auto v = votes->cbegin(); v != votes->cend(); ++v)
                    if (v.value() > n) {
                        best = v.key();
                        n = v.value();
                    }
                lib = best;
            }
        }
        Row *row = nullptr;
        if (lib >= 0) {
            row = &rowFor(libs.at(lib).key, libs.at(lib).label, libs.at(lib).version);
        } else {
            bool own = false;
            for (const QString &p : in.ownPackages)
                if (!p.isEmpty() && (name == p || name.startsWith(p + QLatin1Char('.'))))
                    own = true;
            if (own)
                row = &rowFor(QStringLiteral(":own"), tr("Your code"), QString());
            else {
                const QString pkg = packageGroup(name);
                row = pkg.isEmpty() ? &rowFor(QStringLiteral("pkg:"), tr("Classes without a package (renamed by R8)"), QString())
                                    : &rowFor(QStringLiteral("pkg:") + pkg, tr("%1.* (no library found)").arg(pkg), QString());
            }
        }
        row->raw += c.size;
        row->size += qint64(double(c.size) * dexRatio);
        ++row->classes;
        row->methods += c.methods;
        r.methods += c.methods;
        ++r.classes;
    }
    for (Row &n : r.natives) {
        const int lib = libOfNative.value(n.key.section(QLatin1Char('/'), -1), -1);
        if (lib < 0)
            continue;
        n.detail = libs.at(lib).label;
        Row &row = rowFor(libs.at(lib).key, libs.at(lib).label, libs.at(lib).version);
        row.size += n.size;
        row.raw += n.raw;
    }
    r.libraries = byLib.values();
    sortBySize(r.libraries);
    for (Row &l : r.libraries) {
        QStringList parts;
        if (!l.version.isEmpty())
            parts << l.version;
        if (l.classes)
            parts << (l.classes == 1 ? tr("1 class") : tr("%1 classes").arg(number(l.classes)))
                  << (l.methods == 1 ? tr("1 method") : tr("%1 methods").arg(number(l.methods)));
        l.detail = parts.join(QStringLiteral(" · "));
    }
    return r;
}

QJsonObject toJson(const Report &r)
{
    return QJsonObject{{QStringLiteral("file"), r.file},
                       {QStringLiteral("bundle"), r.bundle},
                       {QStringLiteral("fileSize"), double(r.fileSize)},
                       {QStringLiteral("builtAt"), double(r.builtAt)},
                       {QStringLiteral("dexFiles"), r.dexFiles},
                       {QStringLiteral("methods"), r.methods},
                       {QStringLiteral("classes"), r.classes},
                       {QStringLiteral("categories"), rowsToJson(r.categories)},
                       {QStringLiteral("libraries"), rowsToJson(r.libraries)},
                       {QStringLiteral("resources"), rowsToJson(r.resources)},
                       {QStringLiteral("natives"), rowsToJson(r.natives)},
                       {QStringLiteral("largest"), rowsToJson(r.largest)}};
}

Report fromJson(const QJsonObject &o)
{
    Report r;
    r.file = o.value(QLatin1String("file")).toString();
    r.bundle = o.value(QLatin1String("bundle")).toBool();
    r.fileSize = qint64(o.value(QLatin1String("fileSize")).toDouble());
    r.builtAt = qint64(o.value(QLatin1String("builtAt")).toDouble());
    r.dexFiles = o.value(QLatin1String("dexFiles")).toInt();
    r.methods = o.value(QLatin1String("methods")).toInt();
    r.classes = o.value(QLatin1String("classes")).toInt();
    r.categories = rowsFromJson(o.value(QLatin1String("categories")).toArray());
    r.libraries = rowsFromJson(o.value(QLatin1String("libraries")).toArray());
    r.resources = rowsFromJson(o.value(QLatin1String("resources")).toArray());
    r.natives = rowsFromJson(o.value(QLatin1String("natives")).toArray());
    r.largest = rowsFromJson(o.value(QLatin1String("largest")).toArray());
    return r;
}

QString storeKey(const QString &root, const QString &module, const QString &variant, bool bundle)
{
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha1).toHex().left(10));
    QString name = QStringLiteral("%1-%2-%3-%4-%5").arg(QFileInfo(root).fileName(), hash, module, variant, bundle ? QStringLiteral("aab") : QStringLiteral("apk"));
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("_"));
    return name;
}

Report rememberAndPrevious(const QString &key, const Report &report)
{
    const QString dir = AppPaths::cache(QStringLiteral("android/size"));
    QDir().mkpath(dir);
    const QString path = dir + QLatin1Char('/') + key + QStringLiteral(".json");
    QJsonObject store;
    QFile in(path);
    if (in.open(QIODevice::ReadOnly))
        store = QJsonDocument::fromJson(in.readAll()).object();
    in.close();
    const Report current = fromJson(store.value(QLatin1String("current")).toObject());
    const Report previous = fromJson(store.value(QLatin1String("previous")).toObject());
    const bool same = current.fileSize == report.fileSize && current.builtAt == report.builtAt;
    if (same)
        return previous; // the same build opened again
    if (current.fileSize > 0 && current.builtAt > report.builtAt)
        return Report(); // an older file than the newest one seen: no "previous" to compare with
    QJsonObject next{{QStringLiteral("current"), toJson(report)}};
    if (current.fileSize > 0)
        next.insert(QStringLiteral("previous"), toJson(current));
    QSaveFile out(path);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(next).toJson(QJsonDocument::Compact));
        out.commit();
    }
    return current;
}

QString markdown(const Report &r, const Report &prev)
{
    const bool diff = prev.fileSize > 0;
    QHash<QString, Row> before;
    for (const Row &x : prev.categories)
        before.insert(QStringLiteral("c:") + x.key, x);
    for (const Row &x : prev.libraries)
        before.insert(QStringLiteral("l:") + x.key, x);
    QString out = QStringLiteral("## %1\n\n").arg(QFileInfo(r.file).fileName());
    out += tr("**%1** in the file").arg(sizeText(r.fileSize));
    if (diff)
        out += QStringLiteral(" (%1 since the previous build)").arg(deltaText(r.fileSize - prev.fileSize));
    out += QStringLiteral(" · %1 classes · %2 methods in %3\n\n")
               .arg(number(r.classes), number(r.methods), r.dexFiles == 1 ? tr("1 dex file") : tr("%1 dex files").arg(r.dexFiles));
    auto table = [&](const QString &title, const QList<Row> &rows, const QString &prefix, int max, const QList<Row> &old) {
        out += QStringLiteral("| %1 | In file | Unpacked |%2\n|---|---:|---:|%3\n").arg(title, diff ? QStringLiteral(" Change |") : QString(),
                                                                                  diff ? QStringLiteral("---:|") : QString());
        for (int i = 0; i < rows.size() && i < max; ++i) {
            const Row &x = rows.at(i);
            out += QStringLiteral("| %1 | %2 | %3 |").arg(x.label + (x.version.isEmpty() ? QString() : QLatin1Char(' ') + x.version), sizeText(x.size),
                                                      sizeText(x.raw));
            if (diff) {
                const auto it = before.constFind(prefix + x.key);
                out += QLatin1Char(' ') + (it == before.constEnd() ? tr("new") : deltaText(x.size - it->size)) + QStringLiteral(" |");
            }
            out += QLatin1Char('\n');
        }
        if (diff) {
            QSet<QString> now;
            for (const Row &x : rows)
                now.insert(x.key);
            for (const Row &x : old)
                if (!now.contains(x.key))
                    out += QStringLiteral("| %1 | — | — | %2 |\n").arg(tr("%1 (removed)").arg(x.label), deltaText(-x.size));
        }
        out += QLatin1Char('\n');
    };
    table(tr("Category"), r.categories, QStringLiteral("c:"), 100, prev.categories);
    table(tr("Library"), r.libraries, QStringLiteral("l:"), 40, prev.libraries);
    return out;
}

} // namespace BuildSize
