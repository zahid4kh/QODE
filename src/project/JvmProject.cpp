#include "project/JvmProject.h"
#include "android/AndroidProject.h"
#include "android/AndroidRunner.h"
#include "android/AndroidSdk.h"
#include "platform/Platform.h"
#include "platform/AppPaths.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

namespace {

struct Main {
    QString cls;  // fully qualified class to start
    bool kotlin = false;
};

struct Module {
    QString dir;   // "" = the project root, else the folder name
    QString build; // text of build.gradle(.kts) / pom.xml
    bool kts = false;
    bool kotlin = false, compose = false, android = false, spring = false, quarkus = false, micronaut = false,
         ktor = false, appPlugin = false, javafx = false;
    QString mainClass; // declared in the build file
    QList<Main> mains; // found in the sources
};

QString readText(const QString &path, qint64 max = 256 * 1024)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.read(max));
}

QString shellQuote(const QString &s)
{
    QString q = s;
    q.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + q + QLatin1Char('\'');
}

bool has(const QString &text, const char *pattern, QRegularExpression::PatternOption o = QRegularExpression::NoPatternOption)
{
    return QRegularExpression(QLatin1String(pattern), o).match(text).hasMatch();
}

QString gradleFile(const QString &dir)
{
    for (const char *name : {"build.gradle.kts", "build.gradle"}) {
        const QString p = dir + QLatin1Char('/') + QLatin1String(name);
        if (QFileInfo::exists(p))
            return p;
    }
    return {};
}

// Finds `main` entry points under the usual source folders of the module.
QList<Main> scanMains(const QString &moduleDir)
{
    static const QRegularExpression javaMain(QStringLiteral(R"(\bstatic\s+void\s+main\s*\()"));
    static const QRegularExpression ktMain(QStringLiteral(R"(^[ \t]*(?:@JvmStatic\s+)?(?:suspend\s+)?fun\s+main\s*\()"),
                                           QRegularExpression::MultilineOption);
    static const QRegularExpression pkgRe(QStringLiteral(R"(^\s*package\s+([\w.]+))"), QRegularExpression::MultilineOption);
    static const QRegularExpression jvmName(QStringLiteral(R"re(@file:JvmName\(\s*"(\w+)"\s*\))re"));
    static const QRegularExpression objRe(QStringLiteral(R"(\b(?:object|class)\s+(\w+))"));

    QList<Main> out;
    int files = 0;
    for (const char *sub : {"src/main/java", "src/main/kotlin", "src/jvmMain/kotlin", "src/desktopMain/kotlin", "src/main"}) {
        const QString base = moduleDir + QLatin1Char('/') + QLatin1String(sub);
        if (!QFileInfo(base).isDir())
            continue;
        const bool wide = QLatin1String(sub) == QLatin1String("src/main");
        QDirIterator it(base, {QStringLiteral("*.java"), QStringLiteral("*.kt")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext() && files < 600) {
            const QString path = it.next();
            if (wide && (path.contains(QStringLiteral("/src/main/java/")) || path.contains(QStringLiteral("/src/main/kotlin/"))))
                continue; // already covered by the specific folder
            ++files;
            const QString text = readText(path, 128 * 1024);
            const bool kt = path.endsWith(QLatin1String(".kt"));
            const QRegularExpressionMatch m = (kt ? ktMain : javaMain).match(text);
            if (!m.hasMatch())
                continue;
            const QString pkg = pkgRe.match(text).captured(1);
            const QString stem = QFileInfo(path).completeBaseName();
            QString cls;
            if (!kt) {
                cls = stem;
            } else if (m.captured(0).contains(QStringLiteral("@JvmStatic"))) {
                // object Foo { @JvmStatic fun main } -> Foo
                const QString head = text.left(m.capturedStart());
                QRegularExpressionMatchIterator oi = objRe.globalMatch(head);
                QString last;
                while (oi.hasNext())
                    last = oi.next().captured(1);
                cls = last.isEmpty() ? stem : last;
            } else if (const QString jn = jvmName.match(text).captured(1); !jn.isEmpty()) {
                cls = jn;
            } else {
                cls = stem.left(1).toUpper() + stem.mid(1) + QStringLiteral("Kt");
            }
            out.append({pkg.isEmpty() ? cls : pkg + QLatin1Char('.') + cls, kt});
        }
    }
    return out;
}

void analyseGradle(Module &m)
{
    // Plugins declared `apply false` in a root build file only pin versions for the sub-modules.
    QString t = m.build;
    t.remove(QRegularExpression(QStringLiteral(R"(^.*apply\s+false.*$)"), QRegularExpression::MultilineOption));
    m.kotlin = has(t, R"(kotlin\s*\(|org\.jetbrains\.kotlin|kotlin-jvm|libs\.plugins\.kotlin|kotlin\("jvm"\)|kotlin-gradle-plugin)");
    m.compose = has(t, R"(compose\.desktop|org\.jetbrains\.compose|jetbrainsCompose|composeMultiplatform|compose\.multiplatform|libs\.plugins\.compose)")
                && has(t, R"(\bdesktop\b)");
    m.android = has(t, R"(com\.android\.application|android\.application|androidApplication)");
    m.spring = has(t, R"(org\.springframework\.boot|libs\.plugins\.spring[.]?boot|springBoot)");
    m.quarkus = has(t, R"(io\.quarkus)");
    m.micronaut = has(t, R"(io\.micronaut\.application)");
    m.ktor = has(t, R"(io\.ktor\.plugin|ktorLibs\.plugins\.ktor|libs\.plugins\.ktor)");
    m.javafx = has(t, R"(org\.openjfx\.javafxplugin)");
    m.appPlugin = has(t, R"re((id\s*\(\s*["']application["']\s*\)|^\s*`?application`?\s*$|apply\s+plugin:\s*["']application["']|\bapplication\s*\{))re",
                      QRegularExpression::MultilineOption)
                  || m.compose || m.javafx;
    static const QRegularExpression mc(QStringLiteral(R"re(mainClass(?:Name)?\s*(?:\.set\s*\(|=)\s*["']([\w.$]+)["'])re"));
    m.mainClass = mc.match(t).captured(1);
}

