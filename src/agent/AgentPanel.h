#pragma once

#include "agent/AgentJournal.h"
#include "agent/AgentRun.h"
#include "agent/AgentSession.h"
#include "agent/AgentTools.h"
#include "ai/AiEnv.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QSet>
#include <QPointer>
#include <QWidget>

class AiInput;
class QodeTest; // tests/: reaches into the chat
class AiQuote;
class QEventLoop;
class QHBoxLayout;
class ClaudeClient;
class GeminiClient;
class LspManager;
class QTimer;
class QTextDocument;
class AiMentionPopup;
class EditorManager;
class QFrame;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

namespace mcp {
class Manager;
}
class Document;

namespace claudecode {
class AttachmentBar;
class ContextMeter;
class QueueList;
}

namespace agent {

class AgentRun;
class AgentTurnView;

// The AI panel's agent: describe a task and a Gemini or Claude model carries it out on its own with tool calls - it
// searches and reads the project, edits files (in their tab when open, else on disk), runs commands (after asking) and reports.
// Its chats are kept apart from the plan-and-edit chat (own folder, own format).
class AgentPanel : public QWidget
{
    Q_OBJECT
    friend class ::QodeTest;
public:
    explicit AgentPanel(QWidget *parent = nullptr);

    void setEditors(EditorManager *editors);
    void setProject(const QString &root);          // "" = no project
    void setGitRepo(bool isRepo);
    void setProjectFiles(const QStringList &absolutePaths);
    void setLsp(LspManager *lsp) { m_lsp = lsp; }
    // Set by MainWindow: runs the IDE tools (panels, theme, editor options, language servers; see AgentTools::Hooks::ide).
    void setIdeHandler(std::function<QJsonObject(const QString &, const QJsonObject &)> handler) { m_ide = std::move(handler); }
    // The hooks the Claude Code view's QODE tools run on (claudecode/QodeMcp): files, diagnostics, the code index and the
    // IDE, but no edits, saves or approvals (the CLI edits the files itself and asks the user before a call). `cancelled`
    // stops a diagnostics wait.
    AgentTools::Hooks ideHooks(std::function<bool()> cancelled);
    void focusInput();
    void editApiKey(); // the key of the current model's provider
    void editApiKeyFor(AiEnv::Provider provider);
    // The MCP Servers dialog (View menu, the header's MCP button, the /mcp card); `select` = a server to show.
    void showMcpServers(const QString &select = QString());
    // "Fix with QODE": a new chat (this one when it is empty) about an error. `quote` is the error as the user sees it in
    // their bubble (`quoteLead` tells the model where it is from), `files` the project-relative files it names (pointed
    // at), `request` the text the model gets after the quote (the lines around the error included). While a run is going
    // it waits in the input instead. `images` ({"mimeType", "data"}: a device screenshot) go with it.
    void startFix(const QString &display, const QString &request, const QStringList &files, const QString &quote, const QString &quoteLead,
                  const QJsonArray &images = {});
    // Code from other files that matches `query` (the codebase index's keyword ranking, no network, no waiting): at most
    // `maxSections` sections and `maxChars` characters, as "== path:first-last  symbol" and the lines. For the inline edit.
    QString relatedCode(const QString &query, const QString &excludeAbs, int maxSections, int maxChars) const;
    // The chip, a notification or the bar above the input: back to the chat QODE works in, or the one it finished in
    // while another chat was shown.
    void openFinishedChat();

signals:
    void openFileRequested(const QString &absolute, int line = 0);
    // A run ended by itself (not Stop) with nothing queued after it: `summary` says what it did.
    void runFinished(const QString &summary);
    void showRequested(); // its desktop notification was clicked
    void gitInitRequested();
    void projectChanged(); // the agent (or an undo) changed files: refresh git status and the file index

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // sessions
    void startNewChat();
    bool leaveRunningChat(); // asks before a running chat is left; false = stay
    void loadSession(const QString &id);
    void deleteCurrentChat();
    void saveSession();
    void rebuildHistoryMenu();
    void loadJournal();
    void saveJournal();
    // running
    void send();
    void sendNext();    // the first queued message, when no run is going
    void updateQueue();
    void addImages(const QList<QImage> &images); // pasted, dropped or picked: chips above the input
    void pickImages();
    // `quoteLead`: where the quote is from, for the model ("" = its earlier reply). `images`: {"mimeType", "data"}
    // objects that go ahead of the text.
    void startRun(const QString &display, const QString &request, const QStringList &mentioned, const QString &quote = QString(),
                  const QString &quoteLead = QString(), const QJsonArray &images = {});
    void askAbout(const QString &text); // "Ask about this": sent right away, the draft stays
    void setQuote(const QString &text); // "Quote this": goes with the next message ("" = none)
    bool runSlash(const QString &prompt);
    void addNote(const QString &text);
    void compact();
    void undoFromUi(int turn, const QString &what);
    void redoFromUi();
    // Edit an earlier message (the chat goes back to before it, QODE's changes since are undone) or only restore the
    // project to before it. `index` is the user message in m_session.messages.
    QString rulesFile() const; // the user's rules for the project, in QODE's project data ("" = no project)
    void editRules();
    bool canEdit(int index) const;
    bool canRestore(int index) const;
    void beginEdit(int index);
    void cancelEdit();
    void restoreTo(int index);
    QStringList revertFrom(int turn, QStringList *leftAlone); // undoes that turn and the later ones; the files changed since stay (their paths)
    QString collectDiagnostics(const QString &abs, QVector<Diag> *rows, bool afterEdit, bool settle, const std::function<bool()> &cancelled);
    // The document the language server checks for `abs`: its editor tab, else (with `open`) a copy loaded from the disk
    // in the background (m_background) so the chat's edits are checked without opening a tab; reloaded when the file
    // changed since. Closed when the run ends (closeBackgroundDocuments); a tab opened meanwhile takes over (LspManager).
    Document *lspDocument(const QString &abs, bool open);
    void closeBackgroundDocuments();
    bool writeText(const QString &abs, const QString &text);
    void updateSlash();
    void scheduleProjectChanged();
    // review: its view, when its cards offer Reject / Restore; last: the chat's last reply (a plan there offers Apply / Edit)
    QWidget *turnFooter(const Message &m, AgentTurnView *review, bool last);
    // Act / Plan / Ask (Session::mode): what the next message may do.
    void setMode(const QString &mode);
    void updateModeButton();
    void applyPlan(const Message &plan);
    // The explore tool (AgentTools::Hooks::explore): a nested run with the read-only tools and a fresh history, waited for
    // inside the parent's tool call.
    ToolResult runExplore(const QString &question, const QStringList &paths);
    // Several explore calls in one round (AgentTools::Hooks::exploreAhead): run side by side, answers kept for runExplore.
    void exploreAhead(const QVector<QPair<QString, QStringList>> &questions);
    struct ExploreJob {
        QPointer<AgentRun> run;
        QString answer, error;
        int calls = 0;
        QStringList trail; // the calls in words, for the row's details and the digest
        AgentRun::Usage used;
        bool done = false;
    };
    ExploreJob *startExplore(const QString &question, const QStringList &paths);
    void waitExplore(const QVector<ExploreJob *> &jobs);
    ToolResult finishExplore(ExploreJob *job);
    QVector<ToolResult> runExplores(const QVector<QPair<QString, QStringList>> &questions);
    void editPlan(const Message &plan);
    void rejectFile(int turn, const QString &path);
    void restoreFile(const QString &path);
    QWidget *summaryCard(const Message &m);
    QWidget *mcpCard();                // /mcp: the servers, live
    void rebuildMcpMenu();
    void updateMcpButton();
    void prepareMcpTools();
    void prepareToolGroups();            // the connected servers' tools for the next run
    void updateUsage();                // the header's meter: tokens, cache hits, cost (AgentPanelUsage.cpp)
    void updateMeter();                // the context ring by the model picker (AgentPanelUsage.cpp)
    void rebuildUsageMenu();
    void stop();
    void abandonRun();
    void setBusy(bool busy);
    void finishRun(const QString &error);
    // The approval card (AgentPanelApproval.cpp): AgentTools asks on the UI thread and waits in a local event loop
    // until the user answers, Stop is pressed or the chat goes away (Deny).
    bool approve(const QString &tool, const QString &title, const QString &detail, const QJsonObject &args, QString *note);
    void showCommandRules(); // the Command Permissions dialog (agent/CommandRulesDialog)
    void endApproval(int answer, const QString &note = QString());
    QString focusedFile() const;
    QStringList mentionedFiles(const QString &prompt) const;
    QString contextFor(const QStringList &mentioned) const;
    // mentions
    void updateMentions(const QString &query);
    void closeMentions();
    // @problems, @git, @terminal, @selection, @preview, @logcat (AgentPanelMentions.cpp): the popup's entries for a
    // query, the word an entry inserts, and the blocks they stand for when a message is sent ("" = none in it).
    QStringList specialMentions(const QString &query) const;
    static QString mentionValue(const QString &item);
    QString expandMentions(const QString &prompt);
    // view
    void rebuild(bool keepScroll = false); // keepScroll: stay where the user is (a card's Reject / Restore)
    QWidget *userBubble(const Message &m, int index);
    static QString turnKey(const Message &m);
    void wireTurn(AgentTurnView *view);
    QWidget *emptyHint();
    void followLink(const QUrl &url);
    void updateNotice();
    void recallPrompt(int delta); // Up / Down in the input: the chat's earlier messages
    void updateContext();
    AiEnv::Provider provider() const { return AiEnv::providerForModel(m_modelName); }
    void setModel(const QString &name);
    // setModel for a model the user picked: a switch to the other provider needs a new chat (asked first).
    void chooseModel(const QString &name);
    // A chat stays with the provider it was held with: after loading one, the model follows it.
    void followChatProvider();
    void updateModelButton();
    void rebuildModelMenu();
    void rebuildIndexMenu();
    void updateIndexButton();
    void applyTheme();
    QString relative(const QString &absolute) const;

