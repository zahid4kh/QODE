#include "gradle/BuildDoctor.h"
#include "jvm/JvmTools.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace BuildDoctor {

namespace {

QString readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(f.readAll());
}

int lineAt(const QString &text, qsizetype offset)
{
    return int(QStringView(text).left(offset).count(QLatin1Char('\n'))) + 1;
}

QString seconds(qint64 ms)
{
    return ms < 1000 ? QStringLiteral("%1 ms").arg(ms) : QStringLiteral("%1 s").arg(QString::number(ms / 1000.0, 'f', ms < 10000 ? 1 : 0));
}

QString relative(const QString &root, const QString &path)
{
    return QDir(root).relativeFilePath(path);
}

// One logical line of a .properties file: its key, value and where it sits.
struct PropLine {
    QString key, value;
    int start = 0, end = 0; // [start, end) in the text, the line break excluded
    int line = 0;
};

QList<PropLine> parseProps(const QString &text)
{
    QList<PropLine> out;
    int pos = 0;
    int lineNo = 0;
    while (pos < text.size()) {
        int eol = int(text.indexOf(QLatin1Char('\n'), pos));
        if (eol < 0)
            eol = int(text.size());
        const int start = pos;
        ++lineNo;
        const int firstLine = lineNo;
        QString logical = text.mid(pos, eol - pos);
        if (logical.endsWith(QLatin1Char('\r')))
            logical.chop(1);
        // A line ending in an odd number of backslashes goes on.
        while (logical.endsWith(QLatin1Char('\\')) && eol < text.size()) {
            logical.chop(1);
            pos = eol + 1;
            eol = int(text.indexOf(QLatin1Char('\n'), pos));
            if (eol < 0)
                eol = int(text.size());
            ++lineNo;
            QString next = text.mid(pos, eol - pos);
            if (next.endsWith(QLatin1Char('\r')))
                next.chop(1);
            logical += next.trimmed();
        }
        int end = eol;
        if (end > start && text.at(end - 1) == QLatin1Char('\r'))
            --end;
        pos = eol + 1;
        const QString t = logical.trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1Char('#')) || t.startsWith(QLatin1Char('!')))
            continue;
        int sep = -1;
        for (int i = 0; i < t.size(); ++i) {
            const QChar c = t.at(i);
            if (c == QLatin1Char('\\')) {
                ++i;
                continue;
            }
            if (c == QLatin1Char('=') || c == QLatin1Char(':') || c.isSpace()) {
                sep = i;
                break;
            }
        }
        PropLine p;
        p.key = sep < 0 ? t : t.left(sep).trimmed();
        QString v = sep < 0 ? QString() : t.mid(sep + 1).trimmed();
        if (sep >= 0 && t.at(sep).isSpace() && (v.startsWith(QLatin1Char('=')) || v.startsWith(QLatin1Char(':'))))
            v = v.mid(1).trimmed();
        p.value = v;
        p.start = start;
        p.end = end;
        p.line = firstLine;
        out << p;
    }
    return out;
}

// The value Gradle uses: the user's gradle.properties wins over the project's.
struct Effective {
    QString value;
    bool set = false;
    bool fromUser = false;
    int line = 0;
};

Effective effective(const Inputs &in, const QString &key)
{
    Effective e;
    bool found = false;
    int line = 0;
    const QString user = property(in.userPropsText, key, &found, &line);
    if (found)
        return Effective{user, true, true, line};
    const QString project = property(in.propsText, key, &found, &line);
    if (found)
        return Effective{project, true, false, line};
    return e;
}

bool isTrue(const QString &v)
{
    return v.trimmed().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
}

// Annotation processors that have a KSP version, by Maven coordinates.
const QHash<QString, QString> &kspProcessors()
{
    static const QHash<QString, QString> map{
        {QStringLiteral("androidx.room:room-compiler"), QStringLiteral("Room (room-compiler with ksp)")},
        {QStringLiteral("com.google.dagger:hilt-compiler"), QStringLiteral("Hilt (Dagger 2.48 and newer run on KSP)")},
        {QStringLiteral("com.google.dagger:hilt-android-compiler"), QStringLiteral("Hilt (hilt-compiler with ksp, Dagger 2.48 and newer)")},
        {QStringLiteral("com.google.dagger:dagger-compiler"), QStringLiteral("Dagger (2.48 and newer run on KSP)")},
        {QStringLiteral("androidx.hilt:hilt-compiler"), QStringLiteral("AndroidX Hilt (hilt-compiler with ksp)")},
        {QStringLiteral("com.squareup.moshi:moshi-kotlin-codegen"), QStringLiteral("Moshi (moshi-kotlin-codegen with ksp)")},
        {QStringLiteral("com.github.bumptech.glide:compiler"), QStringLiteral("Glide (com.github.bumptech.glide:ksp)")},
    };
    return map;
}

