#include "Suites.h"
#include "TestSupport.h"

#include "android/AndroidEmulators.h"
#include "android/AppLaunch.h"
#include "android/StringTranslate.h"
#include "gradle/BuildDoctor.h"

#include <QDir>
#include <QTest>

using namespace TestSupport;

// The Android helpers without a device: Translate Missing's prompt and checks, the Gradle Build Doctor's findings and
// gradle.properties edits, the deep-link launcher's extras, validation and am command line, and the AVD files the
// emulator manager reads and writes.

// --- Translate Missing ----------------------------------------------------------------------------------------------

void TestAndroidPure::translatePromptCarriesTexts()
{
    StringTranslate::Item greet{QStringLiteral("greeting"), {}, {{QString(), QStringLiteral("Hello, %1$s!")}}};
    StringTranslate::Item files{QStringLiteral("files"), {QStringLiteral("one"), QStringLiteral("other")},
                                {{QStringLiteral("one"), QStringLiteral("%d file")}, {QStringLiteral("other"), QStringLiteral("%d files")}}};
    const QString prompt = StringTranslate::userPrompt(QStringLiteral("German"), QStringLiteral("de"), QStringLiteral("Notes"), {greet, files});
    QVERIFY(prompt.contains(QStringLiteral("German")));
    QVERIFY(prompt.contains(QStringLiteral("Hello, %1$s!")));
    QVERIFY(prompt.contains(QStringLiteral("%d files")));
    QVERIFY(prompt.contains(QStringLiteral("Notes")));
    QVERIFY(!StringTranslate::systemPrompt().isEmpty());
}

