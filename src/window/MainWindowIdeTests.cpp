// MainWindow's side of the chat's run_tests tool: which test runner the project has and the command that runs the
// asked tests headless (test_command), and the failures it found shown in Tasks > Problems (test_failures). The run
// itself and reading the results happen in AgentToolsTests.cpp. Results that a runner can write as a file (pytest,
// vitest and ctest JUnit XML, jest JSON) go to QODE's cache, never into the project; Gradle and Maven write their own
// reports into the build folders as on any build.
#include "MainWindow.h"

#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "project/JvmProject.h"
#include "project/ProjectManager.h"
#include "project/PythonEnv.h"
#include "project/PythonProject.h"
#include "jvm/JvmTools.h"
#include "tasks/TasksPanel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>

namespace {
QJsonObject error(const QString &message)
{
    return QJsonObject{{"error", message}};
}

QString quoted(const QString &s)
{
    return JvmTools::shellQuote(s);
}

// A results file of this project in QODE's cache (one per runner, replaced by each run).
QString resultsFile(const QString &root, const QString &name)
{
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
    const QString dir = AppPaths::cache(QStringLiteral("tests/") + hash);
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + name;
}

bool isJvm(const QString &p)
{
    return p.endsWith(QLatin1String(".java")) || p.endsWith(QLatin1String(".kt")) || p.endsWith(QLatin1String(".kts")) || p.endsWith(QLatin1String(".groovy"));
}

bool isJs(const QString &p)
{
    static const QRegularExpression re(QStringLiteral("\\.(?:[cm]?[jt]sx?|vue|svelte)$"));
    return re.match(p).hasMatch();
}

// "com.x.FooTest" for a Kotlin / Java file: its package and its name.
QString jvmClassOf(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QFileInfo(path).completeBaseName();
    static const QRegularExpression pkg(QStringLiteral("^\\s*package\\s+([\\w.]+)"), QRegularExpression::MultilineOption);
    const QRegularExpressionMatch m = pkg.match(QString::fromUtf8(f.read(64 * 1024)));
    const QString name = QFileInfo(path).completeBaseName();
    return m.hasMatch() ? m.captured(1) + QLatin1Char('.') + name : name;
}

// Python can import pytest (a venv's own, or the interpreter's).
bool hasPytest(const QString &root, const QString &python)
{
    const QString venv = PythonEnv::activeVenv(root);
    if (!venv.isEmpty() && !Platform::venvProgram(QDir(root).filePath(venv), QStringLiteral("pytest")).isEmpty())
        return true;
    QProcess p;
    p.setWorkingDirectory(root);
    Platform::setCommand(&p, python, {QStringLiteral("-c"), QStringLiteral("import pytest")});
    p.start();
    return p.waitForFinished(8000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

// The package manager of a JS project: from its lock file.
QString jsExec(const QString &dir)
{
    const QDir d(dir);
    if (d.exists(QStringLiteral("pnpm-lock.yaml")))
        return QStringLiteral("pnpm exec");
    if (d.exists(QStringLiteral("yarn.lock")))
        return QStringLiteral("yarn");
    if (d.exists(QStringLiteral("bun.lockb")) || d.exists(QStringLiteral("bun.lock")))
        return QStringLiteral("bunx");
    return QStringLiteral("npx --no-install");
}

QString jsRun(const QString &dir)
{
    const QDir d(dir);
    if (d.exists(QStringLiteral("pnpm-lock.yaml")))
        return QStringLiteral("pnpm");
    if (d.exists(QStringLiteral("yarn.lock")))
        return QStringLiteral("yarn");
    if (d.exists(QStringLiteral("bun.lockb")) || d.exists(QStringLiteral("bun.lock")))
        return QStringLiteral("bun");
    return QStringLiteral("npm");
}

// The nearest folder at or above `from` (inside root) that holds `name`.
QString folderWith(const QString &root, QString from, const QString &name)
{
    if (from.isEmpty())
        from = root;
    QFileInfo fi(from);
    QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    while (Platform::isUnder(dir, root) || Platform::samePath(dir, root)) {
        if (QFileInfo::exists(dir + QLatin1Char('/') + name))
            return dir;
        if (Platform::samePath(dir, root))
            break;
        dir = QFileInfo(dir).absolutePath();
    }
    return {};
}

// A CMake build folder with tests (CTestTestfile.cmake), at most two levels down.
QString ctestDir(const QString &root)
{
    for (const QString &d : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString dir = root + QLatin1Char('/') + d;
        if (QFileInfo::exists(dir + QStringLiteral("/CTestTestfile.cmake")))
            return dir;
        if (d == QLatin1String("out") || d.startsWith(QLatin1String("build")) || d.startsWith(QLatin1String("cmake-build")))
            for (const QString &sub : QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                if (QFileInfo::exists(dir + QLatin1Char('/') + sub + QStringLiteral("/CTestTestfile.cmake")))
                    return dir + QLatin1Char('/') + sub;
    }
    return {};
}
} // namespace

// args: path (absolute file or folder, "" = the project), name (a test or a filter), scope (file | all | failed), failed
// (the ids the last run_tests reported as failed, for scope "failed"). Answers runner, command, cwd and where the
// results are: results {kind: junit | jest_json | text, files (to read, newer than the run's start) or dirs (JUnit
// folders)}, plus a note for the model.
QJsonObject MainWindow::ideTestCommand(const QJsonObject &args)
{
    if (!m_projects->hasProject())
        return error(QStringLiteral("no project is open"));
    const QString root = m_projects->root();
    const QString path = args.value("path").toString();
    const QString name = args.value("name").toString().trimmed();
    const QString scope = args.value("scope").toString();
    QStringList failed;
    for (const QJsonValue &v : args.value("failed").toArray())
        failed << v.toString();
    const bool isFile = QFileInfo(path).isFile();

    // Which runner: the file's language first, then the project's build files.
    QString runner;
    const QString jsDir = folderWith(root, path, QStringLiteral("package.json"));
    if (isFile && isJvm(path))
        runner = QStringLiteral("jvm");
    else if (isFile && path.endsWith(QLatin1String(".py")))
        runner = QStringLiteral("python");
    else if (isFile && path.endsWith(QLatin1String(".rs")))
        runner = QStringLiteral("cargo");
    else if (isFile && isJs(path) && !jsDir.isEmpty())
        runner = QStringLiteral("js");
    else if (JvmTools::isJvmBuild(root))
        runner = QStringLiteral("jvm");
    else if (QFileInfo::exists(root + QStringLiteral("/Cargo.toml")))
        runner = QStringLiteral("cargo");
    else if (!jsDir.isEmpty())
        runner = QStringLiteral("js");
    else if (PythonProject::detect(root).isValid())
        runner = QStringLiteral("python");
    else if (!ctestDir(root).isEmpty())
        runner = QStringLiteral("ctest");
    if (runner.isEmpty())
        return error(QStringLiteral("no test runner found (Gradle / Maven, pytest / unittest, cargo, a package.json with vitest / jest, or a CMake "
                                    "build folder with tests): ask the user how the tests run, then use run_command"));

    QJsonObject out{{"runner", runner}, {"cwd", root}};
    auto results = [](const QString &kind, const QStringList &files, const QStringList &dirs = {}) {
        return QJsonObject{{"kind", kind}, {"files", QJsonArray::fromStringList(files)}, {"dirs", QJsonArray::fromStringList(dirs)}};
    };

    if (runner == QLatin1String("jvm")) {
        QStringList filters;
        if (scope == QLatin1String("failed")) {
            filters = failed;
        } else if (scope == QLatin1String("file") && isFile) {
            const QString cls = jvmClassOf(path);
            filters << (name.isEmpty() ? cls : name.contains(QLatin1Char('.')) ? name : cls + QLatin1Char('.') + name);
        } else if (!name.isEmpty()) {
            filters << (name.contains(QLatin1Char('*')) || name.contains(QLatin1Char('.')) ? name : QStringLiteral("*") + name);
        }
        QString moduleDir;
        const QString cmd = JvmProject::testsCommand(root, isFile ? path : QString(), filters, &moduleDir);
        if (cmd.isEmpty())
            return error(QStringLiteral("this Kotlin / Java code has no Gradle or Maven build; ask the user how its tests run"));
        // Every module's reports: a run at the root runs the tests of all of them.
        QStringList dirs;
        const QStringList bases = Platform::samePath(moduleDir, root) ? QStringList{root} + [&] {
            QStringList subs;
            for (const QString &d : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                if (!d.startsWith(QLatin1Char('.')) && d != QLatin1String("build") && d != QLatin1String("gradle"))
                    subs << root + QLatin1Char('/') + d;
            return subs;
        }() : QStringList{moduleDir};
        for (const QString &b : bases)
            for (const char *sub : {"build/test-results", "target/surefire-reports"})
                dirs << b + QLatin1Char('/') + QLatin1String(sub); // may not exist yet: written by this run
        out.insert("command", cmd);
        out.insert("results", results(QStringLiteral("junit"), {}, dirs));
        out.insert("ids", QStringLiteral("class.method (pass these back for scope failed)"));
        return out;
    }

    if (runner == QLatin1String("python")) {
        const PythonProject py = PythonProject::detect(root);
        const QString python = py.interpreter().isEmpty() ? Platform::pythonCommand() : py.interpreter();
        const QString rel = isFile || QFileInfo(path).isDir() ? QDir(root).relativeFilePath(path) : QString();
        if (hasPytest(root, python)) {
            const QString xml = resultsFile(root, QStringLiteral("pytest.xml"));
            QFile::remove(xml);
            QString cmd = quoted(python) + QStringLiteral(" -m pytest -q -p no:cacheprovider -o junit_family=xunit1 --junitxml=") + quoted(xml);
            if (scope == QLatin1String("failed")) {
                for (const QString &id : std::as_const(failed))
                    cmd += QLatin1Char(' ') + quoted(id);
            } else {
                if (scope == QLatin1String("file") && !rel.isEmpty())
                    cmd += QLatin1Char(' ') + quoted(name.isEmpty() || !isFile ? rel : rel + QStringLiteral("::") + name);
                if (!name.isEmpty() && !(scope == QLatin1String("file") && isFile))
                    cmd += QStringLiteral(" -k ") + quoted(name);
            }
            out.insert("runner", QStringLiteral("pytest"));
            out.insert("command", cmd);
            out.insert("results", results(QStringLiteral("junit"), {xml}));
            return out;
        }
        // unittest: dotted names (tests.test_calc.TestCalc.test_add), read from its verbose text.
        QString cmd = quoted(python) + QStringLiteral(" -m unittest -v");
        if (scope == QLatin1String("failed")) {
            for (const QString &id : std::as_const(failed))
                cmd += QLatin1Char(' ') + quoted(id);
        } else if (scope == QLatin1String("file") && isFile) {
            QString module = rel;
            module.chop(3);
            module.replace(QLatin1Char('/'), QLatin1Char('.'));
            cmd += QLatin1Char(' ') + quoted(name.isEmpty() ? module : module + QLatin1Char('.') + name);
        } else if (!name.isEmpty()) {
            cmd += QStringLiteral(" -k ") + quoted(name);
        }
        out.insert("runner", QStringLiteral("unittest"));
        out.insert("command", cmd);
        out.insert("results", results(QStringLiteral("unittest_text"), {}));
        return out;
    }

    if (runner == QLatin1String("cargo")) {
        const QString dir = folderWith(root, path, QStringLiteral("Cargo.toml"));
        QString cmd = QStringLiteral("cargo test --color never");
        const QString rel = isFile ? QDir(dir.isEmpty() ? root : dir).relativeFilePath(path) : QString();
        if (scope == QLatin1String("failed")) {
            cmd += QStringLiteral(" --");
            for (const QString &id : std::as_const(failed))
                cmd += QLatin1Char(' ') + quoted(id);
            cmd += QStringLiteral(" --exact");
        } else if (scope == QLatin1String("file") && rel.startsWith(QLatin1String("tests/"))) {
            cmd += QStringLiteral(" --test ") + quoted(QFileInfo(rel).completeBaseName());
            if (!name.isEmpty())
                cmd += QStringLiteral(" -- ") + quoted(name);
        } else if (!name.isEmpty()) {
            cmd += QStringLiteral(" -- ") + quoted(name);
        } else if (scope == QLatin1String("file") && isFile) {
            // A source file's unit tests: their paths start with the file's module ("calc::tests::…").
            const QString stem = QFileInfo(rel).completeBaseName();
            if (stem != QLatin1String("lib") && stem != QLatin1String("main") && stem != QLatin1String("mod"))
                cmd += QStringLiteral(" -- ") + quoted(stem + QStringLiteral("::"));
        }
        out.insert("cwd", dir.isEmpty() ? root : dir);
        out.insert("command", cmd);
        out.insert("results", results(QStringLiteral("cargo_text"), {}));
        return out;
    }

    if (runner == QLatin1String("js")) {
        QFile f(jsDir + QStringLiteral("/package.json"));
        QJsonObject pkg;
        if (f.open(QIODevice::ReadOnly))
            pkg = QJsonDocument::fromJson(f.readAll()).object();
        const QString script = pkg.value("scripts").toObject().value("test").toString();
        auto hasDep = [&pkg](const char *dep) {
            return pkg.value("devDependencies").toObject().contains(QLatin1String(dep)) || pkg.value("dependencies").toObject().contains(QLatin1String(dep));
        };
        const bool vitest = script.contains(QLatin1String("vitest")) || (!script.contains(QLatin1String("jest")) && hasDep("vitest"));
        const bool jest = !vitest && (script.contains(QLatin1String("jest")) || hasDep("jest"));
        const QString rel = isFile ? QDir(jsDir).relativeFilePath(path) : QString();
        out.insert("cwd", jsDir);
        if (vitest) {
            const QString xml = resultsFile(root, QStringLiteral("vitest.xml"));
            QFile::remove(xml);
            QString cmd = jsExec(jsDir) + QStringLiteral(" vitest run --reporter=default --reporter=junit --outputFile.junit=") + quoted(xml);
            if (scope == QLatin1String("failed")) {
                QStringList files, names;
                for (const QString &id : std::as_const(failed)) { // "file > suite > test"
                    files << id.section(QStringLiteral(" > "), 0, 0);
                    names << QRegularExpression::escape(id.section(QStringLiteral(" > "), -1));
                }
                files.removeDuplicates();
                for (const QString &fl : std::as_const(files))
                    cmd += QLatin1Char(' ') + quoted(fl);
                if (!names.isEmpty())
                    cmd += QStringLiteral(" -t ") + quoted(names.join(QLatin1Char('|')));
            } else {
                if (scope == QLatin1String("file") && !rel.isEmpty())
                    cmd += QLatin1Char(' ') + quoted(rel);
                if (!name.isEmpty())
                    cmd += QStringLiteral(" -t ") + quoted(name);
            }
            out.insert("runner", QStringLiteral("vitest"));
            out.insert("command", cmd);
            out.insert("results", results(QStringLiteral("junit"), {xml}));
            return out;
        }
        if (jest) {
            const QString json = resultsFile(root, QStringLiteral("jest.json"));
            QFile::remove(json);
            QString cmd = jsExec(jsDir) + QStringLiteral(" jest --ci --testLocationInResults --json --outputFile=") + quoted(json);
            if (scope == QLatin1String("failed")) {
                QStringList files, names;
                for (const QString &id : std::as_const(failed)) {
                    files << id.section(QStringLiteral(" > "), 0, 0);
                    names << QRegularExpression::escape(id.section(QStringLiteral(" > "), -1));
                }
                files.removeDuplicates();
                for (const QString &fl : std::as_const(files))
                    cmd += QLatin1Char(' ') + quoted(fl);
                if (!names.isEmpty())
                    cmd += QStringLiteral(" -t ") + quoted(names.join(QLatin1Char('|')));
            } else {
                if (scope == QLatin1String("file") && !rel.isEmpty())
                    cmd += QLatin1Char(' ') + quoted(rel);
                if (!name.isEmpty())
                    cmd += QStringLiteral(" -t ") + quoted(name);
            }
            out.insert("runner", QStringLiteral("jest"));
            out.insert("command", cmd);
            out.insert("results", results(QStringLiteral("jest_json"), {json}));
            return out;
        }
        if (script.isEmpty())
            return error(QStringLiteral("package.json has no test script and no vitest / jest; ask the user how the tests run"));
        out.insert("runner", QStringLiteral("npm test"));
        out.insert("command", jsRun(jsDir) + QStringLiteral(" test"));
        out.insert("results", results(QStringLiteral("text"), {}));
        out.insert("note", QStringLiteral("the test script is neither vitest nor jest: only its exit code and output are known, and name / scope do not apply"));
        return out;
    }

    // ctest: runs what the CMake build already built.
    const QString dir = ctestDir(root);
    const QString xml = resultsFile(root, QStringLiteral("ctest.xml"));
    QFile::remove(xml);
    QString cmd = QStringLiteral("ctest --test-dir ") + quoted(dir) + QStringLiteral(" --output-on-failure --output-junit ") + quoted(xml);
    if (scope == QLatin1String("failed"))
        cmd += QStringLiteral(" --rerun-failed");
    else if (!name.isEmpty())
        cmd += QStringLiteral(" -R ") + quoted(name);
    out.insert("command", cmd);
    out.insert("results", results(QStringLiteral("junit"), {xml}));
    out.insert("note", QStringLiteral("ctest runs the tests as last built: build first (cmake --build) after changing code"));
    return out;
}

// args: failures [{test, path (absolute), line, message}]: Tasks > Problems shows them (replacing the last run's).
QJsonObject MainWindow::ideTestFailures(const QJsonObject &args)
{
    if (!m_testProblems)
        m_testProblems = new QObject(this);
    m_tasks->clearProblems(m_testProblems);
    QList<BuildProblem> problems;
    for (const QJsonValue &v : args.value("failures").toArray()) {
        const QJsonObject o = v.toObject();
        const QString path = o.value("path").toString();
        if (path.isEmpty() || !QFileInfo(path).isFile())
            continue;
        BuildProblem p;
        p.path = path;
        p.line = o.value("line").toInt();
        p.message = QStringLiteral("test %1 failed: %2").arg(o.value("test").toString(), o.value("message").toString().section(QLatin1Char('\n'), 0, 0));
        p.code = QStringLiteral("test");
        problems << p;
    }
    if (!problems.isEmpty())
        m_tasks->addProblems(m_testProblems, problems);
    return QJsonObject{{"shown", int(problems.size())}};
}