// libs.versions.toml [libraries]: alias (normalised to dots) -> "group:name".
QHash<QString, QString> catalogLibraries(const QString &toml)
{
    QHash<QString, QString> out;
    bool inLibraries = false;
    static const QRegularExpression section(QStringLiteral(R"(^\s*\[([^\]]+)\])"));
    static const QRegularExpression entry(QStringLiteral(R"re(^\s*([A-Za-z0-9_.-]+)\s*=\s*(.*)$)re"));
    static const QRegularExpression module(QStringLiteral(R"re(module\s*=\s*"([^":]+:[^":]+)")re"));
    static const QRegularExpression group(QStringLiteral(R"re(group\s*=\s*"([^"]+)")re"));
    static const QRegularExpression name(QStringLiteral(R"re(name\s*=\s*"([^"]+)")re"));
    static const QRegularExpression plain(QStringLiteral(R"re(^"([^":]+:[^":]+)(?::[^"]*)?")re"));
    for (const QString &line : toml.split(QLatin1Char('\n'))) {
        const auto s = section.match(line);
        if (s.hasMatch()) {
            inLibraries = s.captured(1).trimmed() == QLatin1String("libraries");
            continue;
        }
        if (!inLibraries)
            continue;
        const auto e = entry.match(line);
        if (!e.hasMatch())
            continue;
        QString alias = e.captured(1);
        alias.replace(QLatin1Char('-'), QLatin1Char('.')).replace(QLatin1Char('_'), QLatin1Char('.'));
        const QString rhs = e.captured(2);
        QString coords;
        if (const auto m = module.match(rhs); m.hasMatch())
            coords = m.captured(1);
        else if (const auto g = group.match(rhs), n = name.match(rhs); g.hasMatch() && n.hasMatch())
            coords = g.captured(1) + QLatin1Char(':') + n.captured(1);
        else if (const auto p = plain.match(rhs.trimmed()); p.hasMatch())
            coords = p.captured(1);
        if (!coords.isEmpty())
            out.insert(alias, coords);
    }
    return out;
}

bool appliesKapt(const QString &text, int *line)
{
    static const QRegularExpression re(QStringLiteral(
        R"re(kotlin\s*\(\s*"kapt"\s*\)|\bid\s*\(?\s*["'](?:org\.jetbrains\.)?kotlin[-.]kapt["']|apply\s+plugin\s*:\s*["']kotlin-kapt["']|alias\s*\(\s*libs\.plugins\.[A-Za-z0-9_.]*kapt[A-Za-z0-9_.]*\s*\))re"));
    const auto m = re.match(text);
    if (m.hasMatch() && line)
        *line = lineAt(text, m.capturedStart());
    return m.hasMatch();
}

// Tasks that run on every invocation by design (install, deploy, clean …): not a missing up-to-date check.
bool runsByDesign(const QString &path)
{
    static const QRegularExpression re(QStringLiteral(
        R"(^(install|uninstall|clean|deploy|connected|device|publish|upload|run|signingReport|dependencies|dependencyInsight|wrapper|qodeDeploy|lint))"));
    return re.match(path.section(QLatin1Char(':'), -1)).hasMatch();
}

bool isCompile(const QString &path)
{
    const QString name = path.section(QLatin1Char(':'), -1);
    return name.startsWith(QLatin1String("compile")) && (name.contains(QLatin1String("Kotlin")) || name.contains(QLatin1String("Java")));
}

bool didWork(const QString &state)
{
    return state == QLatin1String("EXECUTED");
}

} // namespace

QString property(const QString &text, const QString &key, bool *found, int *line)
{
    if (found)
        *found = false;
    QString value;
    for (const PropLine &p : parseProps(text))
        if (p.key == key) {
            value = p.value;
            if (found)
                *found = true;
            if (line)
                *line = p.line;
        }
    return value;
}

Edit setProperty(const QString &text, const QString &key, const QString &value)
{
    const QList<PropLine> lines = parseProps(text);
    for (auto it = lines.crbegin(); it != lines.crend(); ++it)
        if (it->key == key)
            return Edit{it->start, it->end - it->start, key + QLatin1Char('=') + value};
    Edit e;
    e.start = int(text.size());
    e.text = (text.isEmpty() || text.endsWith(QLatin1Char('\n')) ? QString() : QStringLiteral("\n")) + key + QLatin1Char('=') + value + QLatin1Char('\n');
    return e;
}

int xmxMb(const QString &jvmArgs)
{
    static const QRegularExpression re(QStringLiteral(R"((?:^|\s)-Xmx(\d+)([kKmMgG]?)(?=\s|$))"));
    int mb = 0;
    auto it = re.globalMatch(jvmArgs);
    while (it.hasNext()) { // the last one wins, as for the JVM
        const auto m = it.next();
        const qint64 n = m.captured(1).toLongLong();
        const QString unit = m.captured(2).toLower();
        mb = unit == QLatin1String("g") ? int(n * 1024) : unit == QLatin1String("m") ? int(n) : unit == QLatin1String("k") ? int(n / 1024) : int(n / (1024 * 1024));
    }
    return mb;
}

QString withXmx(const QString &jvmArgs, int mb)
{
    const QString x = mb % 1024 == 0 ? QStringLiteral("-Xmx%1g").arg(mb / 1024) : QStringLiteral("-Xmx%1m").arg(mb);
    static const QRegularExpression re(QStringLiteral(R"((^|\s)-Xmx\d+[kKmMgG]?(?=\s|$))"));
    QString out = jvmArgs.trimmed();
    if (re.match(out).hasMatch()) {
        out.replace(re, QStringLiteral("\\1") + x);
        return out;
    }
    return out.isEmpty() ? x + QStringLiteral(" -Dfile.encoding=UTF-8") : x + QLatin1Char(' ') + out;
}

Inputs gather(const QString &root, const QString &gradleUserHome)
{
    Inputs in;
    in.root = root;
    in.propsFile = root + QStringLiteral("/gradle.properties");
    in.propsText = readFile(in.propsFile);
    in.userPropsFile = (gradleUserHome.isEmpty() ? QDir::homePath() + QStringLiteral("/.gradle") : gradleUserHome) + QStringLiteral("/gradle.properties");
    in.userPropsText = readFile(in.userPropsFile);
    in.gradleVersion = JvmTools::wrapperVersion(root).value;
    in.catalogText = readFile(root + QStringLiteral("/gradle/libs.versions.toml"));
    // The build's scripts: settings first, then every build file a few folders down (build output and caches skipped).
    for (const QString &name : {QStringLiteral("settings.gradle.kts"), QStringLiteral("settings.gradle")})
        if (QFileInfo::exists(root + QLatin1Char('/') + name)) {
            in.buildFiles << BuildFile{root + QLatin1Char('/') + name, readFile(root + QLatin1Char('/') + name)};
            break;
        }
    QDirIterator it(root, {QStringLiteral("build.gradle.kts"), QStringLiteral("build.gradle")}, QDir::Files, QDirIterator::Subdirectories);
    int modules = 0;
    static const QSet<QString> skip{QStringLiteral("build"), QStringLiteral(".gradle"), QStringLiteral(".git"), QStringLiteral("node_modules"),
                                    QStringLiteral(".idea"), QStringLiteral(".kotlin")};
    while (it.hasNext() && in.buildFiles.size() < 200) {
        const QString path = it.next();
        const QStringList parts = relative(root, path).split(QLatin1Char('/'));
        if (parts.size() > 5)
            continue;
        bool skipped = false;
        for (int i = 0; i + 1 < parts.size(); ++i)
            skipped = skipped || skip.contains(parts.at(i));
        if (skipped)
            continue;
        const QString text = readFile(path);
        in.buildFiles << BuildFile{path, text};
        if (!parts.contains(QLatin1String("buildSrc")) && !parts.contains(QLatin1String("build-logic")))
            ++modules;
        in.android = in.android || text.contains(QLatin1String("com.android.application")) || text.contains(QLatin1String("com.android.library"))
                     || text.contains(QLatin1String("android.application")) || text.contains(QLatin1String("android.library"));
    }
    // The modules: what settings includes (a folder with a build file the settings leave out is not part of the build), else the
    // build files found.
    int included = 0;
    if (!in.buildFiles.isEmpty() && QFileInfo(in.buildFiles.first().path).fileName().startsWith(QLatin1String("settings"))) {
        static const QRegularExpression include(QStringLiteral(R"re(\binclude\s*\(?((?:\s*["'][^"']+["']\s*,?)+))re"));
        static const QRegularExpression quoted(QStringLiteral(R"re(["']([^"']+)["'])re"));
        auto it = include.globalMatch(in.buildFiles.first().text);
        while (it.hasNext()) {
            auto q = quoted.globalMatch(it.next().captured(1));
            while (q.hasNext()) {
                q.next();
                ++included;
            }
        }
    }
    const bool rootBuild = QFileInfo::exists(root + QStringLiteral("/build.gradle.kts")) || QFileInfo::exists(root + QStringLiteral("/build.gradle"));
    in.modules = qMax(1, included > 0 ? included : modules - (rootBuild ? 1 : 0));
    in.history = GradleEvents::history(root);
    return in;
}

QList<Finding> examine(const Inputs &in)
{
    QList<Finding> out;
    auto where = [&](const Effective &e, const QString &key) {
        return e.fromUser ? QStringLiteral("%1 sets %2=%3, and the user's file wins over the project's").arg(in.userPropsFile, key, e.value)
                          : QString();
    };
    auto propFinding = [&](const QString &id, Finding::Level level, const QString &key, const QString &value, const QString &title,
                           const QString &detail) {
        const Effective e = effective(in, key);
        Finding f;
        f.id = id;
        f.level = level;
        f.title = title;
        f.detail = detail;
        if (e.fromUser) { // a project line would not help: the user's file is not QODE's to change
            f.detail += QLatin1Char(' ') + where(e, key) + QStringLiteral(": change it there.");
            f.file = in.userPropsFile;
            f.line = e.line;
        } else {
            f.property = key;
            f.value = value;
            f.file = in.propsFile;
            f.line = e.line;
        }
        out << f;
    };

    // The newest build with tasks, for the timings.
    const GradleEvents::Build *last = nullptr;
    for (auto it = in.history.crbegin(); it != in.history.crend(); ++it)
        if (it->tasks.size() >= 3) {
            last = &*it;
            break;
        }
    qint64 configMs = 0;
    if (last) {
        qint64 first = 0;
        for (const GradleEvents::Task &t : last->tasks)
            if (first == 0 || t.start < first)
                first = t.start;
        configMs = qMax<qint64>(0, first - last->start);
    }

    // The daemon.
    if (const Effective d = effective(in, QStringLiteral("org.gradle.daemon")); d.set && !isTrue(d.value))
        propFinding(QStringLiteral("daemon"), Finding::Warning, QStringLiteral("org.gradle.daemon"), QStringLiteral("true"),
                    QStringLiteral("The Gradle daemon is off"),
                    QStringLiteral("Every build starts a new JVM and loads Gradle and the plugins again, and nothing the JIT learned is kept."));

    // Configuration cache: stable from Gradle 8.1 (org.gradle.configuration-cache), before that the unsafe key from 6.6.
    if (!in.gradleVersion.isEmpty() && JvmTools::compareVersions(in.gradleVersion, QStringLiteral("6.6")) >= 0) {
        const bool stable = JvmTools::compareVersions(in.gradleVersion, QStringLiteral("8.1")) >= 0;
        const QString key = stable ? QStringLiteral("org.gradle.configuration-cache") : QStringLiteral("org.gradle.unsafe.configuration-cache");
        const Effective cc = effective(in, key);
        const Effective other = effective(in, stable ? QStringLiteral("org.gradle.unsafe.configuration-cache") : QStringLiteral("org.gradle.configuration-cache"));
        if (!isTrue(cc.value) && !isTrue(other.value)) {
            QString detail = QStringLiteral("Gradle runs the configuration phase (every build script) on each build; with the configuration cache it "
                                            "reuses the task graph when no build script changed, and runs tasks in parallel within a module.");
            if (configMs >= 1000)
                detail += QStringLiteral(" The last build spent %1 configuring before its first task.").arg(seconds(configMs));
            detail += QStringLiteral(" A plugin that does not support it makes the build fail with a report: then set it back to false, or add "
                                     "org.gradle.configuration-cache.problems=warn.");
            propFinding(QStringLiteral("configuration-cache"), configMs >= 3000 ? Finding::Warning : Finding::Tip, key, QStringLiteral("true"),
                        QStringLiteral("The configuration cache is off"), detail);
        }
    }

    // Build cache.
    if (!isTrue(effective(in, QStringLiteral("org.gradle.caching")).value))
        propFinding(QStringLiteral("build-cache"), Finding::Tip, QStringLiteral("org.gradle.caching"), QStringLiteral("true"),
                    QStringLiteral("The build cache is off"),
                    QStringLiteral("Task outputs are not reused from earlier builds: switching branches, a clean build or another variant "
                                   "compiles again what was compiled before. The cache lives in Gradle's user folder."));

    // Parallel project execution.
    if (in.modules > 1 && !isTrue(effective(in, QStringLiteral("org.gradle.parallel")).value))
        propFinding(QStringLiteral("parallel"), Finding::Tip, QStringLiteral("org.gradle.parallel"), QStringLiteral("true"),
                    QStringLiteral("Modules build one after another"),
                    QStringLiteral("The build has %1 modules; with parallel execution Gradle builds the ones that do not depend on each other "
                                   "at the same time.").arg(in.modules));

    // The daemon's heap.
    {
        const Effective jvm = effective(in, QStringLiteral("org.gradle.jvmargs"));
        const int mb = jvm.set ? xmxMb(jvm.value) : 0;
        const int want = in.android ? (in.modules >= 4 ? 4096 : 2048) : 1024;
        const int has = mb > 0 ? mb : 512; // Gradle's default
        if (has < want) {
            const QString detail = mb > 0 ? QStringLiteral("org.gradle.jvmargs gives the daemon %1 MB of heap.").arg(mb)
                                          : QStringLiteral("No -Xmx in org.gradle.jvmargs, so the daemon has Gradle's default of 512 MB.");
            propFinding(QStringLiteral("jvmargs"), in.android ? Finding::Warning : Finding::Tip, QStringLiteral("org.gradle.jvmargs"),
                        withXmx(jvm.value, want), QStringLiteral("The Gradle daemon has little memory"),
                        detail + QStringLiteral(" %1 builds then spend time collecting garbage, or the daemon is replaced mid-build; %2 MB is the "
                                                "usual size%3.")
                                     .arg(in.android ? QStringLiteral("Android") : QStringLiteral("Larger"))
                                     .arg(want)
                                     .arg(in.android ? QStringLiteral(" for an Android build of this size") : QString()));
        }
    }

    // Jetifier without the old support libraries.
    if (isTrue(effective(in, QStringLiteral("android.enableJetifier")).value)) {
        bool support = in.catalogText.contains(QLatin1String("com.android.support"));
        for (const BuildFile &b : in.buildFiles)
            support = support || b.text.contains(QLatin1String("com.android.support"));
        if (!support)
            propFinding(QStringLiteral("jetifier"), Finding::Tip, QStringLiteral("android.enableJetifier"), QStringLiteral("false"),
                        QStringLiteral("Jetifier rewrites libraries on every new dependency"),
                        QStringLiteral("No build file names the old com.android.support libraries Jetifier is for. A library that still "
                                       "depends on them would fail to build without it: then set it back to true."));
    }

    // Kotlin incremental compilation.
    if (const Effective inc = effective(in, QStringLiteral("kotlin.incremental")); inc.set && !isTrue(inc.value))
        propFinding(QStringLiteral("kotlin-incremental"), Finding::Warning, QStringLiteral("kotlin.incremental"), QStringLiteral("true"),
                    QStringLiteral("Kotlin compiles every file on every change"),
                    QStringLiteral("kotlin.incremental=false turns off incremental compilation: a one-line change recompiles the whole module."));

    // kapt where the processors have KSP versions.
    const QHash<QString, QString> catalog = catalogLibraries(in.catalogText);
    static const QRegularExpression kaptDep(QStringLiteral(R"re(\bkapt[A-Za-z]*\s*\(?\s*(?:platform\s*\(\s*)?(?:["']([^"':]+:[^"':]+)(?::[^"']*)?["']|libs\.([A-Za-z0-9_.]+)))re"));
    static const QRegularExpression dataBinding(QStringLiteral(R"((?:dataBinding\s*(?:=|\.enabled\s*=|\{[^}]*enabled\s*=?)\s*true|dataBinding\s+true))"));
    for (const BuildFile &b : in.buildFiles) {
        int pluginLine = 0;
        if (!appliesKapt(b.text, &pluginLine))
            continue;
        QStringList ksp, other;
        auto it = kaptDep.globalMatch(b.text);
        while (it.hasNext()) {
            const auto m = it.next();
            QString coords = m.captured(1);
            if (coords.isEmpty()) {
                QString alias = m.captured(2);
                alias.replace(QLatin1Char('_'), QLatin1Char('.'));
                coords = catalog.value(alias, QStringLiteral("libs.") + m.captured(2));
            }
            const QString name = kspProcessors().value(coords);
            if (!name.isEmpty()) {
                if (!ksp.contains(name))
                    ksp << name;
            } else if (!other.contains(coords)) {
                other << coords;
            }
        }
        const bool binding = dataBinding.match(b.text).hasMatch();
        const QString rel = relative(in.root, b.path);
        Finding f;
        f.id = QStringLiteral("kapt:") + rel;
        f.file = b.path;
        f.line = pluginLine;
        if (!ksp.isEmpty()) {
            f.level = Finding::Warning;
            f.title = QStringLiteral("kapt runs processors that KSP can run (%1)").arg(rel);
            f.detail = QStringLiteral("kapt first generates Java stubs of every Kotlin class, then runs the processors in javac: often the slowest "
                                      "part of a Kotlin build. KSP reads the Kotlin code directly. Here kapt runs: %1.")
                           .arg(ksp.join(QStringLiteral("; ")));
            if (!other.isEmpty())
                f.detail += QStringLiteral(" Without a known KSP version: %1 (kapt stays for those).").arg(other.join(QStringLiteral(", ")));
            if (binding)
                f.detail += QStringLiteral(" Data binding is on, and it needs kapt: kapt stays, but the processors above can still move.");
            f.prompt = QStringLiteral("In %1, move the annotation processors that have a KSP version (%2) from kapt to KSP: add the KSP Gradle plugin "
                                      "in the version that matches the project's Kotlin version (in the version catalog if the project has one), "
                                      "change their kapt(...) dependencies to ksp(...), move kapt { arguments } to ksp { arg(...) }, and remove the "
                                      "kapt plugin when nothing else uses it%3. Then check that the build compiles.")
                           .arg(rel, ksp.join(QStringLiteral(", ")), binding ? QStringLiteral(" (data binding is on: keep kapt for it)") : QString());
            out << f;
        } else if (!other.isEmpty() || !binding) {
            f.level = Finding::Info;
            f.title = QStringLiteral("kapt is applied (%1)").arg(rel);
            f.detail = other.isEmpty() ? QStringLiteral("The kapt plugin is applied but no kapt(...) dependency was found: if nothing uses it, removing it "
                                                        "saves its stub generation on every build.")
                                       : QStringLiteral("kapt runs %1; QODE knows no KSP version of these.").arg(other.join(QStringLiteral(", ")));
            out << f;
        }
    }

    // History: tasks that do work although the code did not change.
    if (in.history.size() < 2) {
        Finding f;
        f.id = QStringLiteral("history");
        f.level = Finding::Info;
        f.title = QStringLiteral("Build twice in QODE to see the task checks");
        f.detail = in.history.isEmpty()
                       ? QStringLiteral("QODE has not seen a Gradle build of this project yet (the builds QODE starts are recorded: Run, the Gradle "
                                        "panel's tasks, ▶ and Debug; not gradlew typed into the terminal). With two, it can name tasks that run again although nothing changed.")
                       : QStringLiteral("QODE has seen one build; a second (without changes) shows which tasks run again although nothing changed.");
        out << f;
    } else {
        QHash<QString, int> reruns;
        QHash<QString, qint64> rerunMs;
        int quietBuilds = 0;
        for (const GradleEvents::Build &b : in.history) {
            bool anyCompile = false, compiled = false;
            for (const GradleEvents::Task &t : b.tasks)
                if (isCompile(t.path)) {
                    anyCompile = true;
                    compiled = compiled || didWork(t.state);
                }
            if (!anyCompile || compiled)
                continue; // the code changed (or no compile task to tell)
            ++quietBuilds;
            for (const GradleEvents::Task &t : b.tasks)
                if (didWork(t.state) && t.ms() >= 100 && !runsByDesign(t.path)) {
                    reruns[t.path] += 1;
                    rerunMs[t.path] += t.ms();
                }
        }
        QStringList tasks;
        for (auto it = reruns.cbegin(); it != reruns.cend(); ++it)
            if (it.value() >= 2)
                tasks << it.key();
        std::sort(tasks.begin(), tasks.end(), [&](const QString &a, const QString &b) { return rerunMs.value(a) > rerunMs.value(b); });
        for (const QString &t : tasks.mid(0, 5)) {
            Finding f;
            f.id = QStringLiteral("rerun:") + t;
            f.level = Finding::Warning;
            f.title = QStringLiteral("%1 runs although nothing changed").arg(t);
            f.detail = QStringLiteral("It did work in %1 of the %2 builds where the compile tasks were up to date (%3 each on average). A task "
                                      "like that has an input that changes every build (a timestamp, a generated file, an absolute path), no "
                                      "declared outputs, or outputs.upToDateWhen { false }; a custom task needs @Input / @OutputFile "
                                      "declarations to be skipped.")
                           .arg(reruns.value(t))
                           .arg(quietBuilds)
                           .arg(seconds(rerunMs.value(t) / reruns.value(t)));
            f.prompt = QStringLiteral("The Gradle task %1 runs on every build although nothing changed (it is never UP-TO-DATE). Find where it is "
                                      "declared or configured in the build scripts and make it incremental: declare its inputs and outputs, and "
                                      "remove inputs that change every build. If it comes from a plugin, tell me which and what option controls it.")
                           .arg(t);
            out << f;
        }
    }

    // The slowest tasks of the newest build, and the configuration time.
    if (last) {
        QList<GradleEvents::Task> worked;
        qint64 total = 0;
        for (const GradleEvents::Task &t : last->tasks)
            if (didWork(t.state)) {
                worked << t;
                total += t.ms();
            }
        std::sort(worked.begin(), worked.end(), [](const GradleEvents::Task &a, const GradleEvents::Task &b) { return a.ms() > b.ms(); });
        QStringList lines;
        for (const GradleEvents::Task &t : worked.mid(0, 5))
            if (t.ms() >= 200)
                lines << QStringLiteral("%1 · %2%3").arg(t.path, seconds(t.ms()),
                                                         total > 0 ? QStringLiteral(" (%1% of task time)").arg(qRound(100.0 * double(t.ms()) / double(total))) : QString());
        const qint64 wall = last->end > last->start ? last->end - last->start : 0;
        if (!lines.isEmpty() || configMs >= 1000) {
            Finding f;
            f.id = QStringLiteral("slowest");
            f.level = Finding::Info;
            f.title = wall > 0 ? QStringLiteral("The newest build took %1").arg(seconds(wall)) : QStringLiteral("The newest build");
            QStringList parts;
            if (configMs >= 1000)
                parts << QStringLiteral("Configuration: %1 before the first task.").arg(seconds(configMs));
            if (!lines.isEmpty())
                parts << QStringLiteral("Slowest tasks:\n") + lines.join(QLatin1Char('\n'));
            f.detail = parts.join(QLatin1Char('\n'));
            out << f;
        }
    }

    if (std::none_of(out.cbegin(), out.cend(), [](const Finding &f) { return f.level != Finding::Info; })) {
        Finding f;
        f.id = QStringLiteral("ok");
        f.level = Finding::Info;
        f.title = QStringLiteral("Nothing to fix in the build setup");
        f.detail = QStringLiteral("Daemon, caches, parallel modules, the daemon's memory and the annotation processors look right.");
        out.prepend(f);
    }
    std::stable_sort(out.begin(), out.end(), [](const Finding &a, const Finding &b) { return a.level < b.level; });
    return out;
}

QString report(const QList<Finding> &findings, int builds)
{
    QStringList lines;
    for (const Finding &f : findings) {
        const QString level = f.level == Finding::Warning ? QStringLiteral("warning") : f.level == Finding::Tip ? QStringLiteral("tip") : QStringLiteral("info");
        QString line = QStringLiteral("[%1] %2 (id %3)").arg(level, f.title, f.id);
        if (!f.property.isEmpty())
            line += QStringLiteral(" · fix: %1=%2 in gradle.properties").arg(f.property, f.value);
        lines << line << QStringLiteral("  ") + QString(f.detail).replace(QLatin1Char('\n'), QStringLiteral("\n  "));
    }
    lines << QStringLiteral("(%1 recorded builds compared)").arg(builds);
    return lines.join(QLatin1Char('\n'));
}

} // namespace BuildDoctor
