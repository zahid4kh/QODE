// run_tests: runs the project's tests headless (the window picks the runner and the command: MainWindowIdeTests.cpp)
// and answers with the counts and each failure's test, file:line, message and the top of its trace, read from the
// runner's own results (JUnit XML of Gradle / Maven / pytest / vitest / ctest, jest's JSON) or its text (cargo test,
// unittest). The failures also go to Tasks > Problems. Scope "failed" runs again the tests the last call reported.
#include "AgentToolHelpers.h"

#include "ai/AiEnv.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QXmlStreamReader>

namespace agent {

namespace {
constexpr int kMaxFailures = 20;
constexpr int kTraceLines = 10;

struct Failure {
    QString id;      // what scope "failed" passes back to the runner
    QString test;    // shown
    QString path;    // absolute, "" = unknown
    int line = 0;
    int defLine = 0; // where the test is defined (pytest): used when the trace names no project line
    QString message, trace;
};

struct Outcome {
    int passed = 0, failed = 0, skipped = 0;
    bool parsed = false; // the runner's results were found
    QList<Failure> failures;
};

QString firstLines(const QString &text, int n)
{
    QStringList lines = text.trimmed().split(QLatin1Char('\n'));
    const int more = int(lines.size()) - n;
    if (more > 0) {
        lines = lines.mid(0, n);
        lines << QStringLiteral("… %1 more lines").arg(more);
    }
    return lines.join(QLatin1Char('\n'));
}

// "testAdd()" / "testAdd(int)[1]" → "testAdd": Gradle's JUnit 5 names, the form --tests takes.
QString jvmMethod(QString name)
{
    const int paren = name.indexOf(QLatin1Char('('));
    if (paren > 0)
        name.truncate(paren);
    return name;
}

void readJUnit(const QString &file, const QString &runner, const QString &root, Outcome *o)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    o->parsed = true;
    QXmlStreamReader xml(&f);
    QString cls, name, fileAttr;
    int lineAttr = -1;
    bool inCase = false, caseFailed = false, caseSkipped = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QLatin1String("testcase")) {
            inCase = true;
            caseFailed = caseSkipped = false;
            const QXmlStreamAttributes at = xml.attributes();
            cls = at.value(QLatin1String("classname")).toString();
            name = at.value(QLatin1String("name")).toString();
            fileAttr = at.value(QLatin1String("file")).toString();
            lineAttr = at.hasAttribute(QLatin1String("line")) ? at.value(QLatin1String("line")).toInt() : -1;
        } else if (xml.isStartElement() && inCase && (xml.name() == QLatin1String("failure") || xml.name() == QLatin1String("error"))) {
            caseFailed = true;
            Failure fl;
            const QString message = xml.attributes().value(QLatin1String("message")).toString();
            const QString text = xml.readElementText(QXmlStreamReader::IncludeChildElements);
            fl.message = message.isEmpty() ? text.trimmed().section(QLatin1Char('\n'), 0, 0) : message;
            fl.trace = text;
            if (runner == QLatin1String("jvm")) {
                fl.id = cls + QLatin1Char('.') + jvmMethod(name);
                fl.test = cls.section(QLatin1Char('.'), -1) + QLatin1Char('.') + name;
            } else if (runner == QLatin1String("pytest")) {
                // Node id: file::[Class::]name, the class being what classname has past the file's module.
                QString module = fileAttr;
                module.chop(3); // .py
                module.replace(QLatin1Char('/'), QLatin1Char('.'));
                const QString klass = cls.startsWith(module + QLatin1Char('.')) ? cls.mid(module.size() + 1) : QString();
                fl.id = fileAttr + (klass.isEmpty() ? QString() : QStringLiteral("::") + klass) + QStringLiteral("::") + name;
                fl.test = fl.id;
                if (!fileAttr.isEmpty()) {
                    fl.path = QDir(root).filePath(fileAttr);
                    fl.defLine = lineAttr >= 0 ? lineAttr + 1 : 0; // pytest's line is 0-based; the trace's assert line wins
                }
            } else if (runner == QLatin1String("vitest")) {
                fl.id = cls + QStringLiteral(" > ") + name;
                fl.test = fl.id;
            } else {
                fl.id = name;
                fl.test = cls.isEmpty() || cls == name ? name : cls + QLatin1Char('.') + name;
            }
            o->failures << fl;
        } else if (xml.isStartElement() && inCase && xml.name() == QLatin1String("skipped")) {
            caseSkipped = true;
        } else if (xml.isEndElement() && xml.name() == QLatin1String("testcase")) {
            inCase = false;
            if (caseFailed)
                ++o->failed;
            else if (caseSkipped)
                ++o->skipped;
            else
                ++o->passed;
        }
    }
}

