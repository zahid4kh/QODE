#include "gradle/GradleEvents.h"
#include "platform/AppPaths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

namespace GradleEvents {

namespace {

QString cacheDir()
{
    const QString dir = AppPaths::cache(QStringLiteral("gradle"));
    QDir().mkpath(dir);
    return dir;
}

QString hashOf(const QString &root)
{
    return QString::fromLatin1(QCryptographicHash::hash(QDir::cleanPath(root).toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
}

QString groovyString(QString s)
{
    s.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('\''), QStringLiteral("\\'"));
    return QLatin1Char('\'') + s + QLatin1Char('\'');
}

} // namespace

bool Build::failed() const
{
    for (const Task &t : tasks)
        if (t.state == QLatin1String("FAILED"))
            return true;
    return false;
}

QString eventsFile(const QString &root)
{
    return cacheDir() + QStringLiteral("/events-") + hashOf(root) + QStringLiteral(".log");
}

QString historyFile(const QString &root)
{
    return cacheDir() + QStringLiteral("/history-") + hashOf(root) + QStringLiteral(".log");
}

QList<Build> history(const QString &root, int max)
{
    QFile f(historyFile(root));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const qint64 size = f.size();
    QList<Build> builds = parseAll(QString::fromUtf8(f.readAll()));
    f.close();
    // A build's included builds (buildSrc, build-logic) run the init script too: their "start" lines alone are no build.
    builds.erase(std::remove_if(builds.begin(), builds.end(), [](const Build &b) { return b.tasks.isEmpty(); }), builds.end());
    if (builds.size() > max)
        builds = builds.mid(builds.size() - max);
    // Rewritten with just these once it has grown, unless a build is still writing to it.
    if (size > 256 * 1024 && !builds.isEmpty() && builds.last().end != 0) {
        QString text;
        for (const Build &b : std::as_const(builds)) {
            text += QStringLiteral("start\t%1\n").arg(b.start);
            for (const Task &t : b.tasks)
                text += QStringLiteral("task\t%1\t%2\t%3\t%4\t%5\n").arg(t.path, t.state).arg(t.start).arg(t.end).arg(t.detail);
            text += QStringLiteral("end\t%1\n").arg(b.end);
        }
        QSaveFile out(historyFile(root));
        if (out.open(QIODevice::WriteOnly)) {
            out.write(text.toUtf8());
            out.commit();
        }
    }
    return builds;
}

QString initScript(const QString &root)
{
    const QString path = cacheDir() + QStringLiteral("/events-") + hashOf(root) + QStringLiteral(".init.gradle");
    const QByteArray body = QStringLiteral(
        "// Written by QODE: records the result and time of each task for the Gradle panel's Build tab. The project is untouched.\n"
        "import org.gradle.api.services.BuildService\n"
        "import org.gradle.api.services.BuildServiceParameters\n"
        "import org.gradle.build.event.BuildEventsListenerRegistry\n"
        "import org.gradle.tooling.events.FinishEvent\n"
        "import org.gradle.tooling.events.OperationCompletionListener\n"
        "import org.gradle.tooling.events.task.TaskFailureResult\n"
        "import org.gradle.tooling.events.task.TaskFinishEvent\n"
        "import org.gradle.tooling.events.task.TaskSkippedResult\n"
        "import org.gradle.tooling.events.task.TaskSuccessResult\n"
        "\n"
        "abstract class QodeTaskEvents implements BuildService<QodeTaskEvents.Params>, OperationCompletionListener, AutoCloseable {\n"
        "    interface Params extends BuildServiceParameters {\n"
        "        Property<String> getFile()\n"
        "        Property<String> getHistory()\n"
        "    }\n"
        "    void write(String line) {\n"
        "        new File(parameters.file.get()) << line\n"
        "        new File(parameters.history.get()) << line\n"
        "    }\n"
        "    void onFinish(FinishEvent event) {\n"
        "        if (!(event instanceof TaskFinishEvent)) return\n"
        "        def r = event.result\n"
        "        String state = 'EXECUTED'\n"
        "        String detail = ''\n"
        "        if (r instanceof TaskSkippedResult) { state = 'SKIPPED'; detail = r.skipMessage ?: '' }\n"
        "        else if (r instanceof TaskFailureResult) { state = 'FAILED'; detail = r.failures.collect { it.message ?: '' }.join(' | ') }\n"
        "        else if (r instanceof TaskSuccessResult) { state = r.fromCache ? 'FROM-CACHE' : r.upToDate ? 'UP-TO-DATE' : 'EXECUTED' }\n"
        "        detail = detail.replace('\\n', ' ').replace('\\t', ' ')\n"
        "        write(\"task\\t${event.descriptor.taskPath}\\t${state}\\t${r.startTime}\\t${r.endTime}\\t${detail}\\n\")\n"
        "    }\n"
        "    void close() {\n"
        "        write(\"end\\t${System.currentTimeMillis()}\\n\")\n"
        "    }\n"
        "}\n"
        "\n"
        "def qodeEvents = %1\n"
        "def qodeHistory = %2\n"
        "new File(qodeEvents).text = \"start\\t${System.currentTimeMillis()}\\n\"\n"
        "new File(qodeHistory) << \"start\\t${System.currentTimeMillis()}\\n\"\n"
        "def qodeService = gradle.sharedServices.registerIfAbsent('qodeTaskEvents', QodeTaskEvents) {\n"
        "    it.parameters.file.set(qodeEvents)\n"
        "    it.parameters.history.set(qodeHistory)\n"
        "}\n"
        "gradle.services.get(BuildEventsListenerRegistry).onTaskCompletion(qodeService)\n")
                                .arg(groovyString(eventsFile(root)), groovyString(historyFile(root)))
                                .toUtf8();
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

bool runsGradle(const QString &command)
{
    static const QRegularExpression re(QStringLiteral(R"((?:^|[\s;&|(])(?:sh\s+)?(?:\./gradlew|\.\\gradlew(?:\.bat)?|gradlew(?:\.bat)?|gradle)(?=\s|$))"));
    return re.match(command).hasMatch();
}

QString inject(const QString &command, const QString &root)
{
    if (root.isEmpty() || (command.contains(QLatin1String("--init-script ")) && command.contains(QLatin1String("/events-"))))
        return command;
    static const QRegularExpression re(QStringLiteral(R"((?:^|[\s;&|(])(?:sh\s+)?(?:\./gradlew|\.\\gradlew(?:\.bat)?|gradlew(?:\.bat)?|gradle)(?=\s|$))"));
    const QRegularExpressionMatch m = re.match(command);
    if (!m.hasMatch())
        return command;
    QString script = initScript(root);
    script.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    QString out = command;
    out.insert(m.capturedEnd(), QStringLiteral(" --init-script '%1'").arg(script));
    return out;
}

Build parseLast(const QString &text)
{
    const QList<Build> all = parseAll(text);
    return all.isEmpty() ? Build() : all.last();
}

QList<Build> parseAll(const QString &text)
{
    QList<Build> out;
    Build b;
    bool open = false; // b holds a build
    bool ended = false;
    for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList f = line.split(QLatin1Char('\t'));
        if (f.first() == QLatin1String("start")) {
            if (open)
                out << b;
            b = Build();
            b.start = f.value(1).toLongLong();
            open = true;
            ended = false;
        } else if (f.first() == QLatin1String("end")) {
            b.end = f.value(1).toLongLong();
            open = true;
            ended = true;
        } else if (f.first() == QLatin1String("task") && f.size() >= 5) {
            if (ended) {
                out << b;
                b = Build();
                ended = false;
            }
            open = true;
            Task t;
            t.path = f.at(1);
            t.state = f.at(2);
            t.start = f.at(3).toLongLong();
            t.end = f.at(4).toLongLong();
            t.detail = f.value(5);
            if (b.start == 0 || t.start < b.start)
                b.start = t.start;
            b.tasks << t;
        }
    }
    if (open)
        out << b;
    return out;
}

} // namespace GradleEvents
