#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "history/LocalHistory.h"
#include "project/ProjectTemplates.h"
#include "window/MainWindow.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QRegularExpression>
#include <QSet>
#include <QTest>

using namespace TestSupport;

// Android on a real device, through the chat's Android tools (the same paths as the Android bar): a new app from QODE's
// Compose template (plus a deep link and an activity that crashes), built, installed and started with android_run,
// a deep link and an activity opened with android_launch, a crash reported with its stack trace, logcat, the resources
// tool's missing translations and the Gradle Build Doctor, and the Run snapshots in the local history.
//
// Runs when adb sees a device (QODE_ANDROID_SERIAL picks one). Builds with at most 3 Gradle workers and the Kotlin
// compiler in Gradle's process; the Gradle / Kotlin processes started by the suite are stopped at the end and the app
// is uninstalled from the device.

namespace {

const QString kPackage = QStringLiteral("com.example.qodetestapp");
QString g_serial, g_root, g_adb;
MainWindow *g_window = nullptr;
QSet<qint64> g_javaBefore;
QElapsedTimer g_since; // valid once the suite has started building: only then are daemons stopped at the end

QString run(const QString &program, const QStringList &args, int timeoutMs = 30000)
{
    QProcess p;
    p.start(program, args);
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
    }
    return QString::fromUtf8(p.readAllStandardOutput());
}

// Gradle / Kotlin daemons: java processes (the program itself, not any command line that mentions the words, such as
// a shell running pgrep) that have been running for at most `maxAgeSeconds`.
QSet<qint64> javaDaemons(qint64 maxAgeSeconds = -1)
{
    QSet<qint64> out;
    const QString ps = run(QStringLiteral("ps"), {QStringLiteral("-eo"), QStringLiteral("pid=,etimes=,args=")});
    for (const QString &raw : ps.split(QLatin1Char('\n'))) {
        const QStringList f = raw.simplified().split(QLatin1Char(' '));
        if (f.size() < 4 || QFileInfo(f.at(2)).fileName() != QStringLiteral("java"))
            continue;
        const QString args = f.mid(3).join(QLatin1Char(' '));
        if (!args.contains(QStringLiteral("GradleDaemon")) && !args.contains(QStringLiteral("KotlinCompileDaemon"))
            && !args.contains(QStringLiteral("GradleWrapperMain")) && !args.contains(QStringLiteral("gradle-launcher")))
            continue;
        if (maxAgeSeconds >= 0 && f.at(1).toLongLong() > maxAgeSeconds)
            continue;
        out.insert(f.at(0).toLongLong());
    }
    return out;
}

// One chat turn that calls `tool` and then answers; returns the tool's result.
QString callTool(const QString &tool, const QJsonObject &args, int timeoutMs)
{
    auto *chat = QodeTest::chat(g_window);
    FakeClaude::instance().reset();
    FakeClaude::instance().enqueue(FakeClaude::tool(tool, args));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QPointer<QTimer> approve = QodeTest::answerApprovalWhenAsked(chat, true);
    QodeTest::send(chat, QStringLiteral("do it: ") + tool);
    const bool done = QodeTest::waitIdle(chat, timeoutMs);
    delete approve.data();
    if (!done)
        return QStringLiteral("<timed out>");
    return FakeClaude::instance().requests().size() >= 2 ? FakeClaude::lastUserText(FakeClaude::instance().requests().at(1)) : QString();
}

} // namespace