void readJestJson(const QString &file, const QString &root, Outcome *o)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject doc = QJsonDocument::fromJson(f.readAll()).object();
    if (doc.isEmpty())
        return;
    o->parsed = true;
    o->passed = doc.value("numPassedTests").toInt();
    o->failed = doc.value("numFailedTests").toInt();
    o->skipped = doc.value("numPendingTests").toInt() + doc.value("numTodoTests").toInt();
    for (const QJsonValue &suite : doc.value("testResults").toArray()) {
        const QJsonObject s = suite.toObject();
        const QString path = s.value("name").toString(); // absolute
        const QString rel = QDir(root).relativeFilePath(path);
        const QJsonArray tests = s.value("assertionResults").toArray();
        if (tests.isEmpty() && s.value("status").toString() == QLatin1String("failed")) { // the file did not even load
            Failure fl;
            fl.id = rel;
            fl.test = rel;
            fl.path = path;
            fl.message = s.value("message").toString().trimmed().section(QLatin1Char('\n'), 0, 0);
            fl.trace = s.value("message").toString();
            o->failures << fl;
            ++o->failed;
            continue;
        }
        for (const QJsonValue &t : tests) {
            const QJsonObject a = t.toObject();
            if (a.value("status").toString() != QLatin1String("failed"))
                continue;
            Failure fl;
            fl.id = rel + QStringLiteral(" > ") + a.value("title").toString();
            fl.test = rel + QStringLiteral(" > ") + a.value("fullName").toString();
            fl.path = path;
            fl.line = a.value("location").toObject().value("line").toInt();
            QStringList messages;
            for (const QJsonValue &m : a.value("failureMessages").toArray())
                messages << m.toString();
            fl.trace = messages.join(QLatin1Char('\n'));
            fl.message = fl.trace.trimmed().section(QLatin1Char('\n'), 0, 0);
            o->failures << fl;
        }
    }
}

// cargo test: "test a::b ... FAILED", "---- a::b stdout ----" blocks with the panic, "test result: … N passed; M failed; K ignored".
void readCargo(const QString &text, const QString &root, Outcome *o)
{
    static const QRegularExpression result(QStringLiteral(R"(test result: \w+\. (\d+) passed; (\d+) failed; (\d+) ignored)"));
    auto it = result.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        o->parsed = true;
        o->passed += m.captured(1).toInt();
        o->failed += m.captured(2).toInt();
        o->skipped += m.captured(3).toInt();
    }
    static const QRegularExpression block(QStringLiteral(R"(^---- (\S+) stdout ----\n([\s\S]*?)(?=^---- |^failures:|^test result:|\z))"),
                                          QRegularExpression::MultilineOption);
    static const QRegularExpression panic(QStringLiteral(R"(panicked at (?:'([^']*)', )?([^\s:]+\.rs):(\d+):\d+:?\n?(.*))"));
    auto bt = block.globalMatch(text);
    while (bt.hasNext()) {
        const QRegularExpressionMatch m = bt.next();
        Failure fl;
        fl.id = m.captured(1);
        fl.test = fl.id;
        fl.trace = m.captured(2);
        const QRegularExpressionMatch p = panic.match(fl.trace);
        if (p.hasMatch()) {
            fl.path = QDir(root).filePath(p.captured(2));
            fl.line = p.captured(3).toInt();
            fl.message = p.captured(1).isEmpty() ? p.captured(4).trimmed() : p.captured(1);
        } else {
            fl.message = fl.trace.trimmed().section(QLatin1Char('\n'), 0, 0);
        }
        o->failures << fl;
    }
}

