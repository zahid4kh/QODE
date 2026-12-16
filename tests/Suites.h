#pragma once

#include <QObject>

// One class per area; main.cpp runs them in order (QODE_SUITE=Chat runs only the suites whose name contains it).

class TestSmoke : public QObject
{
    Q_OBJECT
private slots:
    void windowOpensProject();
    void chatAnswersThroughFakeServer();
};

class TestChatEdits : public QObject
{
    Q_OBJECT
private slots:
    void closedFileIsSavedWithoutATab();
    void createdFileIsNotOpened();
    void closedFileKeepsLineEndingsAndEncoding();
    void openFileGetsAnUndoableEdit();
    void undoAndRedoOnDisk();
    void undoLeavesFilesChangedSince();
    void undoRevertsAnOpenTab();
    void rejectOneFileOfATurn();
    void editEarlierMessageRewinds();
    void editEarlierMessageKeepsUserChanges();
    void restoreKeepsTheChat();
    void moveUpdatesImportsAndUndoesAsOne();
    void planModeRefusesEdits();
    void askModeRefusesCommands();
    void commandAsksAndDenyIsTold();
    void commandAllowedOnceRuns();
    void stopDuringApprovalDenies();
    void queuedMessageWaitsForTheRun();
    void queueHeldAfterAnError();
    void editWaitsWhileTheUserTypes();
    void chatEditOfAnOpenTabKeepsTheCursor();
};

class TestGhostText : public QObject
{
    Q_OBJECT
private slots:
    void cleanupTestCase();
    void requestShape();
    void tabAcceptsAsOneUndoStep();
    void ctrlRightTakesAWord();
    void escapeAndCaretMovesDrop();
    void typingThroughKeepsTheRest();
    void noRequestInACommentOrString();
    void noRequestMidLine();
    void closingBracketIsReplaced();
    void lateAnswerIsIgnored();
    void completionPopupWinsTab();
    void extraCaretDropsIt();
    void chatEditDropsIt();
    void undoDropsIt();
    void secretFileSendsNothing();
    void offSendsNothing();
    void rejectedKeyIsReported();
};

class TestMeaningSearch : public QObject
{
    Q_OBJECT
private slots:
    void cleanupTestCase();
    void offModeUsesRelatedWords();
    void declaredNameRanksFirst();
    void rerankReordersAndCaches();
    void rerankNoneKeepsKeywordOrder();
    void rejectedKeyStopsReranking();
    void failurePausesReranking();
    void quickSearchNeverAsks();
    void unsavedBufferIsSearched();
    void chatSemanticSearchReranked();
};

class TestMcp : public QObject
{
    Q_OBJECT
private slots:
    void streamableJson();
    void streamableEventStream();
    void forgottenSessionReconnects();
    void headersFromVariables();
    void toolListChanges();
    void cancelledCallReturns();
    void legacyFallback();
    void realSolidCraftHeadless();
    void realBlenderWithoutBlender();
    void chatCallsAnMcpTool();
};

// Needs a device (adb devices); not in the default run: QODE_SUITE=Android scripts/test.sh
class TestAndroidDevice : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();
    void statusListsTheDevice();
    void runBuildsInstallsAndStarts();
    void deepLinkOpensTheActivity();
    void notExportedIsRefused();
    void crashComesWithItsStack();
    void logcatHasTheCrash();
    void resourcesFindMissingTranslations();
    void buildDoctorReports();
    void stopEndsTheApp();
};

class TestAndroidPure : public QObject
{
    Q_OBJECT
private slots:
    void translatePromptCarriesTexts();
    void translateChecksPlaceholders();
    void translatePluralsUseTheTargetForms();
    void doctorFindsSlowSettings();
    void doctorEditsProperties();
    void doctorGathersFromDisk();
    void launchExtras();
    void launchValidatesAndQuotes();
    void launchParsesAmOutput();
    void avdDetailsFromDisk();
    void avdToolOutputs();
};

class TestChatFeatures : public QObject
{
    Q_OBJECT
private slots:
    void gitToolsDoNotAskAndMaskSecrets();
    void commandGrantCoversThePrefix();
    void mentionsAreExpandedWhenSent();
    void digestIsReplayedNextTurn();
    void projectInstructionsInThePrompt();
    void exploreHelperIsReadOnly();
    void exploresRunSideBySide();
    void applyPlanTicksSteps();
    void otherChatShownWhileRunning();
    void approvalWhileAnotherChatIsShown();
    void runTestsWithPytest();
};

class TestInlineEdit : public QObject
{
    Q_OBJECT
private slots:
    void requestCarriesRelatedCode();
    void rejectRestores();
    void secretFileIsNotSent();
    void closeWithProposalOpen();
    void ghostStaysOutOfTheWay();
};

class TestSelection : public QObject
{
    Q_OBJECT
private slots:
    void growsFromTheAnchorAndSettles();
    void multiLineSelectionCoversLineBreaks();
    void clearedSelectionFadesOut();
    void typingOverASelectionDoesNotFade();
    void selectedTextKeepsSyntaxColours();
    void cornersAreRounded();
    void extraCaretsSelectionsArePainted();
    void chatInputSelectionEases();
    void chatInputWrappedLinesEachGetASpan();
    void chatInputPlaceholderStillShows();
};

class TestLsp : public QObject
{
    Q_OBJECT
private slots:
    void jdkClassOpensFromSrcZip();
    void jdkSourcesFromAnotherJdkOfTheSameVersion();
    void jdkWithoutSourcesSaysWhatToInstall();
    void declarationFoundInJavaAndKotlin();
    void kotlinIndexesFoundAndPruned();
};

class TestWelcome : public QObject
{
    Q_OBJECT
private slots:
    void projectKinds();
    void timeAgo();
    void gitBranchAndChanges();
    void machineToolParsing();
    void pageShowsRecentProjects();
};
