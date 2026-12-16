#include "Suites.h"

#include "app/QodeFiles.h"
#include "lsp/JarSource.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <zlib.h>

// Library navigation (lsp/JarSource): kotlin-lsp answers Go to Definition on a JDK class (java.io.File) with
// "jrt:///<jdk home>!/java.base/java/io/File.class". The source comes from that JDK's src.zip, else from another JDK
// of the same major version next to it; without any, the status bar says what to install.

namespace {

// A zip with stored (uncompressed) entries, enough for ZipReader.
QByteArray storedZip(const QList<QPair<QString, QByteArray>> &files)
{
    QByteArray out, central;
    auto le16 = [](QByteArray &b, quint16 v) { b.append(char(v & 0xff)).append(char(v >> 8)); };
    auto le32 = [&](QByteArray &b, quint32 v) { le16(b, quint16(v & 0xffff)); le16(b, quint16(v >> 16)); };
    for (const auto &f : files) {
        const QByteArray name = f.first.toUtf8();
        const quint32 crc = quint32(crc32(0, reinterpret_cast<const Bytef *>(f.second.constData()), uInt(f.second.size())));
        const quint32 offset = quint32(out.size());
        le32(out, 0x04034b50); le16(out, 10); le16(out, 0); le16(out, 0); le16(out, 0); le16(out, 0);
        le32(out, crc); le32(out, quint32(f.second.size())); le32(out, quint32(f.second.size()));
        le16(out, quint16(name.size())); le16(out, 0);
        out += name;
        out += f.second;
        le32(central, 0x02014b50); le16(central, 20); le16(central, 10); le16(central, 0); le16(central, 0);
        le16(central, 0); le16(central, 0);
        le32(central, crc); le32(central, quint32(f.second.size())); le32(central, quint32(f.second.size()));
        le16(central, quint16(name.size())); le16(central, 0); le16(central, 0); le16(central, 0); le16(central, 0);
        le32(central, 0); le32(central, offset);
        central += name;
    }
    const quint32 start = quint32(out.size());
    out += central;
    le32(out, 0x06054b50); le16(out, 0); le16(out, 0);
    le16(out, quint16(files.size())); le16(out, quint16(files.size()));
    le32(out, quint32(central.size())); le32(out, start); le16(out, 0);
    return out;
}

const QByteArray kFileJava = "package java.io;\n"
                             "\n"
                             "/**\n"
                             " * An abstract representation of the class File and directory pathnames.\n"
                             " */\n"
                             "public class File implements Serializable, Comparable<File> {\n"
                             "    public File(String pathname) {\n"
                             "        this.path = pathname;\n"
                             "    }\n"
                             "\n"
                             "    public String getName() {\n"
                             "        return path;\n"
                             "    }\n"
                             "\n"
                             "    public boolean isFile() {\n"
                             "        return exists() && !isDirectory();\n"
                             "    }\n"
                             "\n"
                             "    public boolean exists() {\n"
                             "        return true;\n"
                             "    }\n"
                             "}\n";

// A JDK folder: `release` names its version; with `sources` a lib/src.zip holding java.base/java/io/File.java.
void makeJdk(const QString &home, const QString &version, bool sources)
{
    QDir().mkpath(home + QStringLiteral("/lib"));
    QFile release(home + QStringLiteral("/release"));
    QVERIFY(release.open(QIODevice::WriteOnly));
    release.write("IMPLEMENTOR=\"Test\"\nJAVA_VERSION=\"" + version.toUtf8() + "\"\n");
    release.close();
    if (sources) {
        QFile zip(home + QStringLiteral("/lib/src.zip"));
        QVERIFY(zip.open(QIODevice::WriteOnly));
        zip.write(storedZip({{QStringLiteral("java.base/java/io/File.java"), kFileJava}}));
    } else {
        // Ubuntu without openjdk-N-source: a link to a file that is not there.
        QFile::link(home + QStringLiteral("/../openjdk-missing/src.zip"), home + QStringLiteral("/lib/src.zip"));
    }
}

QString jrt(const QString &home, const QString &entry)
{
    return QStringLiteral("jrt://") + QString::fromLatin1(QUrl::toPercentEncoding(home, "/")) + QStringLiteral("!/") + entry;
}

QByteArray readAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

} // namespace