void TestAndroidPure::translateChecksPlaceholders()
{
    StringTranslate::Item greet{QStringLiteral("greeting"), {}, {{QString(), QStringLiteral("Hello, %1$s! You have %2$d messages.")}}};
    StringTranslate::Item plain{QStringLiteral("title"), {}, {{QString(), QStringLiteral("Settings")}}};
    StringTranslate::Item pct{QStringLiteral("progress"), {}, {{QString(), QStringLiteral("%d%% done")}}};
    QString error;
    const auto ok = StringTranslate::parse(QStringLiteral("```json\n{\"greeting\": \"Hallo, %1$s! Du hast %2$d Nachrichten.\", "
                                                          "\"title\": \"Einstellungen\", \"progress\": \"%d%% fertig\"}\n```"),
                                           {greet, plain, pct}, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(ok.strings.value(QStringLiteral("greeting")), QStringLiteral("Hallo, %1$s! Du hast %2$d Nachrichten."));
    QCOMPARE(ok.strings.value(QStringLiteral("title")), QStringLiteral("Einstellungen"));
    QCOMPARE(ok.strings.value(QStringLiteral("progress")), QStringLiteral("%d%% fertig"));
    QVERIFY(ok.rejected.isEmpty());

    // A dropped or changed placeholder is refused, the rest kept.
    const auto bad = StringTranslate::parse(QStringLiteral("{\"greeting\": \"Hallo, %s!\", \"title\": \"Einstellungen\", \"progress\": \"%d fertig\"}"),
                                            {greet, plain, pct}, &error);
    QVERIFY(!bad.strings.contains(QStringLiteral("greeting")));
    QVERIFY(!bad.strings.contains(QStringLiteral("progress")));
    QVERIFY(bad.strings.contains(QStringLiteral("title")));
    QCOMPARE(bad.rejected.size(), 2);

    // Not JSON at all
    StringTranslate::parse(QStringLiteral("Sorry, I cannot help with that."), {plain}, &error);
    QVERIFY(!error.isEmpty());
}

void TestAndroidPure::translatePluralsUseTheTargetForms()
{
    StringTranslate::Item files{QStringLiteral("files"), {QStringLiteral("one"), QStringLiteral("other")},
                                {{QStringLiteral("one"), QStringLiteral("One file")}, {QStringLiteral("other"), QStringLiteral("%d files")}}};
    QString error;
    // Polish: one, few, many, other; "one" may leave the number out, none may add one.
    const auto pl = StringTranslate::parse(QStringLiteral("{\"files#one\": \"Jeden plik\", \"files#few\": \"%d pliki\", \"files#many\": \"%d plików\", \"files#other\": \"%d pliku\"}"),
                                           {files}, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    const auto forms = pl.plurals.value(QStringLiteral("files"));
    QCOMPARE(forms.size(), 4);
    QCOMPARE(forms.first().first, QStringLiteral("one")); // CLDR order
    QCOMPARE(forms.last().first, QStringLiteral("other"));
    const auto added = StringTranslate::parse(QStringLiteral("{\"files#one\": \"%d %s plik\", \"files#other\": \"%d pliku\"}"), {files}, &error);
    QVERIFY(!added.plurals.contains(QStringLiteral("files")) || added.rejected.size() == 1);
    QCOMPARE(StringTranslate::placeholders(QStringLiteral("%1$s and %2$d, %% and %s")),
             (QStringList{QStringLiteral("%%"), QStringLiteral("%1$s"), QStringLiteral("%2$d"), QStringLiteral("%s")}));
}

// --- Gradle Build Doctor --------------------------------------------------------------------------------------------

void TestAndroidPure::doctorFindsSlowSettings()
{
    BuildDoctor::Inputs in;
    in.root = QStringLiteral("/p");
    in.propsFile = QStringLiteral("/p/gradle.properties");
    in.propsText = QStringLiteral("org.gradle.jvmargs=-Xmx512m\norg.gradle.daemon=false\n");
    in.gradleVersion = QStringLiteral("9.1.0");
    in.android = true;
    in.modules = 3;
    in.buildFiles = {{QStringLiteral("/p/settings.gradle.kts"), QStringLiteral("include(\":app\", \":core\")\n")},
                     {QStringLiteral("/p/app/build.gradle.kts"), QStringLiteral("plugins {\n    id(\"kotlin-kapt\")\n}\ndependencies {\n    kapt(\"com.google.dagger:hilt-compiler:2.51\")\n}\n")}};
    const auto findings = BuildDoctor::examine(in);
    QStringList ids;
    for (const auto &f : findings)
        ids << f.id;
    QVERIFY2(ids.contains(QStringLiteral("daemon")), qPrintable(ids.join(QLatin1Char(' '))));
    QVERIFY2(ids.contains(QStringLiteral("jvmargs")), qPrintable(ids.join(QLatin1Char(' '))));
    QVERIFY2(std::any_of(ids.cbegin(), ids.cend(), [](const QString &i) { return i.startsWith(QStringLiteral("kapt")); }), qPrintable(ids.join(QLatin1Char(' '))));
    QVERIFY2(ids.contains(QStringLiteral("configuration-cache")), qPrintable(ids.join(QLatin1Char(' '))));
    // Most important first: a warning before a tip.
    QCOMPARE(findings.first().level, BuildDoctor::Finding::Warning);
    QVERIFY(!BuildDoctor::report(findings, 0).isEmpty());

    // The user's gradle.properties wins.
    in.userPropsText = QStringLiteral("org.gradle.daemon=true\norg.gradle.configuration-cache=true\n");
    QStringList again;
    for (const auto &f : BuildDoctor::examine(in))
        again << f.id;
    QVERIFY(!again.contains(QStringLiteral("daemon")));
    QVERIFY(!again.contains(QStringLiteral("configuration-cache")));
}

void TestAndroidPure::doctorEditsProperties()
{
    const QString text = QStringLiteral("# comment\norg.gradle.jvmargs=-Xmx1g \\\n    -Dfile.encoding=UTF-8\norg.gradle.caching = false\n");
    bool found = false;
    int line = 0;
    QCOMPARE(BuildDoctor::property(text, QStringLiteral("org.gradle.caching"), &found, &line), QStringLiteral("false"));
    QVERIFY(found);
    QCOMPARE(line, 4);
    QCOMPARE(BuildDoctor::property(text, QStringLiteral("org.gradle.jvmargs")).simplified(), QStringLiteral("-Xmx1g -Dfile.encoding=UTF-8"));
    BuildDoctor::property(text, QStringLiteral("org.gradle.parallel"), &found);
    QVERIFY(!found);

    auto apply = [](QString t, const BuildDoctor::Edit &e) { return t.replace(e.start, e.length, e.text); };
    const QString cached = apply(text, BuildDoctor::setProperty(text, QStringLiteral("org.gradle.caching"), QStringLiteral("true")));
    QCOMPARE(BuildDoctor::property(cached, QStringLiteral("org.gradle.caching")), QStringLiteral("true"));
    QVERIFY(cached.startsWith(QStringLiteral("# comment\n")));
    const QString parallel = apply(text, BuildDoctor::setProperty(text, QStringLiteral("org.gradle.parallel"), QStringLiteral("true")));
    QVERIFY(parallel.endsWith(QStringLiteral("org.gradle.parallel=true\n")));
    // A continued line is replaced whole.
    const QString jvm = apply(text, BuildDoctor::setProperty(text, QStringLiteral("org.gradle.jvmargs"), QStringLiteral("-Xmx4g")));
    QCOMPARE(BuildDoctor::property(jvm, QStringLiteral("org.gradle.jvmargs")), QStringLiteral("-Xmx4g"));
    QVERIFY(!jvm.contains(QStringLiteral("file.encoding")));

    QCOMPARE(BuildDoctor::xmxMb(QStringLiteral("-Xmx512m -Xms256m")), 512);
    QCOMPARE(BuildDoctor::xmxMb(QStringLiteral("-Xmx4g")), 4096);
    QCOMPARE(BuildDoctor::xmxMb(QStringLiteral("-Dfoo")), 0);
    const QString raised = BuildDoctor::withXmx(QStringLiteral("-Xmx512m -Dfile.encoding=UTF-8"), 2048);
    QCOMPARE(BuildDoctor::xmxMb(raised), 2048);
    QVERIFY(raised.endsWith(QStringLiteral(" -Dfile.encoding=UTF-8")));
    QCOMPARE(BuildDoctor::xmxMb(BuildDoctor::withXmx(QStringLiteral("-Dfoo=1"), 3072)), 3072);
}

void TestAndroidPure::doctorGathersFromDisk()
{
    const QString root = makeProject({{QStringLiteral("gradle.properties"), QStringLiteral("org.gradle.jvmargs=-Xmx256m\n")},
                                      {QStringLiteral("settings.gradle.kts"), QStringLiteral("include(\":app\")\n")},
                                      {QStringLiteral("app/build.gradle.kts"), QStringLiteral("plugins { id(\"com.android.application\") }\n")},
                                      {QStringLiteral("gradle/wrapper/gradle-wrapper.properties"),
                                       QStringLiteral("distributionUrl=https\\://services.gradle.org/distributions/gradle-9.1.0-bin.zip\n")}});
    const QString userHome = makeProject({{QStringLiteral("gradle.properties"), QStringLiteral("org.gradle.caching=true\n")}});
    const auto in = BuildDoctor::gather(root, userHome);
    QCOMPARE(in.gradleVersion, QStringLiteral("9.1.0"));
    QVERIFY(in.android);
    QVERIFY(in.userPropsText.contains(QStringLiteral("caching")));
    QVERIFY(in.buildFiles.size() >= 2);
}

// --- Deep-link launcher ---------------------------------------------------------------------------------------------

void TestAndroidPure::launchExtras()
{
    AppLaunch::Extra e;
    QVERIFY(AppLaunch::parseExtra(QStringLiteral("id=42"), &e));
    QCOMPARE(e.type, QStringLiteral("int"));
    QVERIFY(AppLaunch::parseExtra(QStringLiteral("big=9999999999"), &e));
    QCOMPARE(e.type, QStringLiteral("long"));
    QVERIFY(AppLaunch::parseExtra(QStringLiteral("ratio=1.5"), &e));
    QCOMPARE(e.type, QStringLiteral("float"));
    QVERIFY(AppLaunch::parseExtra(QStringLiteral("on=true"), &e));
    QCOMPARE(e.type, QStringLiteral("boolean"));
    QVERIFY(AppLaunch::parseExtra(QStringLiteral("name=\"42\""), &e));
    QCOMPARE(e.type, QStringLiteral("string"));
    QCOMPARE(e.value, QStringLiteral("42"));
    QVERIFY(AppLaunch::parseExtra(QStringLiteral("q=a b=c"), &e));
    QCOMPARE(e.key, QStringLiteral("q"));
    QVERIFY(!AppLaunch::parseExtra(QStringLiteral("=x"), &e));
}

void TestAndroidPure::launchValidatesAndQuotes()
{
    AppLaunch::Request r;
    r.appId = QStringLiteral("com.example.app");
    QVERIFY(!AppLaunch::validate(r).isEmpty()); // no target
    r.uri = QStringLiteral("myapp://item/{id}");
    QVERIFY(!AppLaunch::validate(r).isEmpty()); // placeholder left
    r.uri = QStringLiteral("myapp://item/42?q=it's; rm -rf /&x=$(id)");
    QVERIFY(AppLaunch::validate(r).isEmpty());
    const QString cmd = AppLaunch::shellCommand(r);
    QVERIFY2(cmd.startsWith(QStringLiteral("am start -W")), qPrintable(cmd));
    QVERIFY2(cmd.contains(QStringLiteral("android.intent.action.VIEW")), qPrintable(cmd));
    QVERIFY2(cmd.trimmed().endsWith(QStringLiteral("com.example.app")), qPrintable(cmd)); // only this app
    // The URI must reach am as one argument: single-quoted, with its own quote escaped.
    QVERIFY2(cmd.contains(QStringLiteral("'myapp://item/42?q=it'\\''s; rm -rf /&x=$(id)'")), qPrintable(cmd));

    AppLaunch::Request a;
    a.appId = QStringLiteral("com.example.app");
    a.activity = QStringLiteral("com.example.app.DetailActivity");
    a.stopFirst = true;
    AppLaunch::Extra e;
    AppLaunch::parseExtra(QStringLiteral("id=7"), &e);
    a.extras << e;
    AppLaunch::parseExtra(QStringLiteral("title=Hello world"), &e);
    a.extras << e;
    const QString ac = AppLaunch::shellCommand(a);
    QVERIFY2(ac.contains(QStringLiteral(" -S")) && ac.contains(QStringLiteral("-n com.example.app/com.example.app.DetailActivity"))
                 && ac.contains(QStringLiteral("--ei id 7")) && ac.contains(QStringLiteral("--es title 'Hello world'")),
             qPrintable(ac));
    QCOMPARE(AppLaunch::Request::fromJson(a.toJson()).extras.size(), 2);
    QCOMPARE(AppLaunch::shortName(QStringLiteral("com.example.app.ui.DetailActivity"), QStringLiteral("com.example.app")), QStringLiteral(".ui.DetailActivity"));
}

void TestAndroidPure::launchParsesAmOutput()
{
    const auto ok = AppLaunch::parse(0, QStringLiteral("Starting: Intent { act=android.intent.action.VIEW }\nStatus: ok\nLaunchState: COLD\n"
                                                       "Activity: com.example.app/.MainActivity\nTotalTime: 412\nWaitTime: 420\nComplete\n"));
    QVERIFY(ok.ok);
    QCOMPARE(ok.totalMs, 412);
    QCOMPARE(ok.activity, QStringLiteral("com.example.app/.MainActivity"));
    const auto err = AppLaunch::parse(1, QStringLiteral("Starting: Intent { }\nError: Activity class {com.example.app/.Nope} does not exist.\n"));
    QVERIFY(!err.ok);
    QVERIFY(err.message.contains(QStringLiteral("does not exist")));
    const auto denied = AppLaunch::parse(0, QStringLiteral("Starting: Intent { }\njava.lang.SecurityException: Permission Denial: starting Intent\n"));
    QVERIFY(!denied.ok);
}

// --- AVD files ------------------------------------------------------------------------------------------------------

void TestAndroidPure::avdDetailsFromDisk()
{
    const QString home = makeProject({{QStringLiteral("Pixel_9_API_36.ini"), QStringLiteral("avd.ini.encoding=UTF-8\npath=%1/Pixel_9_API_36.avd\ntarget=android-36\n")},
                                      {QStringLiteral("Pixel_9_API_36.avd/config.ini"),
                                       QStringLiteral("hw.device.name=pixel_9\nhw.device.manufacturer=Google\nhw.ramSize=4096\n"
                                                      "image.sysdir.1=system-images/android-36/google_apis/x86_64/\n"
                                                      "disk.dataPartition.size=6G\nhw.lcd.density=420\n")}});
    writeFile(home + QStringLiteral("/Pixel_9_API_36.ini"), readFile(home + QStringLiteral("/Pixel_9_API_36.ini")).arg(home));
    const QByteArray before = qgetenv("ANDROID_AVD_HOME");
    qputenv("ANDROID_AVD_HOME", home.toUtf8());
    QCOMPARE(AndroidEmulators::avdHome(), home);
    const auto avd = AndroidEmulators::details(QStringLiteral("Pixel_9_API_36"));
    QCOMPARE(avd.api, 36);
    QCOMPARE(avd.ramMb, 4096);
    QCOMPARE(avd.storage, QStringLiteral("6G"));
    QCOMPARE(avd.image, QStringLiteral("system-images;android-36;google_apis;x86_64"));
    QVERIFY(!avd.device.isEmpty());
    QVERIFY(AndroidEmulators::setConfig(avd.folder, {{QStringLiteral("hw.ramSize"), QStringLiteral("2048")}, {QStringLiteral("hw.keyboard"), QStringLiteral("yes")}}));
    const QString config = readFile(avd.folder + QStringLiteral("/config.ini"));
    QVERIFY(config.contains(QStringLiteral("hw.ramSize=2048\n")));
    QVERIFY(!config.contains(QStringLiteral("hw.ramSize=4096")));
    QVERIFY(config.contains(QStringLiteral("hw.keyboard=yes")));
    QVERIFY(config.contains(QStringLiteral("hw.lcd.density=420"))); // the rest untouched
    QCOMPARE(AndroidEmulators::details(QStringLiteral("Pixel_9_API_36")).ramMb, 2048);
    if (before.isEmpty())
        qunsetenv("ANDROID_AVD_HOME");
    else
        qputenv("ANDROID_AVD_HOME", before);
}

void TestAndroidPure::avdToolOutputs()
{
    QCOMPARE(AndroidEmulators::parseList(QStringLiteral("INFO    | Storing crashdata\nPixel_9_API_36\nMedium_Phone\nWARNING | something\n")),
             (QStringList{QStringLiteral("Pixel_9_API_36"), QStringLiteral("Medium_Phone")}));
    QVERIFY(AndroidEmulators::failureLine(QStringLiteral("INFO | ok\nERROR | x86_64 emulation currently requires hardware acceleration!\n"
                                                         "INFO | bye\n"))
                .contains(QStringLiteral("hardware acceleration")));
    QVERIFY(AndroidEmulators::failureLine(QStringLiteral("ERROR | one\nPANIC: Missing emulator engine program\n")).contains(QStringLiteral("Missing emulator engine")));
    const auto devices = AndroidEmulators::parseDevices(QStringLiteral(
        "id: 0 or \"automotive_1024p_landscape\"\n    Name: Automotive (1024p landscape)\n    OEM : Google\n---------\n"
        "id: 1 or \"pixel_9\"\n    Name: Pixel 9\n    OEM : Google\n    Tag : google_apis_playstore\n"));
    QCOMPARE(devices.size(), 2);
    QCOMPARE(devices.at(1).first, QStringLiteral("pixel_9"));
    QVERIFY(devices.at(1).second.contains(QStringLiteral("Pixel 9")));
    QVERIFY(AndroidEmulators::imageFor(35).startsWith(QStringLiteral("system-images;android-35;google_apis;")));
}