// unittest -v: "FAIL: test_x (pkg.mod.Class.test_x)" blocks between separator lines, "Ran N tests", "FAILED (failures=1, errors=2, skipped=3)".
void readUnittest(const QString &text, Outcome *o)
{
    static const QRegularExpression ran(QStringLiteral(R"(^Ran (\d+) tests?)"), QRegularExpression::MultilineOption);
    const QRegularExpressionMatch r = ran.match(text);
    if (!r.hasMatch())
        return;
    o->parsed = true;
    const int total = r.captured(1).toInt();
    static const QRegularExpression count(QStringLiteral(R"((failures|errors|skipped)=(\d+))"));
    auto it = count.globalMatch(text.mid(r.capturedEnd()));
    int bad = 0;
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        if (m.captured(1) == QLatin1String("skipped"))
            o->skipped = m.captured(2).toInt();
        else
            bad += m.captured(2).toInt();
    }
    o->failed = bad;
    o->passed = qMax(0, total - bad - o->skipped);
    static const QRegularExpression head(QStringLiteral(R"(^(?:FAIL|ERROR): (\w+) \(([\w.]+)\)\n-{20,}\n([\s\S]*?)(?=^={20,}|^-{20,}\nRan ))"),
                                         QRegularExpression::MultilineOption);
    static const QRegularExpression where(QStringLiteral(R"re(File "([^"]+)", line (\d+))re"));
    auto bt = head.globalMatch(text);
    while (bt.hasNext()) {
        const QRegularExpressionMatch m = bt.next();
        Failure fl;
        const QString dotted = m.captured(2);
        fl.id = dotted.endsWith(QLatin1Char('.') + m.captured(1)) ? dotted : dotted + QLatin1Char('.') + m.captured(1);
        fl.test = fl.id;
        fl.trace = m.captured(3);
        const QStringList lines = fl.trace.trimmed().split(QLatin1Char('\n'));
        fl.message = lines.isEmpty() ? QString() : lines.last().trimmed();
        auto wt = where.globalMatch(fl.trace); // the last frame in a project file is where it failed
        while (wt.hasNext()) {
            const QRegularExpressionMatch w = wt.next();
            fl.path = w.captured(1);
            fl.line = w.captured(2).toInt();
        }
        o->failures << fl;
    }
}
} // namespace

ToolResult AgentTools::runTests(const QJsonObject &a)
{
    if (!m_hooks.ide)
        return fail(QStringLiteral("the IDE cannot be controlled right now"));
    QString abs, err;
    if (!str(a, "path").trimmed().isEmpty() && !resolve(str(a, "path"), &abs, &err))
        return fail(err);
    QString scope = str(a, "scope").trimmed().toLower();
    if (scope.isEmpty())
        scope = QFileInfo(abs).isFile() ? QStringLiteral("file") : QStringLiteral("all");
    if (scope == QLatin1String("failed") && m_failedTests.isEmpty() && m_failedRunner != QLatin1String("ctest"))
        return fail(QStringLiteral("no failed tests from an earlier run_tests in this chat: use scope file or all"));
    const int timeoutSec = qBound(10, a.contains("timeout_seconds") ? a.value("timeout_seconds").toInt() : 300, 900);

    const QJsonObject plan = m_hooks.ide(QStringLiteral("test_command"), QJsonObject{{"path", abs}, {"name", str(a, "name")}, {"scope", scope},
                                                                                     {"failed", QJsonArray::fromStringList(m_failedTests)}});
    if (plan.contains("error"))
        return fail(plan.value("error").toString());
    const QString runner = plan.value("runner").toString();
    const QString command = plan.value("command").toString();
    const QString cwd = plan.value("cwd").toString(m_root);
    const QJsonObject where = plan.value("results").toObject();

    flushEdits();
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    Ran ran;
    QString startError;
    if (!runLine(command, cwd, timeoutSec, false, &ran, &startError))
        return fail(startError);
    if (m_cancelled)
        return fail(QStringLiteral("cancelled by the user"));

    // The results: files written by this run (older ones are another run's), or the runner's text.
    Outcome o;
    const QString kind = where.value("kind").toString();
    const QString text = Platform::decodeOutput(ran.out) + QLatin1Char('\n') + Platform::decodeOutput(ran.err);
    const QString junitRunner = runner == QLatin1String("gradle") || runner == QLatin1String("jvm") ? QStringLiteral("jvm") : runner;
    auto fresh = [started](const QString &f) { return QFileInfo(f).lastModified().toMSecsSinceEpoch() >= started - 2000; };
    if (kind == QLatin1String("junit")) {
        for (const QJsonValue &v : where.value("files").toArray())
            if (QFileInfo::exists(v.toString()) && fresh(v.toString()))
                readJUnit(v.toString(), junitRunner, cwd, &o);
        for (const QJsonValue &v : where.value("dirs").toArray()) {
            QDirIterator it(v.toString(), {QStringLiteral("*.xml")}, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString f = it.next();
                if (fresh(f))
                    readJUnit(f, junitRunner, cwd, &o);
            }
        }
    } else if (kind == QLatin1String("jest_json")) {
        for (const QJsonValue &v : where.value("files").toArray())
            if (fresh(v.toString()))
                readJestJson(v.toString(), cwd, &o);
    } else if (kind == QLatin1String("cargo_text")) {
        readCargo(text, cwd, &o);
    } else if (kind == QLatin1String("unittest_text")) {
        readUnittest(text, &o);
    }

    // Where each failure is: what the runner said, else the first frame of its trace in a project file.
    static const QRegularExpression location(QStringLiteral(R"((?:file://)?((?:[A-Za-z]:)?[\w./\\@+-]*[\w-]\.[A-Za-z]{1,6}):(\d+))"));
    static const QRegularExpression frame(QStringLiteral(R"(\(([\w$]+\.(?:java|kt|kts|groovy|scala)):(\d+)\))"));
    QHash<QString, QString> byName;
    bool namesBuilt = false;
    auto projectFile = [&](const QString &p) -> QString {
        if (p.isEmpty())
            return {};
        QString candidate = QFileInfo(p).isAbsolute() ? p : QDir(cwd).filePath(p);
        if (!QFileInfo(candidate).isFile() && !p.contains(QLatin1Char('/'))) {
            if (!namesBuilt) {
                for (const QString &f : indexedFiles())
                    byName.insert(QFileInfo(f).fileName(), byName.contains(QFileInfo(f).fileName()) ? QString() : f);
                namesBuilt = true;
            }
            candidate = byName.value(p);
        }
        candidate = QDir::cleanPath(candidate);
        if (candidate.isEmpty() || !QFileInfo(candidate).isFile() || !Platform::isUnder(candidate, m_root) || AiEnv::isSensitive(candidate))
            return {};
        static const QRegularExpression generated(QStringLiteral("(^|/)(node_modules|build|dist|target|\\.gradle|\\.venv|venv|site-packages)/"));
        return generated.match(relative(candidate)).hasMatch() ? QString() : candidate;
    };
    QJsonArray failures, problems;
    QStringList ids;
    for (Failure &f : o.failures) {
        f.path = projectFile(f.path);
        if (f.path.isEmpty() || f.line <= 0) {
            for (const QString &line : f.trace.split(QLatin1Char('\n'))) {
                QRegularExpressionMatch m = frame.match(line);
                if (!m.hasMatch())
                    m = location.match(line);
                if (!m.hasMatch())
                    continue;
                const QString p = projectFile(m.captured(1));
                if (!p.isEmpty()) {
                    f.path = p;
                    f.line = m.captured(2).toInt();
                    break;
                }
            }
        }
        if (f.line <= 0 && f.defLine > 0 && !f.path.isEmpty())
            f.line = f.defLine;
        if (!f.id.isEmpty())
            ids << f.id;
        if (failures.size() >= kMaxFailures)
            continue;
        QJsonObject j{{"test", f.test}, {"message", maskSecrets(f.message.left(500))}, {"trace", maskSecrets(firstLines(f.trace, kTraceLines))}};
        if (!f.path.isEmpty())
            j.insert("at", f.line > 0 ? QStringLiteral("%1:%2").arg(relative(f.path)).arg(f.line) : relative(f.path));
        failures.append(j);
        problems.append(QJsonObject{{"test", f.test}, {"path", f.path}, {"line", f.line}, {"message", maskSecrets(f.message.left(300))}});
    }
    m_hooks.ide(QStringLiteral("test_failures"), QJsonObject{{"failures", problems}});
    ids.removeDuplicates();
    m_failedTests = ids;
    m_failedRunner = runner;

    QJsonObject r{{"runner", runner}, {"command", command}, {"exit_code", ran.code}, {"seconds", ran.seconds}};
    if (!plan.value("note").toString().isEmpty())
        r.insert("note", plan.value("note").toString());
    if (ran.timedOut)
        r.insert("timed_out", QStringLiteral("killed after %1 s").arg(timeoutSec));
    QString summary;
    if (o.parsed) {
        r.insert("passed", o.passed);
        r.insert("failed", o.failed);
        r.insert("skipped", o.skipped);
        if (!failures.isEmpty())
            r.insert("failures", failures);
        if (o.failures.size() > failures.size())
            r.insert("more_failures", int(o.failures.size()) - int(failures.size()));
        QStringList parts{QStringLiteral("%1 passed").arg(o.passed)};
        if (o.failed)
            parts << QStringLiteral("%1 failed").arg(o.failed);
        if (o.skipped)
            parts << QStringLiteral("%1 skipped").arg(o.skipped);
        summary = parts.join(QStringLiteral(", "));
    }
    // No results, or failures the results do not explain (a compile error, a crash before the tests): the output's end.
    if (!o.parsed || (ran.code != 0 && o.failed == 0) || o.passed + o.failed + o.skipped == 0) {
        r.insert("output", maskSecrets(clipTail(ran.out + '\n' + ran.err, 6000)));
        if (!o.parsed || o.passed + o.failed + o.skipped == 0)
            r.insert("results", ran.code == 0 ? QStringLiteral("no test results were found; the output shows what ran")
                                              : QStringLiteral("no tests ran (the build or the runner failed: see output)"));
        if (summary.isEmpty() || o.passed + o.failed + o.skipped == 0)
            summary = ran.timedOut ? QStringLiteral("timed out") : QStringLiteral("exit code %1, no test results").arg(ran.code);
    }
    ToolResult out = success(r, summary);
    out.ok = ran.code == 0 && !ran.timedOut && o.failed == 0;
    return out;
}

void AgentTools::registerTestTools()
{
    add({"run_tests",
         "Run the project's tests and get the results: counts, and for each failure the test, file:line, message and the top of its trace. "
         "QODE picks the runner (Gradle / Maven, pytest or unittest in the project's venv, cargo test, vitest / jest, ctest) and reads its "
         "reports. Failures also show in the user's Problems list. Prefer it to run_command for tests. The user approves it.",
         withEnum(makeSchema({{"path", "string", "A test file, or a source file / folder whose tests to run. Default: the whole project.", false},
                              {"name", "string", "One test or a name filter (a method / function name, or Class.method).", false},
                              {"scope", "string", "file: the tests of path (default when path is a file); all: every test (default otherwise); "
                                                  "failed: those that failed in the last run_tests.", false},
                              {"timeout_seconds", "integer", "Kill after this many seconds. Default 300, max 900.", false}}),
                  "scope", {QStringLiteral("file"), QStringLiteral("all"), QStringLiteral("failed")}),
         Risk::Dangerous, [this](const QJsonObject &a) { return runTests(a); },
         [](const QJsonObject &a) {
             const QString scope = str(a, "scope");
             if (scope == QLatin1String("failed"))
                 return QStringLiteral("Run the failed tests again");
             QString what = str(a, "path").isEmpty() ? QStringLiteral("the tests") : QStringLiteral("the tests of %1").arg(str(a, "path"));
             if (!str(a, "name").isEmpty())
                 what += QStringLiteral(" matching %1").arg(str(a, "name"));
             return QStringLiteral("Run %1").arg(what);
         },
         [this](const QJsonObject &a) {
             // The command that will run, so the user approves what actually runs.
             QString abs, err;
             if (!str(a, "path").trimmed().isEmpty())
                 resolve(str(a, "path"), &abs, &err);
             QString scope = str(a, "scope");
             if (scope.isEmpty())
                 scope = QFileInfo(abs).isFile() ? QStringLiteral("file") : QStringLiteral("all");
             const QJsonObject plan = m_hooks.ide ? m_hooks.ide(QStringLiteral("test_command"),
                                                                QJsonObject{{"path", abs}, {"name", str(a, "name")}, {"scope", scope},
                                                                            {"failed", QJsonArray::fromStringList(m_failedTests)}})
                                                  : QJsonObject();
             if (plan.contains("error") || plan.value("command").toString().isEmpty())
                 return QStringLiteral("Run the project's tests");
             return QStringLiteral("Run in %1:\n\n%2").arg(QDir::toNativeSeparators(plan.value("cwd").toString()), plan.value("command").toString());
         }});
}

} // namespace agent