void TestLsp::jdkClassOpensFromSrcZip()
{
    QTemporaryDir tmp;
    const QString home = tmp.path() + QStringLiteral("/jvm/jdk-21");
    makeJdk(home, QStringLiteral("21.0.9"), true);
    const QString uri = jrt(home, QStringLiteral("java.base/java/io/File.class"));
    QVERIFY(JarSource::isJarUri(uri));
    const QString path = JarSource::extract(uri);
    QVERIFY2(!path.isEmpty(), qPrintable(JarSource::lastFailure()));
    QVERIFY(path.endsWith(QLatin1String("/File.java")));
    QCOMPARE(readAll(path), kFileJava);
    QVERIFY(JarSource::lastWasClass());
    QVERIFY(JarSource::isLibraryPath(path));
    // A nested class opens its outer class's file.
    QCOMPARE(JarSource::extract(jrt(home, QStringLiteral("java.base/java/io/File$TempDirectory.class"))), path);
}

void TestLsp::jdkSourcesFromAnotherJdkOfTheSameVersion()
{
    QTemporaryDir tmp;
    const QString jvm = tmp.path() + QStringLiteral("/jvm");
    makeJdk(jvm + QStringLiteral("/java-21-openjdk-amd64"), QStringLiteral("21.0.9"), false);
    makeJdk(jvm + QStringLiteral("/java-17-openjdk-amd64"), QStringLiteral("17.0.12"), true); // another version: not used
    const QString uri = jrt(jvm + QStringLiteral("/java-21-openjdk-amd64"), QStringLiteral("java.base/java/io/File.class"));
    QVERIFY(JarSource::extract(uri).isEmpty());
    makeJdk(jvm + QStringLiteral("/temurin-21"), QStringLiteral("21.0.4"), true);
    const QString path = JarSource::extract(uri);
    QVERIFY2(!path.isEmpty(), qPrintable(JarSource::lastFailure()));
    QCOMPARE(readAll(path), kFileJava);
}

void TestLsp::jdkWithoutSourcesSaysWhatToInstall()
{
    QTemporaryDir tmp;
    const QString home = tmp.path() + QStringLiteral("/jdk-21");
    makeJdk(home, QStringLiteral("21.0.9"), false);
    QString error;
    QVERIFY(JarSource::extract(jrt(home, QStringLiteral("java.base/java/io/File.class")), &error).isEmpty());
    QVERIFY2(JarSource::lastFailure().contains(QLatin1String("No JDK sources for File")), qPrintable(JarSource::lastFailure()));
    QVERIFY(JarSource::lastFailure().contains(QLatin1String("src.zip")));
    QCOMPARE(error, JarSource::lastFailure());
    QVERIFY(JarSource::lastMissingSourcesJar().isEmpty()); // no Gradle download offered for the JDK
    // Debian / Ubuntu's JDK path names the package to install.
    QVERIFY(JarSource::extract(QStringLiteral("jrt:///usr/lib/jvm/java-99-openjdk-amd64!/java.base/java/io/File.class")).isEmpty());
    QVERIFY2(JarSource::lastFailure().contains(QLatin1String("openjdk-99-source")), qPrintable(JarSource::lastFailure()));
}

void TestLsp::declarationFoundInJavaAndKotlin()
{
    QTemporaryDir tmp;
    const QString java = tmp.path() + QStringLiteral("/File.java");
    QFile f(java);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(kFileJava);
    f.close();
    using P = QPair<int, int>;
    QCOMPARE(JarSource::declarationIn(java, QStringLiteral("File")), P(5, 13)); // the class, not the doc comment
    QCOMPARE(JarSource::declarationIn(java, QStringLiteral("exists")), P(18, 19)); // the method, not the call on line 15
    QCOMPARE(JarSource::declarationIn(java, QStringLiteral("name")), P(10, 18));   // Kotlin's file.name -> getName()
    QCOMPARE(JarSource::declarationIn(java, QStringLiteral("isFile")), P(14, 19));
    QCOMPARE(JarSource::declarationIn(java, QStringLiteral("nothing")), P(-1, -1));

    const QString kt = tmp.path() + QStringLiteral("/Strings.kt");
    QFile k(kt);
    QVERIFY(k.open(QIODevice::WriteOnly));
    k.write("package kotlin.text\n\n/** fun trim is documented here */\npublic fun String.trim(): String = this\n\npublic data class Pair<A>(val first: A)\n");
    k.close();
    QCOMPARE(JarSource::declarationIn(kt, QStringLiteral("trim")), P(3, 18));
    QCOMPARE(JarSource::declarationIn(kt, QStringLiteral("Pair")), P(5, 18));
}