void analyseMaven(Module &m)
{
    const QString &t = m.build;
    m.kotlin = t.contains(QStringLiteral("kotlin-maven-plugin"));
    m.spring = t.contains(QStringLiteral("spring-boot-maven-plugin"));
    m.quarkus = t.contains(QStringLiteral("quarkus-maven-plugin"));
    m.javafx = t.contains(QStringLiteral("javafx-maven-plugin"));
    static const QRegularExpression mc(QStringLiteral(R"(<(?:exec\.mainClass|mainClass|start-class)>\s*([\w.$]+)\s*<)"));
    m.mainClass = mc.match(t).captured(1);
}

} // namespace

QString JvmProject::runMainInitScript()
{
    // Runs any main class of a module that has no `application` plugin (Java and Kotlin/JVM alike); lives in the
    // cache, so the project stays untouched.
    const QString dir = AppPaths::cache(QStringLiteral("run"));
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/run-main.init.gradle");
    const QByteArray body =
        "// Written by QODE: lets the Run button start a main class without the `application` plugin.\n"
        "allprojects { p ->\n"
        "    p.plugins.withId('java') {\n"
        "        if (p.findProperty('qode.main') != null && p.tasks.findByName('qodeRun') == null) {\n"
        "            p.tasks.register('qodeRun', JavaExec) {\n"
        "                group = 'application'\n"
        "                classpath = p.sourceSets.main.runtimeClasspath\n"
        "                mainClass = p.property('qode.main')\n"
        "                standardInput = System.in\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n";
    QFile cur(path);
    if (!cur.open(QIODevice::ReadOnly) || cur.readAll() != body) {
        cur.close();
        QSaveFile out(path);
        if (out.open(QIODevice::WriteOnly)) {
            out.write(body);
            out.commit();
        }
    }
    return path;
}