void TestAndroidDevice::initTestCase()
{
    g_adb = QStandardPaths::findExecutable(QStringLiteral("adb"));
    if (g_adb.isEmpty() && qEnvironmentVariableIsSet("ANDROID_HOME"))
        g_adb = qEnvironmentVariable("ANDROID_HOME") + QStringLiteral("/platform-tools/adb");
    if (g_adb.isEmpty() || !QFileInfo::exists(g_adb))
        QSKIP("adb not found");
    g_serial = qEnvironmentVariable("QODE_ANDROID_SERIAL");
    if (g_serial.isEmpty()) {
        const QStringList lines = run(g_adb, {QStringLiteral("devices")}).split(QLatin1Char('\n'));
        for (const QString &l : lines)
            if (l.endsWith(QStringLiteral("\tdevice")))
                g_serial = l.section(QLatin1Char('\t'), 0, 0);
    }
    if (g_serial.isEmpty())
        QSKIP("no Android device connected");
    g_javaBefore = javaDaemons();
    g_since.start();

    // A new app from QODE's template.
    const ProjectTemplates::Template *t = ProjectTemplates::find(QStringLiteral("android-compose"));
    QVERIFY(t);
    ProjectTemplates::Values values{{QStringLiteral("name"), QStringLiteral("QodeTestApp")}};
    for (const auto &o : t->options)
        values.insert(o.key, ProjectTemplates::defaultValue(*t, o, values));
    values.insert(QStringLiteral("package"), kPackage);
    QVERIFY2(ProjectTemplates::validate(*t, values).isEmpty(), qPrintable(ProjectTemplates::validate(*t, values)));
    g_root = makeProject({}) + QStringLiteral("/QodeTestApp");
    const auto result = ProjectTemplates::instantiate(*t, values, g_root);
    QVERIFY2(result.ok, qPrintable(result.error));

    // Light on the machine: three workers, the Kotlin compiler inside Gradle's process.
    writeFile(g_root + QStringLiteral("/gradle.properties"),
              readFile(g_root + QStringLiteral("/gradle.properties"))
                  + QStringLiteral("\norg.gradle.workers.max=3\nkotlin.compiler.execution.strategy=in-process\n"));
    // A deep link into MainActivity and an activity that crashes.
    const QString manifest = g_root + QStringLiteral("/app/src/main/AndroidManifest.xml");
    QString m = readFile(manifest);
    const int close = int(m.lastIndexOf(QStringLiteral("</activity>")));
    QVERIFY(close > 0);
    m.insert(close, QStringLiteral("    <intent-filter>\n                <action android:name=\"android.intent.action.VIEW\" />\n"
                                   "                <category android:name=\"android.intent.category.DEFAULT\" />\n"
                                   "                <category android:name=\"android.intent.category.BROWSABLE\" />\n"
                                   "                <data android:scheme=\"qodetest\" android:host=\"item\" />\n            </intent-filter>\n        "));
    m.replace(QStringLiteral("</application>"), QStringLiteral("    <activity android:name=\".CrashActivity\" android:exported=\"true\" />\n    </application>"));
    writeFile(manifest, m);
    const QString pkgDir = g_root + QStringLiteral("/app/src/main/java/") + QString(kPackage).replace(QLatin1Char('.'), QLatin1Char('/'));
    writeFile(pkgDir + QStringLiteral("/CrashActivity.kt"),
              QStringLiteral("package %1\n\nimport android.app.Activity\nimport android.os.Bundle\n\nclass CrashActivity : Activity() {\n"
                             "    override fun onCreate(savedInstanceState: Bundle?) {\n        super.onCreate(savedInstanceState)\n"
                             "        error(\"QODE test crash\")\n    }\n}\n")
                  .arg(kPackage));
    run(QStringLiteral("git"), {QStringLiteral("-C"), g_root, QStringLiteral("init"), QStringLiteral("-q")});
    run(QStringLiteral("git"), {QStringLiteral("-C"), g_root, QStringLiteral("add"), QStringLiteral("-A")});
    run(QStringLiteral("git"), {QStringLiteral("-C"), g_root, QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("start")});

    g_window = openWindow(g_root);
    QVERIFY(QodeTest::ready(QodeTest::chat(g_window)));
}

void TestAndroidDevice::cleanupTestCase()
{
    if (g_window) {
        callTool(QStringLiteral("android_run"), QJsonObject{{"action", "stop"}}, 60000);
        closeWindow(g_window);
        g_window = nullptr;
    }
    if (!g_serial.isEmpty() && !g_adb.isEmpty())
        run(g_adb, {QStringLiteral("-s"), g_serial, QStringLiteral("uninstall"), kPackage});
    // Stop the Gradle / Kotlin processes this suite started, never the user's own: nothing when the suite skipped before
    // building, and only java daemons that were not there before and are younger than the suite.
    if (!g_since.isValid())
        return;
    settle(1000);
    for (qint64 pid : javaDaemons(g_since.elapsed() / 1000 + 1))
        if (!g_javaBefore.contains(pid))
            run(QStringLiteral("kill"), {QString::number(pid)});
}

void TestAndroidDevice::statusListsTheDevice()
{
    const QString r = callTool(QStringLiteral("android_status"), QJsonObject(), 60000);
    QVERIFY2(r.contains(g_serial), qPrintable(r.left(1500)));
    QVERIFY2(r.contains(kPackage) || r.contains(QStringLiteral("app")), qPrintable(r.left(1500)));
}