// Kotlin server indexes: found through the server logs under QODE's cache, and the unused ones removed (project gone,
// not opened for 60 days, or moved from the old JetBrains folder into QODE's own), never the open project's.
void TestLsp::kotlinIndexesFoundAndPruned()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString kept = tmp.filePath(QStringLiteral("kept")), gone = tmp.filePath(QStringLiteral("gone"));
    QVERIFY(QDir().mkpath(kept));
    const QString home = QodeFiles::kotlinIndexHome();
    QVERIFY(!home.isEmpty());
    QVERIFY(Platform::isUnder(home, AppPaths::cache()));
    auto makeIndex = [](const QString &dir) {
        QVERIFY(QDir().mkpath(dir + QStringLiteral("/index/kotlin-server/rocks")));
        QFile f(dir + QStringLiteral("/index/kotlin-server/rocks/000001.sst"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(4096, 'x'));
    };
    auto makeLog = [](const QString &key, const QString &project, const QStringList &indexes) {
        const QString logs = AppPaths::cache(QStringLiteral("lsp/kotlin/%1/system/log").arg(key));
        QVERIFY(QDir().mkpath(logs));
        QFile f(logs + QStringLiteral("/intellij-server.log"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("\"rootUri\": \"" + QUrl::fromLocalFile(project).toString().toUtf8() + "\",\n");
        for (const QString &i : indexes)
            f.write("INFO - Index directory: " + i.toUtf8() + "/index/kotlin-server\n");
    };
    const QString ws = home + QStringLiteral("/JetBrains/IntelliJServer/workspaces/");
    const QString oldWs = tmp.filePath(QStringLiteral("JetBrains/IntelliJServer/workspaces/"));
    const QString keptNew = ws + QStringLiteral("aaaa"), keptOld = oldWs + QStringLiteral("aaaa"), goneIdx = ws + QStringLiteral("bbbb");
    makeIndex(keptNew);
    makeIndex(keptOld);
    makeIndex(goneIdx);
    makeLog(QStringLiteral("k1"), kept, {keptOld, keptNew});
    makeLog(QStringLiteral("k2"), gone, {goneIdx});

    const QList<QodeFiles::KotlinIndex> all = QodeFiles::kotlinIndexes();
    QCOMPARE(all.size(), 3);
    for (const QodeFiles::KotlinIndex &i : all)
        QVERIFY2(i.lastUsed.secsTo(QDateTime::currentDateTime()) < 600, qPrintable(i.dir));
    int listed = 0;
    for (const QodeFiles::Item &item : QodeFiles::created(false))
        if (item.id.startsWith(QLatin1String("kotlin-index-"))) {
            ++listed;
            QVERIFY(!item.project.isEmpty());
        }
    QCOMPARE(listed, 3); // two share a hash: the ids still differ

    // The rule on its own: a missing project, age, and the open project.
    QodeFiles::KotlinIndex old{keptNew, kept, QString(), QDateTime::currentDateTime().addDays(-61)};
    const QDateTime now = QDateTime::currentDateTime();
    bool projectGone = true;
    QVERIFY(QodeFiles::kotlinIndexUnused(old, {}, 60, now, &projectGone));
    QVERIFY(!projectGone);
    QVERIFY(!QodeFiles::kotlinIndexUnused(old, {kept}, 60, now));
    old.lastUsed = now.addDays(-10);
    QVERIFY(!QodeFiles::kotlinIndexUnused(old, {}, 60, now));
    old.project = gone;
    QVERIFY(QodeFiles::kotlinIndexUnused(old, {}, 60, now, &projectGone));
    QVERIFY(projectGone);

    qint64 bytes = 0;
    QCOMPARE(QodeFiles::pruneKotlinIndexes({}, 60, &bytes), 2);
    QVERIFY(bytes >= 2 * 4096);
    QVERIFY(QFileInfo(keptNew).isDir());
    QVERIFY(!QFileInfo::exists(keptOld)); // moved into QODE's cache: the old one is not used again
    QVERIFY(!QFileInfo::exists(goneIdx));
    QVERIFY(!QFileInfo::exists(AppPaths::cache(QStringLiteral("lsp/kotlin/k2")))); // its server folder too
    QVERIFY(QFileInfo(AppPaths::cache(QStringLiteral("lsp/kotlin/k1"))).isDir());
    QCOMPARE(QodeFiles::kotlinIndexes().size(), 1);
    QVERIFY(Platform::removeTree(AppPaths::cache(QStringLiteral("lsp/kotlin/k1"))));
    QVERIFY(Platform::removeTree(home));
}