namespace {
// How a file of the project is built: Gradle or Maven, the command to call it, and the module (the direct sub-folder holding
// the file when it has a build file of its own, else "" for the root). `tool` is empty when there is no build.
struct BuildOf {
    bool gradle = false;
    QString tool, module;
};

BuildOf buildOf(const QString &root, const QString &file)
{
    BuildOf b;
    if (root.isEmpty() || !Platform::isUnder(file, root))
        return b;
    const bool wrapper = QFileInfo::exists(root + QStringLiteral("/gradlew"));
    b.gradle = wrapper || !gradleFile(root).isEmpty() || QFileInfo::exists(root + QStringLiteral("/settings.gradle.kts"))
               || QFileInfo::exists(root + QStringLiteral("/settings.gradle"));
    const bool maven = !b.gradle && QFileInfo::exists(root + QStringLiteral("/pom.xml"));
    if (!b.gradle && !maven)
        return b;
    const QString rel = file.mid(root.size() + 1);
    if (rel.contains(QLatin1Char('/'))) {
        const QString first = rel.section(QLatin1Char('/'), 0, 0);
        const QString dir = root + QLatin1Char('/') + first;
        if (b.gradle ? !gradleFile(dir).isEmpty() : QFileInfo::exists(dir + QStringLiteral("/pom.xml")))
            b.module = first;
    }
    if (b.gradle) {
        b.tool = Platform::wrapperCommand(root, QStringLiteral("gradlew"));
        if (b.tool.isEmpty())
            b.tool = QStringLiteral("gradle");
    } else {
        b.tool = Platform::wrapperCommand(root, QStringLiteral("mvnw"));
        if (b.tool.isEmpty())
            b.tool = QStringLiteral("mvn");
        if (!b.module.isEmpty())
            b.tool += QStringLiteral(" -f ") + shellQuote(b.module + QStringLiteral("/pom.xml"));
    }
    return b;
}
} // namespace

QString JvmProject::mainCommand(const QString &root, const QString &file, const QString &mainClass, const QStringList &initScripts)
{
    const BuildOf b = buildOf(root, file);
    if (b.tool.isEmpty())
        return {};
    const QString cls = mainClass.contains(QLatin1Char('$')) ? shellQuote(mainClass) : mainClass;
    if (b.gradle) {
        QString cmd = b.tool + QStringLiteral(" --console=plain");
        for (const QString &s : initScripts)
            cmd += QStringLiteral(" --init-script ") + shellQuote(s);
        cmd += QStringLiteral(" --init-script ") + shellQuote(runMainInitScript()) + QStringLiteral(" -Pqode.main=") + cls + QLatin1Char(' ')
               + (b.module.isEmpty() ? QString() : QLatin1Char(':') + b.module + QLatin1Char(':')) + QStringLiteral("qodeRun");
        return cmd;
    }
    return b.tool + QStringLiteral(" -q compile exec:java -Dexec.mainClass=") + cls;
}

QString JvmProject::testCommand(const QString &root, const QString &file, const QString &testClass, const QString &method,
                                const QStringList &initScripts, const QString &mavenDebugAgent)
{
    const BuildOf b = buildOf(root, file);
    if (b.tool.isEmpty() || testClass.isEmpty())
        return {};
    if (b.gradle) {
        // cleanTest: an up-to-date test task would otherwise run nothing (and a debugger would wait for nothing).
        const QString prefix = b.module.isEmpty() ? QString() : QLatin1Char(':') + b.module + QLatin1Char(':');
        QString cmd = b.tool + QStringLiteral(" --console=plain");
        for (const QString &s : initScripts)
            cmd += QStringLiteral(" --init-script ") + shellQuote(s);
        return cmd + QLatin1Char(' ') + prefix + QStringLiteral("cleanTest ") + prefix + QStringLiteral("test --tests ")
               + shellQuote(method.isEmpty() ? testClass : testClass + QLatin1Char('.') + method);
    }
    // Surefire forks the test JVM: maven.surefire.debug gives it the debugger option.
    QString cmd = b.tool + QStringLiteral(" test -Dsurefire.failIfNoSpecifiedTests=false -Dtest=")
                  + shellQuote(method.isEmpty() ? testClass : testClass + QLatin1Char('#') + method);
    if (!mavenDebugAgent.isEmpty())
        cmd += QStringLiteral(" -Dmaven.surefire.debug=") + shellQuote(mavenDebugAgent);
    return cmd;
}

