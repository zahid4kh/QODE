#include "Suites.h"
#include "TestSupport.h"
#include "FakeClaude.h"

#include "app/Application.h"
#include "app/QodeFiles.h"
#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QTest>

int main(int argc, char *argv[])
{
    // QODE's watchdog and helpers are the running binary started again with a flag: here that is this binary, so it
    // must answer the flag as QODE's main does (otherwise QtTest takes it for a test name, exits, and the next write to
    // the watchdog's pipe raises SIGPIPE).
    if (ProcessTree::runIfWatchdog(argc, argv) || Platform::runIfHelper(argc, argv) || QodeFiles::runIfHelper(argc, argv))
        return 0;
    TestSupport::initEnvironment();
    Platform::initProcess();
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    Application app(argc, argv);
    Platform::initGui();
    qputenv("ANTHROPIC_BASE_URL", FakeClaude::instance().baseUrl().toUtf8());

    int failed = 0;
    const QString only = qEnvironmentVariable("QODE_SUITE");
    auto run = [&](QObject &&suite) {
        if (only.isEmpty() || QString::fromLatin1(suite.metaObject()->className()).contains(only, Qt::CaseInsensitive))
            failed += QTest::qExec(&suite, argc, argv);
    };
    run(TestSmoke());
    run(TestChatEdits());
    run(TestChatFeatures());
    run(TestGhostText());
    run(TestInlineEdit());
    run(TestSelection());
    run(TestWelcome());
    run(TestLsp());
    run(TestMeaningSearch());
    run(TestMcp());
    run(TestAndroidPure());
    // The device suite builds an app with Gradle: only when asked for (QODE_SUITE=Android).
    if (only.contains(QStringLiteral("Android"), Qt::CaseInsensitive))
        run(TestAndroidDevice());
    return failed ? 1 : 0;
}