    AgentTools m_tools;
    CodeIndex *m_index;            // the codebase index behind semantic_search
    mcp::Manager *m_mcp;           // MCP servers: more tools for the chat
    Journal m_journal;
    LspManager *m_lsp = nullptr;
    std::function<QJsonObject(const QString &, const QJsonObject &)> m_ide;
    GeminiClient *m_gemini;
    ClaudeClient *m_claude;
    int m_compactGen = 0;
    bool m_compacting = false;
    bool m_slash = false;
    QTimer *m_changedTimer;
    QTimer *m_clockTimer;         // ticks the elapsed time in the status line while busy
    AgentRun *m_run = nullptr;
    Store m_store;
    Session m_session;
    EditorManager *m_editors = nullptr;
    QString m_root;
    bool m_gitOk = false;
    bool m_keyOk = false;
    bool m_busy = false;
    // Messages written while a run is going: sent one by one when a run ends well. After Stop or an error the queue
    // waits ("Send now" sends one).
    struct Queued {
        QString prompt, quote, quoteLead;
        QJsonArray images;
    };
    QVector<Queued> m_queue;
    bool m_queueHeld = false, m_sendNow = false;
    claudecode::QueueList *m_queueList = nullptr;
    QStringList m_files;          // project-relative, for @-mentions
    QSet<QString> m_fileSet;
    QStringList m_allFiles;       // absolute, for the tools
    QSet<QString> m_alwaysAllow;  // tools the user allowed for the rest of this chat
    QStringList m_commandAllow;   // run_command prefixes allowed for the rest of this chat (agent/CommandRules)
    QStringList m_rejected;       // files whose edits were rejected on a card since the last message (told to the model)
    QString m_restored;           // a restore to before an earlier message since the last message (told to the model)
    int m_editIndex = -1;         // the message being edited, -1 = none
    QWidget *m_editBanner = nullptr;
    QLabel *m_editLabel = nullptr;
    struct Approval {
        enum { Deny, Once, Always, AlwaysProject };
        QEventLoop *loop = nullptr;
        int answer = Deny;
        QString note;             // Deny with a note: what the model is told instead
        QPointer<QWidget> card;
    };
    Approval *m_approval = nullptr; // the card waiting for the user (on approve()'s stack)
    QString m_status;
    int m_recallPos = 0;