QString JvmProject::testsCommand(const QString &root, const QString &file, const QStringList &filters, QString *moduleDir)
{
    const BuildOf b = buildOf(root, file.isEmpty() ? root + QStringLiteral("/build.file") : file);
    if (b.tool.isEmpty())
        return {};
    if (moduleDir)
        *moduleDir = b.module.isEmpty() ? root : root + QLatin1Char('/') + b.module;
    if (b.gradle) {
        const QString prefix = b.module.isEmpty() ? QString() : QLatin1Char(':') + b.module + QLatin1Char(':');
        QString cmd = b.tool + QStringLiteral(" --console=plain ") + prefix + QStringLiteral("cleanTest ") + prefix + QStringLiteral("test");
        for (const QString &f : filters)
            cmd += QStringLiteral(" --tests ") + shellQuote(f);
        return cmd;
    }
    QString cmd = b.tool + QStringLiteral(" test");
    if (!filters.isEmpty()) {
        QStringList tests;
        for (const QString &f : filters) {
            // Maven names a method Class#method; a filter's last part is a method when it starts with a lower-case letter.
            const QString last = f.section(QLatin1Char('.'), -1);
            tests << (f.contains(QLatin1Char('.')) && !last.isEmpty() && last.at(0).isLower() ? f.section(QLatin1Char('.'), 0, -2) + QLatin1Char('#') + last : f);
        }
        cmd += QStringLiteral(" -Dsurefire.failIfNoSpecifiedTests=false -Dtest=") + shellQuote(tests.join(QLatin1Char(',')));
    }
    return cmd;
}