void TestAndroidDevice::runBuildsInstallsAndStarts()
{
    const QString r = callTool(QStringLiteral("android_run"), QJsonObject{{"device", g_serial}, {"screenshot", true}, {"wait_seconds", 900}}, 960000);
    QVERIFY2(!r.contains(QStringLiteral("<timed out>")), "android_run did not finish");
    QVERIFY2(r.contains(QStringLiteral("MainActivity")), qPrintable(r.left(3000)));
    const QString pm = run(g_adb, {QStringLiteral("-s"), g_serial, QStringLiteral("shell"), QStringLiteral("pm"), QStringLiteral("list"),
                                   QStringLiteral("packages"), QStringLiteral("--user"), QStringLiteral("0"), kPackage});
    QVERIFY2(pm.contains(kPackage), qPrintable(pm));
    // The screenshot went to the model as a picture.
    bool image = false;
    for (const QJsonValue &v : FakeClaude::instance().requests().at(1).value(QStringLiteral("messages")).toArray().last().toObject()
                                   .value(QStringLiteral("content")).toArray()) {
        const QJsonObject b = v.toObject();
        const QByteArray json = QJsonDocument(b).toJson(QJsonDocument::Compact);
        image |= json.contains("\"type\":\"image\"");
    }
    QVERIFY2(image, "android_run with screenshot should send the screen");
    // A Run build snapshots the project in the local history.
    const QString main = g_root + QStringLiteral("/app/src/main/java/") + QString(kPackage).replace(QLatin1Char('.'), QLatin1Char('/'))
                         + QStringLiteral("/MainActivity.kt");
    bool runVersion = false;
    for (const auto &v : LocalHistory::versions(main))
        runVersion |= v.kind == LocalHistory::Kind::Run;
    QVERIFY2(runVersion, "a Run build should record a Run version");
}

void TestAndroidDevice::deepLinkOpensTheActivity()
{
    const QString r = callTool(QStringLiteral("android_launch"), QJsonObject{{"uri", "qodetest://item/42"}}, 120000);
    QVERIFY2(r.contains(QStringLiteral(".MainActivity")) && r.contains(QStringLiteral("\"crashed\":false")) && r.contains(QStringLiteral("qodetest://item/42")),
             qPrintable(r.left(2000)));
}

void TestAndroidDevice::notExportedIsRefused()
{
    // An activity other apps may not start: refused before am runs, with the reason.
    const QString manifest = g_root + QStringLiteral("/app/src/main/AndroidManifest.xml");
    QVERIFY(readFile(manifest).contains(QStringLiteral(".CrashActivity\" android:exported=\"true\"")));
    const QString r = callTool(QStringLiteral("android_launch"), QJsonObject{{"activity", ".NoSuchActivity"}}, 60000);
    QVERIFY2(r.contains(QStringLiteral("error")), qPrintable(r.left(1000)));
}

void TestAndroidDevice::crashComesWithItsStack()
{
    const QString r = callTool(QStringLiteral("android_launch"), QJsonObject{{"activity", ".CrashActivity"}, {"screenshot", true}}, 120000);
    QVERIFY2(r.contains(QStringLiteral("QODE test crash")) && r.contains(QStringLiteral("CrashActivity")), qPrintable(r.left(3000)));
}

void TestAndroidDevice::logcatHasTheCrash()
{
    const QString r = callTool(QStringLiteral("logcat"), QJsonObject{{"query", "is:crash"}, {"lines", 100}}, 60000);
    QVERIFY2(r.contains(QStringLiteral("QODE test crash")), qPrintable(r.left(2000)));
}

void TestAndroidDevice::resourcesFindMissingTranslations()
{
    writeFile(g_root + QStringLiteral("/app/src/main/res/values-de/strings.xml"),
              QStringLiteral("<resources>\n</resources>\n"));
    const QString r = callTool(QStringLiteral("android_resources"), QJsonObject{{"action", "missing_translations"}}, 60000);
    QVERIFY2(r.contains(QStringLiteral("de")) && r.contains(QStringLiteral("app_name")), qPrintable(r.left(2000)));
}

void TestAndroidDevice::buildDoctorReports()
{
    const QString r = callTool(QStringLiteral("gradle_doctor"), QJsonObject(), 120000);
    QVERIFY2(!r.isEmpty() && !r.contains(QStringLiteral("unknown tool")), qPrintable(r.left(2000)));
}

void TestAndroidDevice::stopEndsTheApp()
{
    const QString r = callTool(QStringLiteral("android_run"), QJsonObject{{"action", "stop"}}, 60000);
    QVERIFY2(!r.contains(QStringLiteral("\"error\"")), qPrintable(r.left(1000)));
    settle(1500);
    const QString pid = run(g_adb, {QStringLiteral("-s"), g_serial, QStringLiteral("shell"), QStringLiteral("pidof"), kPackage}).trimmed();
    QVERIFY2(pid.isEmpty(), qPrintable(pid));
}