    Message m_live;               // the assistant turn being written
    RequestStats m_liveRequest;   // its request being streamed (not in m_live.requestLog yet)
    AgentTurnView *m_liveView = nullptr;
    QPointer<AgentTurnView> m_lastTurn; // its Copy button is always shown
    // Another chat shown while a run goes on (m_session stays the running chat, its live turn and approval card are
    // kept hidden): read only, no actions, nothing can be sent from it.
    bool m_viewing = false;
    Session m_viewSession;
    void viewChat(const Session &s);
    void backToRunningChat();
    void endViewing();
    // The bar above the input: "QODE is working in X" (Back to It) while another chat is shown, "QODE finished in X"
    // (Open It) after the run ended there.
    QWidget *m_bgBanner = nullptr;
    QLabel *m_bgLabel = nullptr;
    QToolButton *m_bgOpen = nullptr, *m_bgClose = nullptr;
    QString m_bgId, m_bgTitle;
    bool m_bgDone = false;
    void updateBgBanner();
    void clearBgBanner();
    QHash<QString, QPointer<AgentTurnView>> m_turnViews; // the replies' views by turnKey, kept across rebuild()
    QElapsedTimer m_runClock;     // since the live turn started

    QToolButton *m_historyBtn, *m_keyBtn, *m_newBtn, *m_indexBtn, *m_mcpBtn, *m_usageBtn;
    claudecode::ContextMeter *m_meter = nullptr; // how full the context is; click compacts
    QPushButton *m_modelBtn;
    QToolButton *m_modeBtn = nullptr;     // Act / Plan / Ask
    QHash<QString, Document *> m_background; // lspDocument: files the chat checks without a tab
    QList<QPointer<AgentRun>> m_explores; // explore sub-tasks while they run (several side by side: exploreAhead)
    QHash<QString, ToolResult> m_exploreReady; // their answers, waiting for the round's explore calls
    QVector<Message::PlanStep> m_pendingPlan;  // Apply Plan: the steps for the run it starts (Message::plan)
    AgentRun::Usage m_subUsage;           // what this turn's explore sub-tasks used (added to the run's own usage)
    // Typing guard: while a run goes, the last key pressed in a code editor (when, in which document). An edit to that
    // document waits until the user pauses (waitForTypingPause).
    QElapsedTimer m_lastKey;
    QPointer<QTextDocument> m_lastKeyDoc;
    bool m_keyWatch = false;
    void waitForTypingPause(const QVector<AiEdits::Edit> &edits);
    void notifyRunEnd(const QString &error);
    QMenu *m_modelMenu;
    QLabel *m_modelIcon, *m_modelArrow, *m_modelText;
    QLineEdit *m_customModel = nullptr;
    QString m_modelName;
    QFrame *m_notice = nullptr;
    QLabel *m_noticeText;
    QPushButton *m_noticeBtn;
    QScrollArea *m_scroll;
    QWidget *m_list;
    QVBoxLayout *m_listLayout;
    QHBoxLayout *m_modelRow = nullptr;
    QHBoxLayout *m_noticeRow = nullptr;
    QVBoxLayout *m_bottom = nullptr;
    QLabel *m_context;
    AiInput *m_input;
    AiQuote *m_quote;
    QString m_quoteLead; // where the quote waiting in the input is from ("" = an earlier reply)
    QToolButton *m_send;
    QToolButton *m_attachBtn;            // pick pictures from disk (pasting or dropping them works too)
    claudecode::AttachmentBar *m_attach; // the pictures that go with the next message
    QFrame *m_inputBox;
    AiMentionPopup *m_popup;
    bool m_stick = true;          // the transcript follows new output until the user scrolls up
};

} // namespace agent