JvmProject JvmProject::detect(const QString &root, const QString &androidVariant)
{
    JvmProject p;
    if (root.isEmpty())
        return p;

    const bool wrapper = QFileInfo::exists(root + QStringLiteral("/gradlew"));
    const bool gradle = wrapper || !gradleFile(root).isEmpty() || QFileInfo::exists(root + QStringLiteral("/settings.gradle.kts"))
                        || QFileInfo::exists(root + QStringLiteral("/settings.gradle"));
    const bool maven = !gradle && QFileInfo::exists(root + QStringLiteral("/pom.xml"));
    if (!gradle && !maven)
        return p;

    // Android modules (any kind): their mains are not desktop programs.
    const AndroidProject android = gradle ? AndroidProject::detect(root) : AndroidProject();
    auto isAndroidDir = [&android](const QString &abs) {
        for (const AndroidProject::Module &am : android.modules())
            if (Platform::samePath(am.dir, abs))
                return true;
        return false;
    };

    // The root and (multi-module builds, e.g. composeApp/, desktopApp/, app/) its direct sub-folders.
    QList<Module> modules;
    auto addModule = [&](const QString &dir) {
        const QString abs = dir.isEmpty() ? root : root + QLatin1Char('/') + dir;
        const QString f = gradle ? gradleFile(abs) : abs + QStringLiteral("/pom.xml");
        if (f.isEmpty() || !QFileInfo::exists(f))
            return;
        Module m;
        m.dir = dir;
        m.build = readText(f);
        m.kts = f.endsWith(QLatin1String(".kts"));
        gradle ? analyseGradle(m) : analyseMaven(m);
        if (isAndroidDir(abs)) {
            m.android = true; // covered by the Android configurations below (libraries too: nothing to run)
            modules.append(m);
            return;
        }
        m.mains = scanMains(abs);
        if (!m.kotlin && !m.mains.isEmpty())
            m.kotlin = m.mains.first().kotlin;
        modules.append(m);
    };
    addModule(QString());
    for (const QString &d : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (d.startsWith(QLatin1Char('.')) || d == QLatin1String("build") || d == QLatin1String("buildSrc") || d == QLatin1String("gradle")
            || d == QLatin1String("node_modules") || d == QLatin1String("target") || d == QLatin1String("src"))
            continue;
        addModule(d);
    }
    if (modules.isEmpty())
        return p;

    QString tool;
    if (gradle) {
        tool = Platform::wrapperCommand(root, QStringLiteral("gradlew"));
        if (tool.isEmpty())
            tool = QStringLiteral("gradle");
    } else {
        tool = Platform::wrapperCommand(root, QStringLiteral("mvnw"));
        if (tool.isEmpty())
            tool = QStringLiteral("mvn");
    }

    struct Scored { int score; Config c; QString kind; };
    QList<Scored> runs;
    QString initScript; // created lazily, only when a module needs it

    auto ensureInit = [&]() {
        if (initScript.isEmpty())
            initScript = runMainInitScript();
        return initScript;
    };

    auto kindOf = [&](const Module &m, const QString &framework) {
        QStringList parts;
        parts << (m.kotlin ? QStringLiteral("Kotlin") : QStringLiteral("Java"));
        parts << (gradle ? (m.kts ? QStringLiteral("Gradle (Kotlin DSL)") : QStringLiteral("Gradle (Groovy DSL)")) : QStringLiteral("Maven"));
        if (!framework.isEmpty())
            parts << framework;
        return parts.join(QStringLiteral(" · "));
    };

    for (const Module &m : modules) {
        const QString where = m.dir.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(m.dir);
        auto add = [&](int score, const QString &name, const QString &cmd, const QString &framework) {
            runs.append({score, {name + where, cmd, true}, kindOf(m, framework)});
        };
        if (gradle) {
            const QString pre = m.dir.isEmpty() ? QString() : QLatin1Char(':') + m.dir + QLatin1Char(':');
            const QString base = tool + QStringLiteral(" --console=plain ");
            if (m.android) {
                if (!android.isValid()) // a build file AndroidProject could not read
                    add(40, QStringLiteral("Install debug build on a device"), base + pre + QStringLiteral("installDebug"), QStringLiteral("Android"));
                continue;
            }
            if (m.compose) {
                add(100, QStringLiteral("Run Compose Desktop app"), tool + QLatin1Char(' ') + pre + QStringLiteral("run"), QStringLiteral("Compose Desktop"));
                // Compose 1.10+ bundles hot reload; the task needs the main class spelled out.
                if (!m.mainClass.isEmpty())
                    add(99, QStringLiteral("Run Compose Desktop app with hot reload"),
                        tool + QLatin1Char(' ') + (pre.isEmpty() ? QStringLiteral(":") : pre) + QStringLiteral("hotRun --mainClass ")
                            + (m.mainClass.contains(QLatin1Char('$')) ? shellQuote(m.mainClass) : m.mainClass) + QStringLiteral(" --auto"),
                        QStringLiteral("Compose Desktop"));
            } else if (m.spring) {
                add(90, QStringLiteral("Run Spring Boot app"), base + pre + QStringLiteral("bootRun"), QStringLiteral("Spring Boot"));
            } else if (m.quarkus) {
                add(90, QStringLiteral("Run Quarkus dev mode"), base + pre + QStringLiteral("quarkusDev"), QStringLiteral("Quarkus"));
            } else if (m.appPlugin && (!m.mainClass.isEmpty() || m.ktor || m.micronaut || m.mains.isEmpty())) {
                const QString fw = m.ktor ? QStringLiteral("Ktor") : m.micronaut ? QStringLiteral("Micronaut") : m.javafx ? QStringLiteral("JavaFX") : QString();
                add(80, QStringLiteral("Run application"), base + pre + QStringLiteral("run"), fw);
            } else if (!m.mains.isEmpty()) {
                // No `application` plugin (or no mainClass): run a found main through the init script.
                int n = 0;
                for (const Main &mn : m.mains) {
                    if (++n > 6)
                        break;
                    const QString simple = mn.cls.mid(mn.cls.lastIndexOf(QLatin1Char('.')) + 1);
                    add(60 - n, QStringLiteral("Run %1").arg(simple),
                        base + QStringLiteral("--init-script ") + shellQuote(ensureInit()) + QStringLiteral(" -Pqode.main=") + shellQuote(mn.cls)
                            + QLatin1Char(' ') + pre + QStringLiteral("qodeRun"),
                        QString());
                }
            }
        } else {
            const QString base = tool + (m.dir.isEmpty() ? QString() : QStringLiteral(" -f ") + shellQuote(m.dir + QStringLiteral("/pom.xml")));
            if (m.spring) {
                add(90, QStringLiteral("Run Spring Boot app"), base + QStringLiteral(" spring-boot:run"), QStringLiteral("Spring Boot"));
            } else if (m.quarkus) {
                add(90, QStringLiteral("Run Quarkus dev mode"), base + QStringLiteral(" quarkus:dev"), QStringLiteral("Quarkus"));
            } else if (m.javafx) {
                add(85, QStringLiteral("Run JavaFX app"), base + QStringLiteral(" javafx:run"), QStringLiteral("JavaFX"));
            } else if (!m.mainClass.isEmpty()) {
                add(80, QStringLiteral("Run %1").arg(m.mainClass.mid(m.mainClass.lastIndexOf(QLatin1Char('.')) + 1)),
                    base + QStringLiteral(" -q compile exec:java -Dexec.mainClass=") + shellQuote(m.mainClass), QString());
            } else {
                int n = 0;
                for (const Main &mn : m.mains) {
                    if (++n > 6)
                        break;
                    add(60 - n, QStringLiteral("Run %1").arg(mn.cls.mid(mn.cls.lastIndexOf(QLatin1Char('.')) + 1)),
                        base + QStringLiteral(" -q compile exec:java -Dexec.mainClass=") + shellQuote(mn.cls), QString());
                }
            }
        }
    }
    // Android application modules: install and start the launcher activity, install only, assemble / bundle / tests,
    // all for the chosen variant (a module without it uses its own first debug variant).
    QString variant;
    bool androidApps = false;
    if (android.isValid()) {
        variant = android.pickVariant(androidVariant);
        const QString adbFile = AndroidSdk::tool(AndroidSdk::root(root), QStringLiteral("adb"));
        const QString base = tool + QStringLiteral(" --console=plain ");
        int appModules = 0;
        for (const AndroidProject::Module &am : android.modules())
            appModules += am.isApp() ? 1 : 0;
        for (const AndroidProject::Module &am : android.modules()) {
            if (!am.isApp())
                continue;
            androidApps = true;
            QString v = variant;
            if (!am.variants().contains(v)) {
                const QStringList own = am.variants();
                v = own.value(0);
                for (const QString &o : own)
                    if (o.endsWith(QLatin1String("ebug"))) { // "debug" / "freeDebug"
                        v = o;
                        break;
                    }
            }
            Module info;
            info.build = readText(am.buildFile);
            info.kts = am.buildFile.endsWith(QLatin1String(".kts"));
            analyseGradle(info);
            if (!info.kotlin)
                info.kotlin = info.build.contains(QLatin1String("kotlin"));
            const QString pre = am.path == QLatin1String(":") ? QString() : am.path + QLatin1Char(':');
            const QString where = appModules > 1 || am.path != QLatin1String(":app") ? QStringLiteral(" (%1, %2)").arg(am.path, v)
                                                                                                    : QStringLiteral(" (%1)").arg(v);
            auto addAndroid = [&](int score, const QString &name, const QString &cmd) {
                runs.append({score, {name + where, cmd, true}, kindOf(info, QStringLiteral("Android"))});
            };
            // Built with assemble<Variant>, then installed for the current user only and started by QODE's qodeDeploy
            // task (Gradle's install<Variant> installs for every user: a work profile or Secure Folder gets a copy too).
            const AndroidProject::Activity *launcher = am.manifest.launcher();
            const QString appId = am.applicationIdOf(v);
            const AndroidProject::BuildType *bt = am.buildTypeOf(v);
            AndroidRunner::Options o;
            o.module = am.path;
            o.variant = v;
            o.adb = adbFile;
            o.apkDir = am.dir + QStringLiteral("/build/outputs/apk/")
                       + (bt ? (v.size() > bt->name.size() ? v.left(v.size() - bt->name.size()) + QLatin1Char('/') : QString()) + bt->name : v);
            auto deploy = [&](const AndroidRunner::Options &opts) {
                QStringList args;
                for (const QString &a : AndroidRunner::arguments(opts))
                    args << (a.contains(QLatin1Char(' ')) || a.contains(QLatin1Char('\'')) || a.contains(QLatin1Char('$')) || a.contains(QLatin1Char('/'))
                                 ? shellQuote(a)
                                 : a);
                return tool + QLatin1Char(' ') + args.join(QLatin1Char(' '));
            };
            if (launcher && !appId.isEmpty()) {
                AndroidRunner::Options run = o;
                run.component = appId + QLatin1Char('/') + launcher->name;
                addAndroid(97, QStringLiteral("Run the app"), deploy(run));
            }
            addAndroid(96, QStringLiteral("Install the app"), deploy(o));
            p.m_android = true;
        }
    }

    if (runs.isEmpty())
        return p;

    std::stable_sort(runs.begin(), runs.end(), [](const Scored &a, const Scored &b) { return a.score > b.score; });
    for (const Scored &s : runs)
        p.m_configs.append(s.c);
    p.m_kind = runs.first().kind;

    // Test / build helpers for the same build.
    if (androidApps) {
        const QString base = tool + QStringLiteral(" --console=plain ");
        // The release counterpart of the variant (freeStagingDebug → freeStagingRelease), for a build to publish.
        QString release;
        if (const AndroidProject::Module *main = android.mainModule()) {
            const AndroidProject::BuildType *bt = main->buildTypeOf(variant);
            const QString r = bt ? variant.left(variant.size() - bt->name.size()) + QStringLiteral("Release") : QString();
            release = r == QLatin1String("Release") ? QStringLiteral("release") : r;
            if (!main->variants().contains(release) || release == variant)
                release.clear();
        }
        p.m_configs.append({QStringLiteral("Assemble (%1)").arg(variant), base + AndroidProject::task(QStringLiteral("assemble"), variant), false});
        if (!release.isEmpty())
            p.m_configs.append({QStringLiteral("Assemble (%1)").arg(release), base + AndroidProject::task(QStringLiteral("assemble"), release), false});
        const QString bundled = release.isEmpty() ? variant : release; // a bundle is what Google Play takes: release
        p.m_configs.append({QStringLiteral("Bundle (%1)").arg(bundled), base + AndroidProject::task(QStringLiteral("bundle"), bundled), false});
        p.m_configs.append({QStringLiteral("Run unit tests (%1)").arg(variant),
                            base + AndroidProject::task(QStringLiteral("test"), variant, QStringLiteral("UnitTest")), false});
        p.m_configs.append({QStringLiteral("Run instrumented tests on a device (%1)").arg(variant),
                            base + AndroidProject::task(QStringLiteral("connected"), variant, QStringLiteral("AndroidTest")), false});
        p.m_configs.append({QStringLiteral("Uninstall the app (%1)").arg(variant), base + AndroidProject::task(QStringLiteral("uninstall"), variant), false});
        p.m_configs.append({QStringLiteral("Clean"), base + QStringLiteral("clean"), false});
    } else if (gradle) {
        p.m_configs.append({QStringLiteral("Run tests"), tool + QStringLiteral(" --console=plain test"), false});
        p.m_configs.append({QStringLiteral("Build"), tool + QStringLiteral(" --console=plain build"), false});
    } else {
        p.m_configs.append({QStringLiteral("Run tests"), tool + QStringLiteral(" test"), false});
        p.m_configs.append({QStringLiteral("Build"), tool + QStringLiteral(" clean package"), false});
    }
    p.m_valid = true;
    return p;
}
