#include "Suites.h"
#include "TestSupport.h"

#include "app/MachineTools.h"
#include "editor/WelcomePage.h"

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QTest>

using namespace TestSupport;

// The welcome page's helpers: what kind a project is, how long ago, the branch, "N uncommitted", and the versions and
// device "Your machine" shows.
void TestWelcome::projectKinds()
{
    auto kind = [](const QMap<QString, QString> &files) { return WelcomePage::projectKind(makeProject(files)); };
    QCOMPARE(kind({{QStringLiteral("app/build.gradle.kts"), QStringLiteral("plugins { id(\"com.android.application\") }")},
                   {QStringLiteral("settings.gradle.kts"), QStringLiteral("include(\":app\")")}}),
             QStringLiteral("Android"));
    QCOMPARE(kind({{QStringLiteral("build.gradle.kts"), QStringLiteral("plugins { kotlin(\"jvm\") version \"2.2.0\" }")}}), QStringLiteral("Kotlin"));
    QCOMPARE(kind({{QStringLiteral("build.gradle"), QStringLiteral("plugins { id 'java' }")}}), QStringLiteral("Java"));
    QCOMPARE(kind({{QStringLiteral("pom.xml"), QStringLiteral("<project/>")}}), QStringLiteral("Maven"));
    QCOMPARE(kind({{QStringLiteral("Cargo.toml"), QStringLiteral("[package]")}}), QStringLiteral("Rust"));
    QCOMPARE(kind({{QStringLiteral("package.json"), QStringLiteral("{\"dependencies\":{\"expo\":\"54\"}}")}}), QStringLiteral("Expo"));
    QCOMPARE(kind({{QStringLiteral("package.json"), QStringLiteral("{\"dependencies\":{\"vite\":\"7\"}}")}}), QStringLiteral("Web"));
    QCOMPARE(kind({{QStringLiteral("requirements.txt"), QStringLiteral("flask")}}), QStringLiteral("Python"));
    QCOMPARE(kind({{QStringLiteral("app.pro"), QStringLiteral("QT += widgets")}}), QStringLiteral("Qt / C++"));
    QCOMPARE(kind({{QStringLiteral("CMakeLists.txt"), QStringLiteral("project(x)")}}), QStringLiteral("C++"));
    QCOMPARE(kind({{QStringLiteral("notes.txt"), QStringLiteral("hi")}}), QString());
}

void TestWelcome::timeAgo()
{
    const QDateTime now(QDate(2026, 12, 16), QTime(18, 0));
    QCOMPARE(WelcomePage::timeAgo(now.addSecs(-20), now), QStringLiteral("just now"));
    QCOMPARE(WelcomePage::timeAgo(now.addSecs(-25 * 60), now), QStringLiteral("25 min ago"));
    QCOMPARE(WelcomePage::timeAgo(now.addSecs(-3 * 3600), now), QStringLiteral("3 h ago"));
    QCOMPARE(WelcomePage::timeAgo(QDateTime(QDate(2026, 12, 15), QTime(23, 0)), now), QStringLiteral("yesterday"));
    QCOMPARE(WelcomePage::timeAgo(now.addDays(-4), now), QStringLiteral("4 days ago"));
    QCOMPARE(WelcomePage::timeAgo(now.addDays(-9), now), QStringLiteral("last week"));
    QCOMPARE(WelcomePage::timeAgo(now.addDays(-30), now), QStringLiteral("4 weeks ago"));
}

void TestWelcome::gitBranchAndChanges()
{
    const QString root = makeProject({{QStringLiteral("a.txt"), QStringLiteral("a\n")}}, true);
    QVERIFY(!WelcomePage::gitBranch(root).isEmpty());
    const QString plain = makeProject({{QStringLiteral("a.txt"), QStringLiteral("a\n")}});
    QCOMPARE(WelcomePage::gitBranch(plain), QString());
    // A worktree's .git is a file pointing at its folder.
    QDir().mkpath(plain + QStringLiteral("/gitdir"));
    QFile head(plain + QStringLiteral("/gitdir/HEAD"));
    QVERIFY(head.open(QIODevice::WriteOnly));
    head.write("ref: refs/heads/feature/x\n");
    head.close();
    QFile link(plain + QStringLiteral("/.git"));
    QVERIFY(link.open(QIODevice::WriteOnly));
    link.write("gitdir: gitdir\n");
    link.close();
    QCOMPARE(WelcomePage::gitBranch(plain), QStringLiteral("feature/x"));
    QCOMPARE(WelcomePage::changedFiles(QStringLiteral(" M src/App.kt\n?? New.kt\n")), 2);
    QCOMPARE(WelcomePage::changedFiles(QString()), 0);
}

void TestWelcome::machineToolParsing()
{
    QCOMPARE(MachineTools::versionIn(QStringLiteral("git version 2.43.0")), QStringLiteral("2.43.0"));
    QCOMPARE(MachineTools::versionIn(QStringLiteral("v22.11.0")), QStringLiteral("22.11.0"));
    QCOMPARE(MachineTools::versionIn(QStringLiteral("rustc 1.83.0 (90b35a623 2024-11-26)")), QStringLiteral("1.83.0"));
    QCOMPARE(MachineTools::versionIn(QStringLiteral("2.1.3 (Claude Code)")), QStringLiteral("2.1.3"));
    QCOMPARE(MachineTools::versionIn(QStringLiteral("error: no default toolchain")), QString());
    int ready = 0;
    const QString listing = QStringLiteral("emulator-5554          offline\n"
                                           "R5CR10ABCDE            device usb:1-1 product:shiba model:Pixel_8 device:shiba transport_id:2\n"
                                           "192.168.1.5:5555       device product:x model:Galaxy_S24 transport_id:3\n");
    QCOMPARE(MachineTools::firstDevice(listing, &ready), QStringLiteral("Pixel 8"));
    QCOMPARE(ready, 2);
    QCOMPARE(MachineTools::firstDevice(QString(), &ready), QString());
    QCOMPARE(ready, 0);
}

// The page puts the first recent project on the Resume card and the others below; clicking opens them.
void TestWelcome::pageShowsRecentProjects()
{
    const QString first = makeProject({{QStringLiteral("Cargo.toml"), QStringLiteral("[package]")}}, true);
    const QString second = makeProject({{QStringLiteral("pom.xml"), QStringLiteral("<project/>")}});
    WelcomePage page;
    page.resize(900, 800);
    page.setRecentProjects({first, second, QStringLiteral("/no/such/folder")});
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QStringList opened;
    connect(&page, &WelcomePage::openRecentRequested, &page, [&](const QString &p) { opened << p; });
    QList<QAbstractButton *> visible;
    for (QAbstractButton *b : page.findChildren<QAbstractButton *>())
        if (b->isVisible() && !b->toolTip().isEmpty() && QDir(b->toolTip()).exists())
            visible << b;
    QCOMPARE(visible.size(), 2); // Resume card + one recent card; the missing folder is left out
    for (QAbstractButton *b : visible)
        QTest::mouseClick(b, Qt::LeftButton, {}, QPoint(20, b->height() / 2));
    QCOMPARE(QSet<QString>(opened.begin(), opened.end()), QSet<QString>({first, second}));
}
