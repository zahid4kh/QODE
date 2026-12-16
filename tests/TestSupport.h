#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>

class MainWindow;
class QTimer;
class EditorManager;
class CodeEditor;
class SmoothTextEdit;
class Document;
namespace agent {
class AgentPanel;
}
namespace mcp {
class Manager;
}

// Shared by the suites: a scratch home for QODE's settings and data, throwaway projects, a QODE window on one, and
// access to the chat's internals (QodeTest is a friend of AgentPanel).
namespace TestSupport {

// Before the application exists: HOME and the XDG folders in a scratch folder (so the user's settings, keys, history
// and chats are never read or written), the offscreen platform, a fake Claude key and no Gemini key.
void initEnvironment();
QString scratchHome();
QString realHome(); // the user's home, for programs that need their own caches (uvx)

// A new folder with these files (relative path -> content); `git` makes it a repository with one commit.
QString makeProject(const QMap<QString, QString> &files, bool git = false);
QString readFile(const QString &path);
void writeFile(const QString &path, const QString &content);

// A QODE window on `root` with the chat shown and set to a Claude model (answered by FakeClaude).
MainWindow *openWindow(const QString &root);
void closeWindow(MainWindow *window);
EditorManager *editors(MainWindow *window);

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 10000);
// Clicks the button with this text on the next message box that opens within timeoutMs.
void answerNextDialog(const QString &button, int timeoutMs = 5000);
void settle(int ms = 50); // let queued events and short timers run

} // namespace TestSupport

// Reaches into the chat for the suites (declared a friend in AgentPanel.h).
class QodeTest
{
public:
    // The editor's selection painting (CodeEditorSelection.cpp): eased spans by visual line, in layout x.
    static QHash<qint64, QPair<qreal, qreal>> selectionSpans(SmoothTextEdit *ed);
    static bool selectionMoving(SmoothTextEdit *ed); // the easing timer runs (spans moving or a selection fading)
    static qreal selectionFade(SmoothTextEdit *ed);  // 1 → 0 while a cleared selection fades out
    static qint64 selectionKey(int blockNumber, int line); // the key of selectionSpans()
    static agent::AgentPanel *chat(MainWindow *window);
    // Types `text` into the chat's input and sends it as the Send button would.
    static void send(agent::AgentPanel *chat, const QString &text);
    static bool busy(agent::AgentPanel *chat);
    static bool ready(agent::AgentPanel *chat); // the input takes a message (project, git, key)
    static bool waitIdle(agent::AgentPanel *chat, int timeoutMs = 15000);
    static int queued(agent::AgentPanel *chat);
    static QString mode(agent::AgentPanel *chat);
    static void setMode(agent::AgentPanel *chat, const QString &mode); // "act" / "plan" / "ask"
    static bool approvalShown(agent::AgentPanel *chat);
    static void answerApproval(agent::AgentPanel *chat, bool allow);
    // The next approval card is answered as soon as it shows (counted in *asked). Approvals wait in a nested event loop,
    // so a test cannot wait for the card and answer it from its own stack. The returned timer watches until a card
    // comes: delete it when none may come (it must not outlive `asked`).
    static QTimer *answerApprovalWhenAsked(agent::AgentPanel *chat, bool allow, int *asked = nullptr);
    static void stopWhenAsked(agent::AgentPanel *chat);
    static QStringList journalPaths(agent::AgentPanel *chat, int turn = -2); // the journal's files (All by default)
    static int lastTurn(agent::AgentPanel *chat);
    static QString undo(agent::AgentPanel *chat);  // QODE's undo of the last turn: "" or an error
    static QString redo(agent::AgentPanel *chat);
    static QStringList messageRoles(agent::AgentPanel *chat);
    static QString lastReply(agent::AgentPanel *chat);
    static void editMessage(agent::AgentPanel *chat, int userMessage, const QString &newText); // the n-th user message
    static void restoreBefore(agent::AgentPanel *chat, int userMessage);
    static QString inputText(agent::AgentPanel *chat);
    static QString describe(agent::AgentPanel *chat); // its state in one line, for failure messages
    static void rejectFile(agent::AgentPanel *chat, int turn, const QString &path, const QString &ifAsked = QString());
    static QStringList rejectedNote(agent::AgentPanel *chat); // the files the next message tells the model about
    static QString restoredNote(agent::AgentPanel *chat);
    static QString lastNote(agent::AgentPanel *chat);
    static void stop(agent::AgentPanel *chat);
    static mcp::Manager *mcp(agent::AgentPanel *chat);
    // An approval answered "always for this chat" (run_command: the offered prefixes).
    static QTimer *grantForChatWhenAsked(agent::AgentPanel *chat, int *asked = nullptr);
    static QStringList chatGrants(agent::AgentPanel *chat);
    static void applyLastPlan(agent::AgentPanel *chat);
    static QVector<bool> liveOrLastPlan(agent::AgentPanel *chat); // the steps' done flags of the running or last reply
    static QString sessionId(agent::AgentPanel *chat);
    static void newChat(agent::AgentPanel *chat);
    static void loadChat(agent::AgentPanel *chat, const QString &id);
    static bool viewing(agent::AgentPanel *chat);
    static bool finishedElsewhere(agent::AgentPanel *chat); // "QODE finished in X" is offered
    static void openFinishedChat(agent::AgentPanel *chat);
    static QString rulesFile(agent::AgentPanel *chat);

private:
    static int userIndex(agent::AgentPanel *chat, int n);
};
