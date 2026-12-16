#include "AgentPanel.h"
#include "filesystem/WatchGuard.h"
#include "app/DesktopNotify.h"
#include "platform/Platform.h"
#include "platform/AppPaths.h"
#include "history/LocalHistory.h"

#include "agent/AgentRun.h"
#include "agent/AgentToolHelpers.h"
#include "agent/AgentTurnView.h"
#include "agent/ProjectRulesDialog.h"
#include "claudecode/ClaudeCodeInfo.h"
#include "claudecode/ContextMeter.h"
#include "claudecode/ClaudeCodePrompt.h"
#include "dialogs/FileDialogs.h"
#include "mcp/McpClient.h"
#include "mcp/McpDialog.h"
#include "mcp/McpManager.h"
#include "ai/AiEdits.h"
#include "ai/AiEnv.h"
#include "ai/AiInput.h"
#include "ai/AiKeyDialog.h"
#include "ai/AiModels.h"
#include "ai/AiQuote.h"
#include "ai/AiWorkspace.h"
#include "ai/ClaudeClient.h"
#include "ai/GeminiClient.h"
#include "editor/CodeEditor.h"
#include "lsp/LspManager.h"
#include "lsp/LspServers.h"
#include "lsp/LspTypes.h"
#include "media/CopyButton.h"
#include "media/MarkdownView.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "palette/FuzzyMatcher.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"
#include "editor/TextEncoding.h"
#include "filesystem/FileManager.h"

#include <QActionGroup>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QKeyEvent>
#include <QApplication>
#include <QGuiApplication>
#include <QTextDocument>
#include <QWindow>
#include <QEventLoop>
#include <QFile>
#include <QDebug>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStyle>
#include <QTextCursor>
#include <QTextDocument>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace agent {

namespace {
using ModelInfo = AiModels::Info;
const auto &kClaudeModels = AiModels::kClaude;
const auto &kGeminiModels = AiModels::kGemini;
const struct {
    const char *id, *label;
} kEfforts[] = {{"low", "Low: quick and cheap"},
                {"medium", "Medium: balanced"},
                {"high", "High: more thorough"},
                {"xhigh", "Extra high: hard problems"},
                {"max", "Max: no limit on thinking"}};

// The chat's modes (Session::mode; "" = act). Plan and Ask run with AgentTools::setReadOnly.
const struct {
    const char *id, *label, *hint;
} kModes[] = {{"", QT_TRANSLATE_NOOP("agent::AgentPanel", "Act"), QT_TRANSLATE_NOOP("agent::AgentPanel", "reads, edits and runs (asks before commands)")},
              {"plan", QT_TRANSLATE_NOOP("agent::AgentPanel", "Plan"), QT_TRANSLATE_NOOP("agent::AgentPanel", "reads, then answers with a plan to apply; changes nothing")},
              {"ask", QT_TRANSLATE_NOOP("agent::AgentPanel", "Ask"), QT_TRANSLATE_NOOP("agent::AgentPanel", "reads and answers; changes nothing")}};

// Put in front of a message sent in Plan / Ask mode (it is part of `sent`, so the system prompt and the cached prefix
// stay the same whatever the mode).
QString modeInstruction(const QString &mode)
{
    if (mode == QLatin1String("plan"))
        return QStringLiteral("[Plan mode for this message: change nothing. Read and search the project as much as you need, then answer with a plan: "
                              "one or two sentences on the approach, then a Markdown checklist (\"- [ ] ...\") of concrete steps, each naming the files "
                              "and functions to change, then the risks and how to test it. Tools that edit, create, delete or run are refused in this "
                              "mode. The user applies the plan in a later message.]\n\n");
    if (mode == QLatin1String("ask"))
        return QStringLiteral("[Ask mode for this message: answer it; change nothing. Read and search the project as much as you need. Tools that "
                              "edit, create, delete or run are refused in this mode.]\n\n");
    return QString();
}

using AiModels::providerColor;
using AiModels::providerIcon;
QString modelLabel(const QString &id) { return AiModels::label(id); }

bool looksBinary(const QString &name)
{
    static const QSet<QString> bin = {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"), QStringLiteral("webp"),
                                      QStringLiteral("ico"), QStringLiteral("pdf"), QStringLiteral("zip"), QStringLiteral("gz"), QStringLiteral("jar"),
                                      QStringLiteral("ttf"), QStringLiteral("otf"), QStringLiteral("woff"), QStringLiteral("woff2"), QStringLiteral("mp3"),
                                      QStringLiteral("mp4"), QStringLiteral("wav"), QStringLiteral("so"), QStringLiteral("a"), QStringLiteral("o"),
                                      QStringLiteral("class"), QStringLiteral("deb"), QStringLiteral("exe"), QStringLiteral("bin"), QStringLiteral("lock")};
    return bin.contains(QFileInfo(name).suffix().toLower());
}

Diag toDiag(const QString &path, const LspDiagnostic &d)
{
    Diag x;
    x.path = path;
    x.line = d.startLine + 1;
    x.column = d.startColumn + 1;
    x.severity = d.severity;
    x.message = d.message;
    x.source = d.source;
    x.code = d.code;
    return x;
}

// `text`'s first (or last) `maxLines` lines, each clipped to `lineChars`, indented under the trace's first line.
QString traceLines(const QString &text, int maxLines, bool tail = false, int lineChars = 160)
{
    QStringList rows = text.split(QLatin1Char('\n'));
    while (!rows.isEmpty() && rows.last().trimmed().isEmpty())
        rows.removeLast();
    const int total = int(rows.size());
    if (total > maxLines)
        rows = tail ? rows.mid(total - maxLines) : rows.mid(0, maxLines);
    QString out;
    if (tail && total > maxLines)
        out += QStringLiteral("\n    … (%1 lines before)").arg(total - maxLines);
    for (QString r : rows) {
        if (r.size() > lineChars)
            r = r.left(lineChars) + QStringLiteral("…");
        out += QStringLiteral("\n    ") + r;
    }
    if (!tail && total > maxLines)
        out += QStringLiteral("\n    … (%1 more)").arg(total - maxLines);
    return out;
}

int lineCount(const QString &text)
{
    return text.isEmpty() ? 0 : int(text.count(QLatin1Char('\n'))) + (text.endsWith(QLatin1Char('\n')) ? 0 : 1);
}

// What a tool call showed the model, in a few lines: it is replayed in later turns (Message::digest), so the model
// does not read the same files or run the same searches again. Only data the model already got in this run, masked.
QString toolTrace(const QString &name, const QString &call, const ToolResult &r)
{
    const QJsonObject &o = r.response;
    const QString head = call.isEmpty() ? name : call;
    QString t;
    if (o.contains(QLatin1String("error")) && !r.hasChange) {
        t = QStringLiteral("- %1 → failed: %2").arg(head, o.value(QLatin1String("error")).toString().left(200));
    } else if (r.hasChange) {
        t = QStringLiteral("- %1 → %2 lines %3-%4 (+%5 -%6)")
                .arg(head, r.change.path)
                .arg(r.change.startLine)
                .arg(qMax(r.change.startLine, r.change.endLine))
                .arg(lineCount(r.change.after))
                .arg(lineCount(r.change.before));
    } else if (name == QLatin1String("read_file")) {
        const int start = o.value(QLatin1String("start_line")).toInt(), end = o.value(QLatin1String("end_line")).toInt();
        t = QStringLiteral("- %1 → lines %2-%3 of %4").arg(head).arg(start).arg(end).arg(o.value(QLatin1String("total_lines")).toInt());
        if (end - start < 60) // a small file or a function: enough to edit from without reading it again
            t += traceLines(o.value(QLatin1String("content")).toString(), 40);
    } else if (name == QLatin1String("search_text")) {
        t = QStringLiteral("- %1 → %2").arg(head, r.summary) + traceLines(o.value(QLatin1String("matches")).toString(), 8, false, 140);
    } else if (name == QLatin1String("semantic_search")) {
        QStringList heads;
        for (const QString &l : o.value(QLatin1String("results")).toString().split(QLatin1Char('\n')))
            if (l.startsWith(QLatin1String("== ")))
                heads << l.mid(3);
        t = QStringLiteral("- %1 → %2").arg(head, r.summary) + traceLines(heads.join(QLatin1Char('\n')), 6);
    } else if (name == QLatin1String("run_command") || name == QLatin1String("run_tests")) {
        QString out = o.value(QLatin1String("stdout")).toString();
        const QString err = o.value(QLatin1String("stderr")).toString();
        if (!err.trimmed().isEmpty())
            out += (out.isEmpty() ? QString() : QStringLiteral("\n")) + err;
        if (o.contains(QLatin1String("output")))
            out = o.value(QLatin1String("output")).toString();
        if (o.contains(QLatin1String("failures")))
            out = QString::fromUtf8(QJsonDocument(o.value(QLatin1String("failures")).toArray()).toJson(QJsonDocument::Compact)).left(800);
        t = QStringLiteral("- %1 → %2").arg(head, r.summary) + traceLines(out, 10, !o.contains(QLatin1String("failures")));
    } else if (name == QLatin1String("explore") && o.contains(QLatin1String("answer"))) {
        t = QStringLiteral("- %1 → %2").arg(head, r.summary) + traceLines(o.value(QLatin1String("answer")).toString(), 25);
    } else if (o.contains(QLatin1String("problems")) || o.contains(QLatin1String("diagnostics"))) {
        const QString rows = o.value(o.contains(QLatin1String("problems")) ? QLatin1String("problems") : QLatin1String("diagnostics")).toString();
        t = QStringLiteral("- %1 → %2").arg(head, r.summary) + traceLines(rows, 5);
    } else {
        t = QStringLiteral("- %1%2").arg(head, r.summary.isEmpty() ? QString() : QStringLiteral(" → ") + r.summary);
    }
    if (!r.ok && !t.contains(QLatin1String("failed")))
        t += QStringLiteral(" (failed)");
    return maskSecrets(t).left(2400);
}
} // namespace

AgentPanel::AgentPanel(QWidget *parent)
    : QWidget(parent)
    , m_index(new CodeIndex(this))
    , m_mcp(new mcp::Manager(this))
    , m_gemini(new GeminiClient(this))
    , m_claude(new ClaudeClient(this))
    , m_changedTimer(new QTimer(this))
    , m_clockTimer(new QTimer(this))
{
    setObjectName(QStringLiteral("agentRoot"));
    setAttribute(Qt::WA_StyledBackground); // the agent view has its own, darker background (Theme::agentView)
    m_changedTimer->setSingleShot(true);
    m_changedTimer->setInterval(400);
    connect(m_changedTimer, &QTimer::timeout, this, &AgentPanel::projectChanged);
    m_clockTimer->setInterval(1000);
    connect(m_clockTimer, &QTimer::timeout, this, &AgentPanel::updateContext);
    // --- header -------------------------------------------------------------------------------------------------
    auto *title = new QLabel(tr("QODE"), this);
    title->setObjectName(QStringLiteral("panelTitle"));
    m_historyBtn = new QToolButton(this);
    Icons::bind(m_historyBtn, QStringLiteral(":/new-icons/scroll-text.svg"));
    m_historyBtn->setToolTip(tr("Chats of this project"));
    m_historyBtn->setPopupMode(QToolButton::InstantPopup);
    m_historyBtn->setAutoRaise(true);
    auto *historyMenu = new QMenu(m_historyBtn);
    m_historyBtn->setMenu(historyMenu);
    connect(historyMenu, &QMenu::aboutToShow, this, &AgentPanel::rebuildHistoryMenu);
    m_keyBtn = new QToolButton(this);
    Icons::bind(m_keyBtn, QStringLiteral(":/new-icons/key.svg"));
    m_keyBtn->setToolTip(tr("API keys (Gemini, Claude)"));
    m_keyBtn->setAutoRaise(true);
    m_keyBtn->setPopupMode(QToolButton::InstantPopup);
    auto *keyMenu = new QMenu(m_keyBtn);
    m_keyBtn->setMenu(keyMenu);
    connect(keyMenu, &QMenu::aboutToShow, this, [this, keyMenu] {
        keyMenu->clear();
        const Theme t = Theme::byName(SettingsManager::instance().theme()).agentView();
        for (AiEnv::Provider p : {AiEnv::Provider::Claude, AiEnv::Provider::Gemini}) {
            const bool claude = p == AiEnv::Provider::Claude;
            const bool has = !AiEnv::apiKey(p, m_root).isEmpty();
            QAction *a = keyMenu->addAction(Icons::tinted(claude ? QStringLiteral(":/new-icons/claude.svg") : QStringLiteral(":/new-icons/gemini.svg"),
                                                          claude ? t.brandClaude : t.brandGemini),
                                            has ? tr("%1 API key ✓").arg(AiEnv::providerName(p)) : tr("%1 API key…").arg(AiEnv::providerName(p)));
            connect(a, &QAction::triggered, this, [this, p] { editApiKeyFor(p); });
        }
    });
    m_indexBtn = new QToolButton(this);
    Icons::bind(m_indexBtn, QStringLiteral(":/new-icons/search.svg"));
    m_indexBtn->setAutoRaise(true);
    m_indexBtn->setPopupMode(QToolButton::InstantPopup);
    auto *indexMenu = new QMenu(m_indexBtn);
    indexMenu->setToolTipsVisible(true);
    m_indexBtn->setMenu(indexMenu);
    connect(indexMenu, &QMenu::aboutToShow, this, &AgentPanel::rebuildIndexMenu);
    connect(m_index, &CodeIndex::statusChanged, this, &AgentPanel::updateIndexButton);
    updateIndexButton();
    m_mcpBtn = new QToolButton(this);
    Icons::bind(m_mcpBtn, QStringLiteral(":/new-icons/server.svg"));
    m_mcpBtn->setAutoRaise(true);
    m_mcpBtn->setPopupMode(QToolButton::InstantPopup);
    auto *mcpMenu = new QMenu(m_mcpBtn);
    mcpMenu->setToolTipsVisible(true);
    m_mcpBtn->setMenu(mcpMenu);
    connect(mcpMenu, &QMenu::aboutToShow, this, &AgentPanel::rebuildMcpMenu);
    connect(m_mcp, &mcp::Manager::changed, this, &AgentPanel::updateMcpButton);
    updateMcpButton();

    m_usageBtn = new QToolButton(this);
    m_usageBtn->setObjectName(QStringLiteral("aiUsage"));
    m_usageBtn->setAutoRaise(true);
    m_usageBtn->setPopupMode(QToolButton::InstantPopup);
    m_usageBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    useTabularDigits(m_usageBtn);
    auto *usageMenu = new QMenu(m_usageBtn);
    m_usageBtn->setMenu(usageMenu);
    connect(usageMenu, &QMenu::aboutToShow, this, &AgentPanel::rebuildUsageMenu);
    m_usageBtn->hide();

    m_newBtn = new QToolButton(this);
    Icons::bind(m_newBtn, QStringLiteral(":/new-icons/plus.svg"));
    m_newBtn->setToolTip(tr("New chat"));
    m_newBtn->setAutoRaise(true);

    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("agentHeader"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(0, 0, 4, 0);
    hl->addWidget(title, 1);
    hl->addWidget(m_usageBtn);
    hl->addWidget(m_indexBtn);
    hl->addWidget(m_mcpBtn);
    hl->addWidget(m_keyBtn);
    hl->addWidget(m_historyBtn);
    hl->addWidget(m_newBtn);

    // --- model --------------------------------------------------------------------------------------------------
    m_modelName = SettingsManager::instance().aiModel();
    m_modelBtn = new QPushButton(this);
    m_modelBtn->setObjectName(QStringLiteral("aiModel"));
    m_modelBtn->setToolTip(tr("Model: a Claude or Gemini model, or type any model id"));
    m_modelBtn->setCursor(Qt::PointingHandCursor);
    {
        auto *bl = new QHBoxLayout(m_modelBtn);
        bl->setContentsMargins(12, 0, 10, 0);
        bl->setSpacing(8);
        m_modelIcon = new QLabel(m_modelBtn);
        m_modelIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_modelIcon->setFixedSize(16, 16);
        bl->addWidget(m_modelIcon);
        m_modelText = new QLabel(m_modelBtn);
        m_modelText->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_modelText->setObjectName(QStringLiteral("aiModelText"));
        bl->addWidget(m_modelText, 1);
        m_modelArrow = new QLabel(m_modelBtn);
        m_modelArrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_modelArrow->setFixedSize(14, 14);
        bl->addWidget(m_modelArrow);
    }
    m_modelMenu = new QMenu(m_modelBtn);
    m_modelBtn->setMenu(m_modelMenu);
    connect(m_modelMenu, &QMenu::aboutToShow, this, &AgentPanel::rebuildModelMenu);
    auto *modelLabel = new QLabel(tr("Model"), this);
    modelLabel->setObjectName(QStringLiteral("aiWho"));
    auto *modelRow = m_modelRow = new QHBoxLayout;
    modelRow->setContentsMargins(10, 10, 10, 6);
    modelRow->setSpacing(12);
    modelRow->addWidget(modelLabel);
    modelRow->addWidget(m_modelBtn, 1);
    m_modeBtn = new QToolButton(this);
    m_modeBtn->setObjectName(QStringLiteral("aiMode"));
    m_modeBtn->setPopupMode(QToolButton::InstantPopup);
    m_modeBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_modeBtn->setCursor(Qt::PointingHandCursor);
    m_modeBtn->setMenu(new QMenu(m_modeBtn));
    for (const auto &c : kModes) {
        const QString id = QString::fromLatin1(c.id);
        QAction *a = m_modeBtn->menu()->addAction(QStringLiteral("%1  —  %2").arg(tr(c.label), tr(c.hint)));
        a->setCheckable(true);
        a->setData(id);
        connect(a, &QAction::triggered, this, [this, id] { setMode(id); });
    }
    modelRow->addWidget(m_modeBtn);
    m_meter = new claudecode::ContextMeter(this);
    connect(m_meter, &QToolButton::clicked, this, &AgentPanel::compact);
    modelRow->addWidget(m_meter);
    setModel(m_modelName);

    // --- notice -------------------------------------------------------------------------------------------------
    m_notice = new QFrame(this);
    m_notice->setObjectName(QStringLiteral("aiNotice"));
    m_noticeText = new QLabel(m_notice);
    m_noticeText->setWordWrap(true);
    m_noticeText->setTextFormat(Qt::RichText);
    m_noticeBtn = new QPushButton(m_notice);
    auto *nl = new QVBoxLayout(m_notice);
    nl->setContentsMargins(10, 8, 10, 8);
    nl->setSpacing(6);
    nl->addWidget(m_noticeText);
    nl->addWidget(m_noticeBtn, 0, Qt::AlignLeft);
    connect(m_noticeBtn, &QPushButton::clicked, this, [this] {
        if (!m_gitOk && !m_root.isEmpty())
            emit gitInitRequested();
        else
            editApiKey();
    });

    // --- transcript ---------------------------------------------------------------------------------------------
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list = new QWidget;
    m_list->setObjectName(QStringLiteral("aiList"));
    m_listLayout = new QVBoxLayout(m_list);
    m_listLayout->setContentsMargins(10, 8, 10, 8);
    m_listLayout->setSpacing(10);
    m_listLayout->addStretch(1);
    m_scroll->setWidget(m_list);
    // Follow the output while the user is at the bottom; scrolling up pauses that.
    QScrollBar *bar = m_scroll->verticalScrollBar();
    connect(bar, &QScrollBar::valueChanged, this, [this, bar](int v) { m_stick = v >= bar->maximum() - 24; });
    connect(bar, &QScrollBar::rangeChanged, this, [this, bar] {
        if (m_stick)
            bar->setValue(bar->maximum());
    });

    // --- input --------------------------------------------------------------------------------------------------
    m_context = new QLabel(this);
    m_context->setObjectName(QStringLiteral("aiWho"));
    useTabularDigits(m_context);
    m_input = new AiInput(this);
    m_input->setPlaceholderText(tr("Ask QODE anything…  @ points at a file"));
    m_send = new QToolButton(this);
    m_send->setObjectName(QStringLiteral("aiSend"));
    m_send->setCursor(Qt::PointingHandCursor);
    // Fixed so the radius below always makes a circle, whatever the zoom. The radius is just under half: zoom rounds both
    // numbers, and a radius over half the side (14px -> 20 on a 39px button at 140%) makes Qt drop it and draw a square.
    m_send->setFixedSize(28, 28);
    m_inputBox = new QFrame(this);
    m_inputBox->setObjectName(QStringLiteral("aiInputBox"));
    m_quote = new AiQuote(m_inputBox, true);
    m_quote->hide();
    connect(m_quote, &AiQuote::removed, this, [this] {
        setQuote(QString());
        m_input->setFocus();
    });
    // Pictures (a screenshot of a bug, a design to build) go with the message; both providers read images.
    m_attach = new claudecode::AttachmentBar(m_inputBox);
    m_attachBtn = new QToolButton(m_inputBox);
    m_attachBtn->setObjectName(QStringLiteral("aiAttach"));
    m_attachBtn->setAutoRaise(true);
    m_attachBtn->setCursor(Qt::PointingHandCursor);
    m_attachBtn->setToolTip(tr("Attach images (or paste / drop them into the input)"));
    m_attachBtn->setFixedSize(28, 28);
    auto *ibCol = new QVBoxLayout(m_inputBox);
    ibCol->setContentsMargins(8, 4, 6, 4);
    ibCol->setSpacing(2);
    auto *ib = new QHBoxLayout;
    ib->setSpacing(6);
    ib->addWidget(m_input, 1);
    ib->addWidget(m_attachBtn, 0, Qt::AlignVCenter);
    ib->addWidget(m_send, 0, Qt::AlignVCenter);
    ibCol->addWidget(m_quote);
    ibCol->addWidget(m_attach);
    ibCol->addLayout(ib);
    m_input->installEventFilter(this); // focus outlines the box
    m_input->setAcceptsImages(true);
    connect(m_input, &AiInput::imagesPasted, this, &AgentPanel::addImages);
    connect(m_attachBtn, &QToolButton::clicked, this, &AgentPanel::pickImages);

    auto *bottom = m_bottom = new QVBoxLayout;
    bottom->setContentsMargins(10, 4, 10, 10);
    bottom->setSpacing(4);
    bottom->addWidget(m_context);
    m_queueList = new claudecode::QueueList(this);
    connect(m_queueList, &claudecode::QueueList::removeRequested, this, [this](int i) {
        if (i >= 0 && i < m_queue.size())
            m_queue.removeAt(i);
        updateQueue();
    });
    connect(m_queueList, &claudecode::QueueList::sendNowRequested, this, [this](int i) {
        if (i < 0 || i >= m_queue.size())
            return;
        m_queue.move(i, 0);
        if (m_busy) {
            m_sendNow = true;
            stop();
        } else {
            sendNext();
        }
    });
    bottom->addWidget(m_queueList);
    // Editing an earlier message: what sending will do, and a way out.
    m_editBanner = new QWidget(this);
    auto *eb = new QHBoxLayout(m_editBanner);
    eb->setContentsMargins(4, 0, 0, 0);
    eb->setSpacing(6);
    m_editLabel = new QLabel(m_editBanner);
    m_editLabel->setObjectName(QStringLiteral("aiWho"));
    m_editLabel->setWordWrap(true);
    auto *editCancel = new QToolButton(m_editBanner);
    editCancel->setText(tr("Cancel"));
    editCancel->setAutoRaise(true);
    editCancel->setCursor(Qt::PointingHandCursor);
    editCancel->setToolTip(tr("Stop editing (Esc)"));
    connect(editCancel, &QToolButton::clicked, this, &AgentPanel::cancelEdit);
    eb->addWidget(m_editLabel, 1);
    eb->addWidget(editCancel, 0, Qt::AlignTop);
    m_editBanner->hide();
    m_bgBanner = new QWidget(this);
    auto *bb = new QHBoxLayout(m_bgBanner);
    bb->setContentsMargins(4, 0, 0, 0);
    bb->setSpacing(6);
    m_bgLabel = new QLabel(m_bgBanner);
    m_bgLabel->setObjectName(QStringLiteral("aiWho"));
    m_bgLabel->setWordWrap(true);
    m_bgOpen = new QToolButton(m_bgBanner);
    m_bgOpen->setAutoRaise(true);
    m_bgOpen->setCursor(Qt::PointingHandCursor);
    connect(m_bgOpen, &QToolButton::clicked, this, &AgentPanel::openFinishedChat);
    m_bgClose = new QToolButton(m_bgBanner);
    m_bgClose->setText(tr("Dismiss"));
    m_bgClose->setAutoRaise(true);
    m_bgClose->setCursor(Qt::PointingHandCursor);
    connect(m_bgClose, &QToolButton::clicked, this, &AgentPanel::clearBgBanner);
    bb->addWidget(m_bgLabel, 1);
    bb->addWidget(m_bgOpen, 0, Qt::AlignTop);
    bb->addWidget(m_bgClose, 0, Qt::AlignTop);
    m_bgBanner->hide();
    bottom->addWidget(m_bgBanner);
    bottom->addWidget(m_editBanner);
    bottom->addWidget(m_inputBox);

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(header);
    lay->addLayout(modelRow);
    m_noticeRow = new QHBoxLayout;
    m_noticeRow->addWidget(m_notice);
    lay->addLayout(m_noticeRow);
    lay->addWidget(m_scroll, 1);
    lay->addLayout(bottom);

    m_popup = new AiMentionPopup(this);
    m_popup->hide();

    // --- wiring -------------------------------------------------------------------------------------------------
    connect(m_newBtn, &QToolButton::clicked, this, &AgentPanel::startNewChat);
    connect(&DesktopNotify::instance(), &DesktopNotify::activated, this, [this](const QString &key) {
        if (key.startsWith(QStringLiteral("qode-chat-%1-").arg(quintptr(this), 0, 16)))
            emit showRequested();
    });
    // Back in the window: the notice about a finished run said what is on screen now.
    connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, [this] {
        if (window()->isActiveWindow())
            DesktopNotify::instance().close(QStringLiteral("qode-chat-%1-finished").arg(quintptr(this), 0, 16));
    });
    connect(m_send, &QToolButton::clicked, this, [this] {
        // While a run goes the button stops it, unless something is written: then it queues that.
        if (m_busy && m_input->toPlainText().trimmed().isEmpty() && !m_attach->hasImages())
            stop();
        else
            send();
    });
    connect(m_input, &AiInput::sendRequested, this, &AgentPanel::send);
    connect(m_input, &AiInput::mentionQuery, this, &AgentPanel::updateMentions);
    connect(m_input, &AiInput::mentionClosed, this, &AgentPanel::closeMentions);
    connect(m_input, &AiInput::textChanged, this, [this] {
        updateSlash();
        updateMeter(); // the draft counts toward the next request
    });
    connect(m_input, &AiInput::historyRequested, this, &AgentPanel::recallPrompt);
    connect(m_input, &AiInput::mentionKey, this, [this](int key) {
        if (m_slash && key != Qt::Key_Up && key != Qt::Key_Down && key != Qt::Key_Escape && m_popup->count()) {
            const QString cmd = m_popup->current().section(QLatin1Char(' '), 0, 0);
            const bool exact = m_input->toPlainText().trimmed() == cmd;
            closeMentions();
            if (exact) {
                send();
            } else {
                m_input->setPlainText(cmd);
                QTextCursor c = m_input->textCursor();
                c.movePosition(QTextCursor::End);
                m_input->setTextCursor(c);
            }
            return;
        }
        if (key == Qt::Key_Up)
            m_popup->step(-1);
        else if (key == Qt::Key_Down)
            m_popup->step(1);
        else if (key == Qt::Key_Escape)
            closeMentions();
        else if (m_popup->count()) {
            m_input->completeMention(mentionValue(m_popup->current()));
            closeMentions();
        } else {
            closeMentions();
        }
    });
    connect(m_popup, &AiMentionPopup::chosen, this, [this](const QString &p) {
        if (m_slash) {
            closeMentions();
            m_input->setPlainText(p.section(QLatin1Char(' '), 0, 0));
            m_input->setFocus();
            return;
        }
        m_input->completeMention(mentionValue(p));
        closeMentions();
        m_input->setFocus();
    });

    AgentTools::Hooks hooks;
    hooks.readFile = [this](const QString &abs, QString *text) { return m_editors && AiWorkspace(m_editors, m_root).readFile(abs, text); };
    hooks.apply = [this](const QVector<AiEdits::Edit> &edits) {
        waitForTypingPause(edits);
        if (!m_editors)
            return QVector<AiEdits::Outcome>();
        const QVector<AiEdits::Outcome> out = AiWorkspace(m_editors, m_root).apply(edits);
        scheduleProjectChanged(); // files without a tab were written to disk: the Explorer, git and the index follow
        return out;
    };
    hooks.projectFiles = [this] { return m_allFiles; };
    hooks.openFiles = [this] {
        QVector<QPair<QString, bool>> out;
        if (m_editors)
            for (const QString &p : m_editors->openFilePaths()) {
                Document *d = m_editors->documentForPath(p);
                if (Platform::isUnder(p, m_root))
                    out.append({p, d && d->isModified()});
            }
        return out;
    };
    hooks.saveFiles = [this](const QStringList &paths) {
        if (!m_editors)
            return;
        const LocalHistory::Reason reason(LocalHistory::Kind::QodeEdit);
        bool any = false;
        for (const QString &p : paths)
            if (Document *d = m_editors->documentForPath(p))
                any = m_editors->saveQuietly(d) || any;
        if (any)
            scheduleProjectChanged();
    };
    hooks.pathDeleted = [this](const QString &p) {
        if (m_editors)
            m_editors->closeDocumentsUnder(p);
    };
    hooks.pathMoved = [this](const QString &from, const QString &to) {
        LocalHistory::pathMoved(from, to);
        if (m_editors)
            m_editors->pathRenamed(from, to);
    };
    hooks.changed = [this] { scheduleProjectChanged(); };
    hooks.approve = [this](const QString &tool, const QString &title, const QString &detail, const QJsonObject &args, QString *note) {
        return approve(tool, title, detail, args, note);
    };
    hooks.diagnostics = [this](const QString &abs, QVector<Diag> *rows, bool afterEdit, bool settle) {
        return collectDiagnostics(abs, rows, afterEdit, settle, [this] { return m_tools.cancelled(); });
    };
    hooks.knownDiagnostics = [this](const QString &abs, QVector<Diag> *rows) {
        Document *d = m_editors && m_lsp ? lspDocument(abs, false) : nullptr;
        if (!d || m_lsp->diagnosticsVersion(d) < 0)
            return false;
        for (const LspDiagnostic &x : m_lsp->diagnostics(abs))
            rows->append(toDiag(abs, x));
        return true;
    };
    hooks.checksFile = [this](const QString &abs) {
        Document *d = m_editors && m_lsp ? lspDocument(abs, false) : nullptr;
        if (!d || !m_lsp->tracks(d))
            return false;
        if (m_lsp->isServed(d))
            return true;
        // Not open on its server yet: only worth a wait while the server is starting (a missing one never answers).
        const LspServerSpec *spec = LspServers::forFile(abs);
        for (const LspManager::ServerState &s : m_lsp->servers(false))
            if (spec && s.id == spec->id)
                return s.status == LspManager::Status::Starting;
        return false;
    };
    hooks.ide = [this](const QString &action, const QJsonObject &args) {
        return m_ide ? m_ide(action, args) : QJsonObject{{"error", "the IDE cannot be controlled right now"}};
    };
    hooks.codeSearch = [this](const QString &query, const QString &scope, int max, QString *note) {
        QHash<QString, QString> unsaved; // the index reads the disk; edits still in the tabs are searched as they are
        if (m_editors)
            for (const QString &p : m_editors->openFilePaths()) {
                Document *d = m_editors->documentForPath(p);
                if (d && d->isModified() && Platform::isUnder(p, m_root) && !AiEnv::isSensitive(p))
                    unsaved.insert(relative(p), d->text());
            }
        return m_index->search(query, scope, max, unsaved, note);
    };
    hooks.explore = [this](const QString &question, const QStringList &paths) { return runExplore(question, paths); };
    hooks.exploreAhead = [this](const QVector<QPair<QString, QStringList>> &questions) { exploreAhead(questions); };
    hooks.planProgress = [this](const QList<int> &steps, QString *summary) -> QString {
        if (!m_run || m_live.plan.isEmpty())
            return QStringLiteral("no plan is being carried out in this turn");
        for (int n : steps)
            if (n < 1 || n > m_live.plan.size())
                return QStringLiteral("there is no step %1 (the plan has %2)").arg(n).arg(m_live.plan.size());
        int done = 0;
        for (int n : steps)
            m_live.plan[n - 1].done = true;
        for (const Message::PlanStep &st : std::as_const(m_live.plan))
            done += st.done ? 1 : 0;
        if (m_liveView)
            m_liveView->setPlan(m_live.plan);
        *summary = QStringLiteral("%1 of %2 steps done").arg(done).arg(m_live.plan.size());
        return {};
    };
    m_tools.setHooks(hooks);

    // Undo / redo reach the files through the editor tabs, so open documents stay in sync with the disk.
    FileAccess io;
    io.read = [this](const QString &abs, QString *text) {
        if (m_editors)
            if (Document *d = m_editors->documentForPath(abs)) {
                *text = d->text();
                return true;
            }
        return QFileInfo(abs).isFile() && FileManager::readText(abs, text);
    };
    io.write = [this](const QString &abs, const QString &text) { return writeText(abs, text); };
    io.remove = [this](const QString &abs) {
        if (m_editors)
            m_editors->closeDocumentsUnder(abs);
        LocalHistory::recordDisk(abs, LocalHistory::Kind::BeforeDelete);
        return QFile::remove(abs);
    };
    io.trash = [this](const QString &abs, QString *inTrash) {
        if (m_editors)
            m_editors->closeDocumentsUnder(abs);
        LocalHistory::recordDisk(abs, LocalHistory::Kind::BeforeDelete);
        return QFile::moveToTrash(abs, inTrash);
    };
    io.rename = [this](const QString &from, const QString &to) {
        QDir().mkpath(QFileInfo(to).absolutePath());
        const WatchGuard::Scope guard(from); // Windows: nothing below a folder may be watched while it moves
        if (!QDir().rename(from, to))
            return false;
        LocalHistory::pathMoved(from, to);
        if (m_editors)
            m_editors->pathRenamed(from, to);
        return true;
    };
    m_journal.setAccess(io);
    m_tools.setJournal(&m_journal);

    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, &AgentPanel::applyTheme);

    applyTheme();
    setBusy(false);
    updateNotice();
    rebuild();
}

void AgentPanel::setEditors(EditorManager *editors)
{
    m_editors = editors;
    connect(editors, &EditorManager::currentChanged, this, &AgentPanel::updateContext);
    connect(editors, &EditorManager::documentSaved, this, [this](Document *doc) {
        if (!doc->isUntitled())
            m_index->fileChanged(doc->filePath());
    });
    updateContext();
}

void AgentPanel::editApiKey()
{
    editApiKeyFor(provider());
}

void AgentPanel::editApiKeyFor(AiEnv::Provider p)
{
    AiKeyDialog dlg(p, this);
    dlg.exec();
    updateNotice();
    m_index->keyChanged();
}

void AgentPanel::focusInput()
{
    updateNotice();
    if (!m_busy) { // the model may have been changed in another window; not to another provider mid-chat
        const QString global = SettingsManager::instance().aiModel();
        if (m_session.messages.isEmpty() || AiEnv::providerForModel(global) == provider())
            setModel(global);
    }
    m_input->setFocus();
}

QString AgentPanel::relative(const QString &absolute) const
{
    return m_root.isEmpty() ? absolute : QDir(m_root).relativeFilePath(absolute);
}

void AgentPanel::setModel(const QString &name)
{
    const QString m = name.trimmed();
    if (m.isEmpty())
        return;
    m_modelName = m;
    SettingsManager::instance().setAiModel(m);
    updateModelButton();
    if (m_notice) // the provider, and with it the key, may have changed
        updateNotice();
}

void AgentPanel::chooseModel(const QString &name)
{
    const QString m = name.trimmed();
    if (m.isEmpty() || m == m_modelName)
        return;
    const AiEnv::Provider from = provider(), to = AiEnv::providerForModel(m);
    // The two providers keep different histories (Claude's thinking blocks are bound to its own conversation), so a
    // chat never moves between them.
    if (to == from || m_session.messages.isEmpty()) {
        setModel(m);
        return;
    }
    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(tr("New chat required"));
    box.setText(tr("Switching from %1 to %2 requires a new chat.").arg(AiEnv::providerName(from), AiEnv::providerName(to)));
    box.setInformativeText(tr("A chat stays with the provider it was started with. This chat is kept in the chat history, "
                              "where you can go back to it."));
    QPushButton *start = box.addButton(tr("Start New Chat"), QMessageBox::AcceptRole);
    box.addButton(tr("Cancel"), QMessageBox::RejectRole);
    box.setDefaultButton(start);
    box.exec();
    if (box.clickedButton() != start)
        return;
    setModel(m);
    startNewChat();
}

void AgentPanel::followChatProvider()
{
    if (!m_session.messages.isEmpty() && !m_session.model.trimmed().isEmpty()
        && AiEnv::providerForModel(m_session.model) != provider())
        setModel(m_session.model);
}

void AgentPanel::updateModelButton()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme()).agentView();
    QString text = modelLabel(m_modelName);
    if (provider() == AiEnv::Provider::Claude && !ClaudeClient::effortFor(m_modelName, SettingsManager::instance().aiEffort()).isEmpty())
        text += QStringLiteral("  ·  ") + ClaudeClient::effortFor(m_modelName, SettingsManager::instance().aiEffort());
    m_modelText->setText(text);
    m_modelIcon->setPixmap(Icons::pixmap(providerIcon(provider()), providerColor(t, provider()), 16));
}

void AgentPanel::rebuildModelMenu()
{
    m_modelMenu->clear();
    m_modelMenu->setMinimumWidth(m_modelBtn->width());
    const Theme t = Theme::byName(SettingsManager::instance().theme()).agentView();
    auto *group = new QActionGroup(m_modelMenu);
    bool known = false;
    auto addModels = [&](AiEnv::Provider p, const ModelInfo *models, int count) {
        const QIcon icon = Icons::tinted(providerIcon(p), providerColor(t, p));
        m_modelMenu->addSection(AiEnv::providerName(p));
        for (int i = 0; i < count; ++i) {
            const QString id = QString::fromLatin1(models[i].id);
            QString label = QString::fromLatin1(models[i].label);
            if (*models[i].hint)
                label += QStringLiteral("  —  ") + QString::fromLatin1(models[i].hint);
            QAction *a = m_modelMenu->addAction(icon, label);
            a->setToolTip(id);
            a->setCheckable(true);
            a->setActionGroup(group);
            a->setChecked(id == m_modelName);
            if (id == m_modelName) { // the icon takes the place of the check mark
                QFont f = a->font();
                f.setBold(true);
                a->setFont(f);
            }
            known = known || id == m_modelName;
            connect(a, &QAction::triggered, this, [this, id] { chooseModel(id); });
        }
    };
    addModels(AiEnv::Provider::Claude, kClaudeModels, int(std::size(kClaudeModels)));
    addModels(AiEnv::Provider::Gemini, kGeminiModels, int(std::size(kGeminiModels)));
    if (!known) { // a typed-in model id
        m_modelMenu->addSeparator();
        QAction *a = m_modelMenu->addAction(Icons::tinted(providerIcon(provider()), providerColor(t, provider())), m_modelName);
        a->setCheckable(true);
        a->setActionGroup(group);
        a->setChecked(true);
        QFont f = a->font();
        f.setBold(true);
        a->setFont(f);
    }

    if (provider() == AiEnv::Provider::Claude) {
        const QString current = ClaudeClient::effortFor(m_modelName, SettingsManager::instance().aiEffort());
        if (!current.isEmpty()) {
            m_modelMenu->addSeparator();
            QMenu *effort = m_modelMenu->addMenu(tr("Effort: %1").arg(current));
            effort->setToolTipsVisible(true);
            auto *eg = new QActionGroup(effort);
            for (const auto &e : kEfforts) {
                const QString id = QString::fromLatin1(e.id);
                const QString accepted = ClaudeClient::effortFor(m_modelName, id);
                QAction *a = effort->addAction(tr(e.label));
                a->setCheckable(true);
                a->setActionGroup(eg);
                a->setChecked(id == current);
                a->setEnabled(accepted == id); // older models do not know every level
                connect(a, &QAction::triggered, this, [this, id] {
                    SettingsManager::instance().setAiEffort(id);
                    updateModelButton();
                });
            }
        }
    }

    // Windows: run_command's shell (PowerShell, or Git Bash when Git has one). Unix has only bash: no menu.
    const QList<Platform::ChatShell> shells = Platform::chatShells();
    if (shells.size() > 1) {
        const Platform::ChatShell current = Platform::chatShell(SettingsManager::instance().aiShell());
        m_modelMenu->addSeparator();
        QMenu *shellMenu = m_modelMenu->addMenu(tr("Commands run in: %1").arg(current.name));
        shellMenu->setToolTipsVisible(true);
        auto *sg = new QActionGroup(shellMenu);
        for (const Platform::ChatShell &s : shells) {
            QAction *a = shellMenu->addAction(s.name);
            a->setToolTip(QDir::toNativeSeparators(s.program));
            a->setCheckable(true);
            a->setActionGroup(sg);
            a->setChecked(s.id == current.id);
            const QString id = s.id;
            connect(a, &QAction::triggered, this, [id] { SettingsManager::instance().setAiShell(id); });
        }
    }

    m_modelMenu->setToolTipsVisible(true);
    m_modelMenu->addSeparator();
    connect(m_modelMenu->addAction(tr("Command Permissions…")), &QAction::triggered, this, &AgentPanel::showCommandRules);
    QAction *explore = m_modelMenu->addAction(tr("Research Questions on the Chat's Model"));
    explore->setCheckable(true);
    explore->setChecked(SettingsManager::instance().aiExploreWithChatModel());
    explore->setToolTip(tr("QODE hands broad questions about the project to a helper that only reads. It runs on %1 unless this is on.")
                            .arg(provider() == AiEnv::Provider::Claude ? QStringLiteral("Claude Haiku 5.5") : QStringLiteral("Gemini 3.5 Flash-Lite")));
    connect(explore, &QAction::toggled, this, [](bool on) { SettingsManager::instance().setAiExploreWithChatModel(on); });

    m_modelMenu->addSeparator();
    auto *wa = new QWidgetAction(m_modelMenu);
    auto *holder = new QWidget;
    auto *hl = new QHBoxLayout(holder);
    hl->setContentsMargins(6, 4, 6, 4);
    m_customModel = new QLineEdit(holder);
    m_customModel->setObjectName(QStringLiteral("aiCustomModel"));
    m_customModel->setPlaceholderText(tr("Other model id (claude-… or gemini-…), then Enter"));
    m_customModel->setClearButtonEnabled(true);
    hl->addWidget(m_customModel);
    wa->setDefaultWidget(holder);
    m_modelMenu->addAction(wa);
    connect(m_customModel, &QLineEdit::returnPressed, this, [this] {
        const QString id = m_customModel->text();
        m_modelMenu->close();
        chooseModel(id);
    });
}

// --- codebase index -----------------------------------------------------------------------------------------------

void AgentPanel::updateIndexButton()
{
    const CodeIndex::Status st = m_index->status();
    QString tip = tr("Codebase index: lets QODE find code by what it does");
    if (m_root.isEmpty())
        tip += tr("\nOpen a project to index it.");
    else if (st.building)
        tip += tr("\nIndexing the project…");
    else
        tip += tr("\n%1 files, %2 sections").arg(QLocale().toString(st.files), QLocale().toString(st.sections));
    if (st.embeddingsOn && st.hasKey && st.sections > 0 && !st.building)
        tip += tr("\nMeaning: %1 of %2 sections").arg(QLocale().toString(st.embedded), QLocale().toString(st.sections));
    else if (st.mode == QLatin1String("rerank") && st.hasClaudeKey)
        tip += tr("\nMeaning: Claude reranks each search");
    m_indexBtn->setToolTip(tip);
}

void AgentPanel::rebuildIndexMenu()
{
    QMenu *menu = m_indexBtn->menu();
    menu->clear();
    const CodeIndex::Status st = m_index->status();
    auto info = [menu](const QString &text) { menu->addAction(text)->setEnabled(false); };
    menu->addSection(tr("Codebase index"));
    if (m_root.isEmpty()) {
        info(tr("Open a project to index it"));
        return;
    }
    info(st.building ? tr("Indexing the project…")
                     : tr("%1 files, %2 sections indexed").arg(QLocale().toString(st.files), QLocale().toString(st.sections)));
    if (st.mode == QLatin1String("off"))
        info(tr("Keyword ranking only"));
    else if (st.mode == QLatin1String("rerank")) {
        if (!st.hasClaudeKey)
            info(tr("Claude reranking needs a Claude API key"));
        else if (!st.rerankError.isEmpty())
            info(st.rerankError.left(120));
        else
            info(tr("Claude Haiku reranks the best keyword matches of each search"));
    } else if (!st.hasKey)
        info(tr("Meaning search needs a Gemini API key"));
    else if (!st.error.isEmpty())
        info(st.error.left(120));
    else if (st.paused && st.embedded < st.embedTotal)
        info(tr("Meaning: %1 of %2 sections embedded · paused").arg(QLocale().toString(st.embedded), QLocale().toString(st.embedTotal)));
    else if (st.building || st.embedded < st.embedTotal) {
        QString line = tr("Meaning: %1 of %2 sections embedded…").arg(QLocale().toString(st.embedded), QLocale().toString(st.embedTotal));
        if (st.nextBatchMs > 2000)
            line += tr(" · next batch in %1 s (rate limit)").arg((st.nextBatchMs + 999) / 1000);
        info(line);
    } else
        info(tr("Meaning search ready"));
    if (st.embeddingsOn && !m_index->embedScope().isEmpty())
        info(tr("Embedding only: %1").arg(m_index->embedScope().join(QStringLiteral(", "))).left(160));
    menu->addSeparator();
    info(tr("Search by meaning with:")); // a section title does not show in every style
    auto *modes = new QActionGroup(menu);
    auto addMode = [&](const QString &mode, const QString &label, const QString &tip) {
        QAction *a = menu->addAction(label);
        a->setCheckable(true);
        a->setChecked(st.mode == mode);
        a->setToolTip(tip);
        modes->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode] { m_index->setMeaningMode(mode); });
    };
    addMode(QStringLiteral("embeddings"), tr("Gemini Embeddings"),
            tr("Sends the project's code sections (never secret files) to Google's embedding API once; afterwards only new or "
               "changed sections are sent. Each search sends its question. Needs a Gemini API key."));
    addMode(QStringLiteral("rerank"), tr("Claude Reranking"),
            tr("Each search sends its question and the first lines of its 30 best keyword matches (never secret files, secrets "
               "masked) to Claude Haiku, which puts the relevant ones first. One small request per search (a few thousand "
               "tokens, billed to your Claude key); nothing is sent ahead of time. Needs a Claude API key."));
    addMode(QStringLiteral("off"), tr("Off (keywords only, nothing leaves this computer)"),
            tr("Keyword ranking only: names, related words and how close the words stand. No network requests."));
    menu->setToolTipsVisible(true);
    menu->addSeparator();
    if (st.mode == QLatin1String("rerank") && !st.hasClaudeKey)
        menu->addAction(tr("Claude API key…"), this, [this] { editApiKeyFor(AiEnv::Provider::Claude); });
    if (st.embeddingsOn && !st.hasKey)
        menu->addAction(tr("Gemini API key…"), this, [this] { editApiKeyFor(AiEnv::Provider::Gemini); });
    if (st.embeddingsOn && st.hasKey) {
        QAction *pause = menu->addAction(tr("Pause Embedding"));
        pause->setCheckable(true);
        pause->setChecked(st.paused);
        pause->setToolTip(tr("No sections are sent while paused (a search still sends its question). Keyword ranking keeps working."));
        connect(pause, &QAction::toggled, this, [this](bool on) { m_index->setPaused(on); });
        QMenu *scope = menu->addMenu(tr("Embed Only"));
        QAction *all = scope->addAction(tr("The Whole Project"));
        all->setCheckable(true);
        all->setChecked(m_index->embedScope().isEmpty());
        connect(all, &QAction::triggered, this, [this] { m_index->setEmbedScope({}); });
        if (!m_index->embedScope().isEmpty())
            scope->addSection(tr("Folders (click to remove)"));
        for (const QString &f : m_index->embedScope())
            scope->addAction(f, this, [this, f] {
                QStringList folders = m_index->embedScope();
                folders.removeAll(f);
                m_index->setEmbedScope(folders);
            });
        scope->addSeparator();
        scope->addAction(tr("Add Folder…"), this, [this] {
            const QString dir = FileDialogs::getExistingDirectory(this, tr("Embed Only This Folder"), m_root);
            if (dir.isEmpty() || !Platform::isUnder(dir, m_root) || Platform::samePath(dir, m_root))
                return;
            QStringList folders = m_index->embedScope();
            const QString rel = QDir(m_root).relativeFilePath(dir);
            if (!folders.contains(rel))
                folders << rel;
            m_index->setEmbedScope(folders);
        });
    }
    menu->addAction(tr("Rebuild index"), this, [this] { m_index->rebuild(); });
}

// --- project state ------------------------------------------------------------------------------------------------

void AgentPanel::setProject(const QString &root)
{
    if (root == m_root)
        return;
    abandonRun();
    closeBackgroundDocuments();
    m_queue.clear();
    m_queueHeld = m_sendNow = false;
    updateQueue();
    saveSession();
    m_root = root;
    m_files.clear();
    m_fileSet.clear();
    m_allFiles.clear();
    m_alwaysAllow.clear();
    m_commandAllow.clear();
    m_rejected.clear();
    m_store.setDirectory(root.isEmpty() ? QString() : SettingsManager::instance().projectDataDir());
    if (!root.isEmpty()) {
        m_tools.setRoot(root);
        m_journal.setRoot(root);
    }
    m_mcp->setProject(root, root.isEmpty() ? QString() : SettingsManager::instance().projectDataDir());
    const QString data = SettingsManager::instance().projectDataDir();
    m_index->setProject(root, root.isEmpty() || data.isEmpty() ? QString()
                                                               : AppPaths::cache(QStringLiteral("code-index/")) + QFileInfo(data).fileName() + QStringLiteral(".vec"));
    const auto sessions = m_store.list();
    Session loaded;
    if (!sessions.isEmpty() && m_store.load(sessions.first().id, &loaded))
        m_session = loaded;
    else
        m_session = Session::create(SettingsManager::instance().aiModel());
    followChatProvider();
    setQuote(QString());
    m_attach->clearImages(); // pictures of the other project
    loadJournal();
    endViewing();
    clearBgBanner();
    setBusy(false);
    updateNotice();
    updateContext();
    rebuild();
}

void AgentPanel::setGitRepo(bool isRepo)
{
    if (m_gitOk == isRepo)
        return;
    m_gitOk = isRepo;
    updateNotice();
}

void AgentPanel::setProjectFiles(const QStringList &absolutePaths)
{
    m_allFiles = absolutePaths;
    m_index->setFiles(absolutePaths);
    m_files.clear();
    m_fileSet.clear();
    m_files.reserve(absolutePaths.size());
    for (const QString &p : absolutePaths) {
        if (looksBinary(p) || AiEnv::isSensitive(p))
            continue;
        const QString rel = relative(p);
        if (rel.startsWith(QLatin1String("..")))
            continue;
        m_files << rel;
        m_fileSet.insert(rel);
    }
}

void AgentPanel::updateNotice()
{
    m_keyOk = !m_root.isEmpty() && !AiEnv::apiKey(provider(), m_root).isEmpty();
    QString text, button;
    if (m_root.isEmpty()) {
        text = tr("Open a project folder to talk to QODE.");
    } else if (!m_gitOk) {
        text = tr("<b>QODE needs a git repository.</b> It edits many files on its own; git lets you review and revert everything it does.");
        button = tr("Initialize Git repository");
    } else if (!m_keyOk) {
        text = provider() == AiEnv::Provider::Claude
                   ? tr("<b>No Claude API key yet.</b> Add your own key from the Claude Console to use Claude models. It stays on this computer.")
                   : tr("<b>No Gemini API key yet.</b> Add your own Google AI Studio key to use Gemini models. It stays on this computer.");
        button = tr("Enter API key…");
    }
    m_notice->setVisible(!text.isEmpty());
    m_noticeText->setText(text);
    m_noticeBtn->setText(button);
    m_noticeBtn->setVisible(!button.isEmpty());
    const bool usable = text.isEmpty() && !m_viewing; // a chat shown while QODE works in another is read only
    m_input->setEnabled(usable);
    m_attachBtn->setEnabled(usable);
    m_send->setEnabled(!m_viewing && (usable || m_busy));
    m_modelBtn->setEnabled(!m_busy);
}

void AgentPanel::updateContext()
{
    if (m_busy) {
        // The status names the current action ("Read src/MainWindow.cpp…"): elide the action, keep the clock whole.
        const QString status = m_status.section(QLatin1Char('\n'), 0, 0).simplified();
        const QString clock = m_runClock.isValid() ? tr(" · %1").arg(formatElapsed(m_runClock.elapsed())) : QString();
        const QFontMetrics fm(m_context->font());
        const int room = qMax(120, m_context->width() - 4) - fm.horizontalAdvance(clock);
        m_context->setText(fm.elidedText(status, Qt::ElideMiddle, qMax(60, room)) + clock);
        m_context->setToolTip(status);
        return;
    }
    const QString f = focusedFile();
    if (f.isEmpty()) {
        m_context->setText(tr("No file open"));
        return;
    }
    const QString text = tr("Active file: %1").arg(relative(f));
    m_context->setText(QFontMetrics(m_context->font()).elidedText(text, Qt::ElideMiddle, qMax(120, m_context->width() - 4)));
    m_context->setToolTip(text);
}

QString AgentPanel::focusedFile() const
{
    if (!m_editors || m_root.isEmpty())
        return {};
    Document *d = m_editors->currentDocument();
    if (!d || d->isUntitled())
        return {};
    const QString p = d->filePath();
    return Platform::isUnder(p, m_root) && !AiEnv::isSensitive(p) ? p : QString();
}

// --- sessions -----------------------------------------------------------------------------------------------------

void AgentPanel::saveSession()
{
    if (m_session.messages.isEmpty() || !m_store.valid())
        return;
    m_session.updated = QDateTime::currentDateTime();
    m_store.save(m_session);
}

// Leaving a chat while its run goes (New Chat, Delete, a project change): ask first, then stop the run and keep what
// it did so far in the chat it belongs to. False = the user stays. Picking another chat from the history does not ask:
// it is only shown while the run goes on (viewChat).
bool AgentPanel::leaveRunningChat()
{
    if (!m_run)
        return true;
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("QODE is still working"));
    box.setText(m_viewing ? tr("QODE is still working in “%1”.").arg(m_session.title.left(60)) : tr("QODE is still working in this chat."));
    box.setInformativeText(tr("Stop it and switch? What it did so far stays in this chat, and its changes can be undone there."));
    QPushButton *go = box.addButton(tr("Stop and Switch"), QMessageBox::AcceptRole);
    box.addButton(tr("Keep Working"), QMessageBox::RejectRole);
    box.setDefaultButton(go);
    box.exec();
    if (box.clickedButton() != go || !m_run)
        return !m_run; // the run may have ended while the box was open
    if (!m_live.blocks.isEmpty()) {
        Message partial = m_live;
        for (Block &b : partial.blocks)
            b.done = true;
        partial.time = QDateTime::currentDateTime();
        partial.ms = m_runClock.elapsed();
        m_session.messages.append(partial);
    }
    Message note;
    note.role = QStringLiteral("error");
    note.text = tr("Stopped (switched to another chat).");
    note.time = QDateTime::currentDateTime();
    m_session.messages.append(note);
    abandonRun(); // cancels; the turn is saved above, with the journal, by the caller's saveSession()
    saveJournal();
    return true;
}

void AgentPanel::startNewChat()
{
    if (!leaveRunningChat())
        return;
    endViewing();
    abandonRun();
    m_queue.clear();
    m_queueHeld = m_sendNow = false;
    updateQueue();
    saveSession();
    m_session = Session::create(SettingsManager::instance().aiModel());
    m_alwaysAllow.clear();
    m_commandAllow.clear();
    m_rejected.clear();
    m_restored.clear();
    cancelEdit();
    setQuote(QString());
    loadJournal();
    setBusy(false);
    rebuild();
    m_input->setFocus();
}

void AgentPanel::loadSession(const QString &id)
{
    Session s;
    if (m_run) { // QODE works on in its chat; another one is only shown (read only) until the run ends
        if (id == m_session.id)
            backToRunningChat();
        else if (m_store.load(id, &s))
            viewChat(s);
        return;
    }
    if (!m_store.load(id, &s) || !leaveRunningChat())
        return;
    endViewing();
    if (id == m_bgId)
        clearBgBanner();
    abandonRun();
    m_queue.clear();
    m_queueHeld = m_sendNow = false;
    updateQueue();
    saveSession();
    m_session = s;
    followChatProvider();
    m_alwaysAllow.clear();
    m_commandAllow.clear();
    m_rejected.clear();
    m_restored.clear();
    cancelEdit();
    setQuote(QString());
    loadJournal();
    setBusy(false);
    rebuild();
}

void AgentPanel::deleteCurrentChat()
{
    if (m_viewing) { // the chat shown while QODE works in another: deleted, and back to the running one
        m_store.remove(m_viewSession.id);
        backToRunningChat();
        return;
    }
    if (!leaveRunningChat())
        return;
    abandonRun();
    m_store.remove(m_session.id);
    const auto sessions = m_store.list();
    Session next;
    if (!sessions.isEmpty() && m_store.load(sessions.first().id, &next))
        m_session = next;
    else
        m_session = Session::create(SettingsManager::instance().aiModel());
    followChatProvider();
    setQuote(QString());
    loadJournal();
    setBusy(false);
    rebuild();
}

void AgentPanel::loadJournal()
{
    m_journal.clear();
    if (!m_store.valid())
        return;
    QFile f(m_store.journalPath(m_session.id));
    if (f.open(QIODevice::ReadOnly))
        m_journal.load(QJsonDocument::fromJson(f.readAll()).object());
}

void AgentPanel::saveJournal()
{
    if (!m_store.valid())
        return;
    const QString path = m_store.journalPath(m_session.id);
    if (m_journal.isEmpty() && !m_journal.canRedo()) {
        QFile::remove(path);
        return;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(m_journal.toJson()).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

void AgentPanel::rebuildHistoryMenu()
{
    QMenu *menu = m_historyBtn->menu();
    menu->clear();
    menu->addAction(tr("New chat"), this, &AgentPanel::startNewChat);
    menu->addSeparator();
    QAction *undoLast = menu->addAction(tr("Undo QODE's last changes"), this, [this] { undoFromUi(Journal::Last, tr("QODE's last changes")); });
    QAction *undoAll = menu->addAction(tr("Undo all of QODE's changes in this chat"), this, [this] { undoFromUi(Journal::All, tr("all of QODE's changes in this chat")); });
    QAction *redo = menu->addAction(tr("Redo undone changes"), this, &AgentPanel::redoFromUi);
    undoLast->setEnabled(!m_busy && !m_journal.isEmpty());
    undoAll->setEnabled(!m_busy && !m_journal.isEmpty());
    redo->setEnabled(!m_busy && m_journal.canRedo());
    // The chat's messages with the files QODE changed from each one on: picking one restores the project to before it.
    QMenu *restore = menu->addMenu(tr("Restore to before…"));
    for (int i = 0; i < m_session.messages.size(); ++i) {
        const Message &m = m_session.messages.at(i);
        if (m.role != QLatin1String("user") || m.turn < 0)
            continue;
        QSet<QString> files;
        for (const Journal::Entry &e : m_journal.entriesFrom(m.turn))
            files.insert(e.path);
        const QString text = m.text.isEmpty() ? tr("Image") : m.text.simplified();
        QAction *a = restore->addAction(QStringLiteral("%1   ·   %2").arg(text.left(48), tr("%n file(s) changed since", nullptr, int(files.size()))));
        a->setEnabled(!m_busy && !files.isEmpty());
        connect(a, &QAction::triggered, this, [this, i] { restoreTo(i); });
    }
    restore->setEnabled(!restore->isEmpty());
    menu->addAction(tr("Project Rules…"), this, &AgentPanel::editRules)->setEnabled(!m_root.isEmpty());
    const auto sessions = m_store.list();
    if (!sessions.isEmpty())
        menu->addSeparator();
    for (const Store::Info &s : sessions) {
        const QString title = s.title.isEmpty() ? tr("(untitled)") : s.title;
        QAction *a = menu->addAction(QStringLiteral("%1   ·   %2").arg(title.left(48), QLocale().toString(s.updated, QLocale::ShortFormat)));
        a->setCheckable(true);
        a->setChecked(s.id == (m_viewing ? m_viewSession.id : m_session.id));
        if (m_run && s.id == m_session.id)
            a->setText(a->text() + tr("   ·   QODE is working"));
        const QString id = s.id;
        connect(a, &QAction::triggered, this, [this, id] { loadSession(id); });
    }
    if (!(m_viewing ? m_viewSession : m_session).messages.isEmpty()) {
        menu->addSeparator();
        menu->addAction(tr("Delete this chat"), this, &AgentPanel::deleteCurrentChat);
    }
}

// --- running ------------------------------------------------------------------------------------------------------

QStringList AgentPanel::mentionedFiles(const QString &prompt) const
{
    static const QRegularExpression re(QStringLiteral("(?:^|\\s)@([^\\s@]+)"));
    QStringList out;
    auto it = re.globalMatch(prompt);
    while (it.hasNext()) {
        QString p = it.next().captured(1);
        while (!p.isEmpty() && !m_fileSet.contains(p) && QStringLiteral(".,;:)!?").contains(p.back()))
            p.chop(1);
        if (m_fileSet.contains(p) && !out.contains(p))
            out << p;
    }
    return out;
}

// What the model learns about the editor with each request (not stored in the chat).
QString AgentPanel::contextFor(const QStringList &mentioned) const
{
    QStringList lines;
    const QString focused = focusedFile();
    if (!focused.isEmpty())
        lines << QStringLiteral("Active file in the editor: %1").arg(relative(focused));
    QStringList tabs;
    if (m_editors)
        for (const QString &p : m_editors->openFilePaths())
            if (Platform::isUnder(p, m_root) && !AiEnv::isSensitive(p))
                tabs << relative(p);
    if (!tabs.isEmpty())
        lines << QStringLiteral("Open tabs: %1").arg(tabs.mid(0, 20).join(QStringLiteral(", ")));
    if (!mentioned.isEmpty())
        lines << QStringLiteral("The user pointed at these files: %1").arg(mentioned.join(QStringLiteral(", ")));
    // What runs and what is wrong right now (servers, preview, problems, terminal). Part of the message as sent, so it is
    // replayed unchanged and the cached prefix stays the same.
    if (m_ide)
        for (const QJsonValue &v : m_ide(QStringLiteral("summary"), {}).value("lines").toArray())
            lines << v.toString();
    return lines.isEmpty() ? QString() : QStringLiteral("[Editor context]\n%1\n\n[Request]\n").arg(lines.join(QLatin1Char('\n')));
}

void AgentPanel::send()
{
    const QString prompt = m_input->toPlainText().trimmed();
    if (prompt.isEmpty() && !m_attach->hasImages())
        return;
    updateNotice();
    if (!m_input->isEnabled())
        return;
    if (m_editIndex >= 0 && !m_busy) {
        // The chat goes back to before the edited message: QODE's changes since are undone (files the user changed
        // since stay), the later messages are dropped, and the edited message runs in its place. No redo across this.
        const int index = m_editIndex;
        m_editIndex = -1;
        m_editBanner->hide();
        if (!canEdit(index))
            return;
        const QString quote = m_quote->isHidden() ? QString() : m_quote->text();
        const QString quoteLead = m_quoteLead;
        setQuote(QString());
        QJsonArray images;
        for (const claudecode::ImageAttachment &img : m_attach->images())
            images.append(QJsonObject{{"mimeType", img.mediaType}, {"data", QString::fromLatin1(img.data.toBase64())}});
        m_attach->clearImages();
        m_input->clear();
        const int turn = m_session.messages.at(index).turn;
        QStringList leftAlone;
        const QStringList done = revertFrom(turn, &leftAlone);
        m_journal.forgetFrom(turn);
        saveJournal();
        m_session.messages.resize(index);
        m_restored.clear();
        if (!done.isEmpty() || !leftAlone.isEmpty()) {
            QString note = done.isEmpty() ? QString() : tr("Undid %1 change(s) made after this message: %2.").arg(done.size()).arg(done.join(QStringLiteral(", ")));
            if (!leftAlone.isEmpty()) {
                note += (note.isEmpty() ? QString() : QStringLiteral(" "))
                        + tr("Left alone, as they were changed since (earlier versions are in Local History): %1.").arg(leftAlone.join(QStringLiteral(", ")));
                m_restored = QStringLiteral("[These files may hold changes from an earlier version of this conversation: %1.]\n\n")
                                 .arg(leftAlone.join(QStringLiteral(", ")));
            }
            Message n;
            n.role = QStringLiteral("note");
            n.text = note;
            n.time = QDateTime::currentDateTime();
            m_session.messages.append(n);
        }
        saveSession();
        startRun(prompt, prompt, mentionedFiles(prompt), quote, quoteLead, images);
        return;
    }
    if (!m_busy && prompt.startsWith(QLatin1Char('/')) && runSlash(prompt)) { // the pictures wait for the next message
        m_input->clear();
        return;
    }
    Queued q;
    q.prompt = prompt;
    q.quote = m_quote->isHidden() ? QString() : m_quote->text();
    q.quoteLead = m_quoteLead;
    setQuote(QString());
    for (const claudecode::ImageAttachment &img : m_attach->images())
        q.images.append(QJsonObject{{"mimeType", img.mediaType}, {"data", QString::fromLatin1(img.data.toBase64())}});
    m_attach->clearImages();
    if (m_busy) { // sent after this run
        m_input->clear();
        m_queue.append(q);
        updateQueue();
        return;
    }
    startRun(q.prompt, q.prompt, mentionedFiles(q.prompt), q.quote, q.quoteLead, q.images);
}

void AgentPanel::sendNext()
{
    if (m_queue.isEmpty() || m_busy || m_root.isEmpty())
        return;
    updateNotice();
    if (!m_input->isEnabled()) // no key any more: the queue waits
        return;
    const Queued q = m_queue.takeFirst();
    m_queueHeld = false;
    updateQueue();
    if (q.prompt.startsWith(QLatin1Char('/')) && runSlash(q.prompt)) {
        if (!m_busy) // /undo, /mcp …: no run, so the next one can go (/compact sends it when it is done)
            QTimer::singleShot(0, this, &AgentPanel::sendNext);
        return;
    }
    startRun(q.prompt, q.prompt, mentionedFiles(q.prompt), q.quote, q.quoteLead, q.images);
}

void AgentPanel::updateQueue()
{
    if (!m_queueList)
        return;
    QStringList items;
    for (const Queued &q : std::as_const(m_queue)) {
        QString text = q.prompt.simplified();
        if (!q.images.isEmpty())
            text = tr("%n image(s)", nullptr, int(q.images.size())) + (text.isEmpty() ? QString() : QStringLiteral(" · ") + text);
        items << text;
    }
    m_queueList->setItems(items, m_queueHeld);
}

void AgentPanel::addImages(const QList<QImage> &images)
{
    for (const QImage &img : images)
        if (img.isNull() || !m_attach->addImage(claudecode::ImageAttachment::fromImage(img))) {
            if (!img.isNull())
                addNote(tr("A message takes up to %1 images.").arg(claudecode::AttachmentBar::kMaxImages));
            break;
        }
    m_input->setFocus();
}

void AgentPanel::pickImages()
{
    const QStringList files = FileDialogs::getOpenFileNames(this, tr("Attach Images"), m_root,
                                                            tr("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"));
    QList<QImage> images;
    QStringList unreadable;
    for (const QString &f : files) {
        const QImage img(f);
        if (img.isNull())
            unreadable << QFileInfo(f).fileName();
        else
            images << img;
    }
    if (!unreadable.isEmpty())
        addNote(tr("Could not read %1 as an image.").arg(unreadable.join(QStringLiteral(", "))));
    addImages(images);
}

void AgentPanel::askAbout(const QString &text)
{
    cancelEdit();
    updateNotice();
    if (!m_input->isEnabled())
        return;
    if (m_busy) { // asked when the turn is over: ready to send
        setQuote(text);
        m_input->setPlainText(AiQuote::askPrompt());
        m_input->moveCursor(QTextCursor::End);
        m_input->setFocus();
        return;
    }
    const QString draft = m_input->toPlainText();
    startRun(AiQuote::askPrompt(), AiQuote::askPrompt(), {}, text);
    m_input->setPlainText(draft);
    m_input->moveCursor(QTextCursor::End);
}

void AgentPanel::startFix(const QString &display, const QString &request, const QStringList &files, const QString &quote, const QString &quoteLead,
                          const QJsonArray &images)
{
    cancelEdit();
    updateNotice();
    const QString shown = maskSecrets(quote); // terminal output can hold a token or a password
    if (m_busy || !m_input->isEnabled()) { // after this turn (or once a key / git is there): ready to send
        QString draft = display;
        for (const QString &f : files)
            draft += QStringLiteral(" @") + f;
        setQuote(shown);
        m_quoteLead = quoteLead;
        QList<QImage> pictures;
        for (const QJsonValue &v : images)
            pictures << QImage::fromData(QByteArray::fromBase64(v.toObject().value("data").toString().toLatin1()));
        if (!pictures.isEmpty())
            addImages(pictures);
        m_input->setPlainText(draft);
        m_input->moveCursor(QTextCursor::End);
        m_input->setFocus();
        return;
    }
    if (!m_session.messages.isEmpty())
        startNewChat();
    startRun(display, maskSecrets(request), files, shown, quoteLead, images);
}

void AgentPanel::setQuote(const QString &text)
{
    m_quoteLead.clear();
    m_quote->setText(text);
    m_quote->setVisible(!text.isEmpty());
    if (!text.isEmpty())
        m_input->setFocus();
}

// Before each run: the tool groups the project offers now (the window decides: a web preview, servers, .http files, a
// JVM debugger) added to the ones the chat already declared. Dropping a group would change the declarations, which
// are part of the cached prefix, so a chat's groups only grow.
void AgentPanel::prepareToolGroups()
{
    QStringList groups = m_session.toolGroups;
    if (m_ide)
        for (const QJsonValue &v : m_ide(QStringLiteral("tool_groups"), {}).value("groups").toArray())
            if (!groups.contains(v.toString()))
                groups.append(v.toString());
    QStringList ordered; // the fixed order, so the same set always gives the same declarations
    for (const QString &g : AgentTools::allGroups())
        if (groups.contains(g))
            ordered.append(g);
    m_session.toolGroups = ordered;
    m_tools.setGroups(ordered);
    if (qEnvironmentVariableIsSet("QODE_AGENT_DUMP_TOOLS")) {
        const QByteArray gemini = QJsonDocument(m_tools.toolsJson()).toJson(QJsonDocument::Compact);
        const QByteArray claude = QJsonDocument(m_tools.claudeToolsJson()).toJson(QJsonDocument::Compact);
        qInfo().noquote() << QStringLiteral("tool groups: [%1]; declarations: Gemini %2 chars (~%3 tokens), Claude %4 chars; prompt sections %5 chars")
                                 .arg(ordered.join(QStringLiteral(", ")))
                                 .arg(gemini.size())
                                 .arg(gemini.size() / 4)
                                 .arg(claude.size())
                                 .arg(m_tools.groupPrompt().size());
    }
}

// Runs one request. `display` is what the chat shows as the user's message, `request` what the model is asked.
void AgentPanel::startRun(const QString &display, const QString &request, const QStringList &mentioned, const QString &quote,
                          const QString &quoteLead, const QJsonArray &images)
{
    const int turn = int(m_session.messages.size());
    // Files whose edits the user rejected on the change cards since the last message: said once, frozen into this one.
    const QString rejected = m_rejected.isEmpty() ? QString()
        : QStringLiteral("[The user rejected your earlier edits to %1 (they were reverted). Do not make them again unless asked.]\n\n")
              .arg(m_rejected.join(QStringLiteral(", ")));
    m_rejected.clear();
    const QString restored = m_restored;
    m_restored.clear();
    prepareToolGroups(); // before the mentions: @preview / @logcat use the group's tools
    const QString mode = m_session.mode;
    m_tools.setReadOnly(!mode.isEmpty());
    const QString sent = modeInstruction(mode) + restored + rejected + expandMentions(request) + contextFor(mentioned)
                         + (quote.isEmpty() ? QString() : AiQuote::block(quote, quoteLead) + QStringLiteral("\n\n")) + request;

    AgentRun::Config cfg;
    cfg.provider = provider();
    cfg.effort = SettingsManager::instance().aiEffort();
    cfg.apiKey = AiEnv::apiKey(provider(), m_root);
    cfg.model = m_modelName;
    m_tools.setShell(SettingsManager::instance().aiShell());
    cfg.systemInstruction = AgentRun::systemPrompt(m_root, ProjectRulesDialog::read(rulesFile()).left(ProjectRulesDialog::kMaxChars)) + m_tools.environmentPrompt() + m_tools.groupPrompt() + m_mcp->promptSection();
    prepareMcpTools();
    cfg.contents = m_session.history();
    cfg.contents.append(QJsonObject{{"role", "user"}, {"parts", userParts(sent, images)}});

    Message user;
    user.role = QStringLiteral("user");
    user.text = display;
    user.sent = sent; // replayed as it was, so the start of every later request stays identical and can be cached
    user.files = mentioned;
    user.quote = quote;
    user.images = images;
    user.time = QDateTime::currentDateTime();
    user.turn = turn;
    user.mode = mode;
    m_session.messages.append(user);
    m_session.model = m_modelName;
    if (m_session.title.isEmpty())
        m_session.title = display.isEmpty() ? tr("Image") : display.simplified().left(60);
    saveSession(); // in the history list while it runs (another chat can be shown meanwhile, see viewChat)

    m_live = Message();
    m_liveRequest = RequestStats();
    m_live.role = QStringLiteral("assistant");
    m_live.model = m_modelName;
    m_live.time = QDateTime::currentDateTime();
    m_live.turn = turn;
    m_live.mode = mode;
    clearBgBanner();
    m_live.plan = m_pendingPlan; // Apply Plan: the steps the model ticks with plan_progress
    m_pendingPlan.clear();
    m_subUsage = AgentRun::Usage();
    m_exploreReady.clear();
    m_runClock.start();

    m_input->clear();
    m_stick = true;
    m_status = tr("Thinking…");
    setBusy(true);
    rebuild(); // the new user bubble, then the live turn
    m_liveView = new AgentTurnView(m_modelName, m_list);
    m_liveView->setPlan(m_live.plan);
    if (m_lastTurn)
        m_lastTurn->setCopyPinned(false);
    m_lastTurn = m_liveView;
    m_liveView->setCopyPinned(true);
    wireTurn(m_liveView);
    m_listLayout->insertWidget(m_listLayout->count() - 1, m_liveView);

    m_tools.resetCancel();
    m_tools.setTurn(turn);
    m_run = new AgentRun(&m_tools, this);
    AgentRun *run = m_run;
    connect(run, &AgentRun::thoughtDelta, this, [this](const QString &t) {
        if (m_live.blocks.isEmpty() || m_live.blocks.last().kind != Block::Thought) {
            Block b;
            b.kind = Block::Thought;
            m_live.blocks.append(b);
        }
        m_live.blocks.last().text += t;
        m_liveView->appendThought(t);
    });
    connect(run, &AgentRun::textDelta, this, [this](const QString &t) {
        if (m_live.blocks.isEmpty() || m_live.blocks.last().kind != Block::Text) {
            Block b;
            b.kind = Block::Text;
            m_live.blocks.append(b);
        }
        m_live.blocks.last().text += t;
        m_liveView->appendText(t);
    });
    connect(run, &AgentRun::toolStarted, this, [this](const QString &name, const QString &call) {
        Block b;
        b.kind = Block::Tool;
        b.name = name;
        b.text = call;
        m_live.blocks.append(b);
        m_liveView->addTool(name, call);
    });
    connect(run, &AgentRun::toolFinished, this, [this](const QString &, const ToolResult &r) {
        for (int i = m_live.blocks.size() - 1; i >= 0; --i) {
            Block &b = m_live.blocks[i];
            if (b.kind == Block::Tool && !b.done) {
                b.done = true;
                b.ok = r.ok;
                b.summary = r.summary;
                b.trace = toolTrace(b.name, b.text, r);
                b.hasChange = r.hasChange && r.ok;
                if (b.hasChange)
                    b.change = r.change;
                break;
            }
        }
        m_liveView->finishTool(r);
    });
    connect(run, &AgentRun::status, this, [this](const QString &s) {
        m_status = s;
        updateContext();
    });
    connect(run, &AgentRun::usage, this, [this](const AgentRun::Usage &u) {
        m_live.requests = u.requests + m_subUsage.requests;
        m_live.promptTokens = u.prompt + m_subUsage.prompt;
        m_live.cachedTokens = u.cached + m_subUsage.cached;
        m_live.outputTokens = u.output + m_subUsage.output;
        m_live.contextTokens = u.context; // the parent's context: what the next request carries
    });
    connect(run, &AgentRun::requestProgress, this, [this](const RequestStats &r) {
        if (r.done)
            m_live.requestLog.append(r);
        m_liveRequest = r.done ? RequestStats() : r;
        if (m_liveView)
            m_liveView->setLiveStats(m_live.requestLog, r, !r.done, m_runClock.elapsed());
        updateUsage();
    });
    connect(run, &AgentRun::finished, this, [this] { finishRun(QString()); });
    connect(run, &AgentRun::failed, this, [this](const QString &err) { finishRun(err); });
    run->start(cfg);
}

// --- slash commands -----------------------------------------------------------------------------------------------

namespace {
struct SlashCommand {
    const char *name, *help;
};
const SlashCommand kSlash[] = {{"/init", "create AGENTS.md (a summary of the project for agents), or bring it up to date (/init --fresh: rewrite it)"},
                               {"/rules", "your rules for QODE in this project (kept in QODE, not in the project)"},
                               {"/compact", "summarize this chat to free up context"},
                               {"/undo", "undo the agent's last changes (/undo all: everything)"},
                               {"/redo", "bring back what was undone"},
                               {"/mcp", "MCP servers: status and tools (manage them in View > MCP Servers)"}};

const char *kInitPrompt =
    "Create the file AGENTS.md in the project root: a briefing that future coding agents read before they touch this project. "
    "First explore: directory_tree, README, the build files (package.json, build.gradle*, pom.xml, CMakeLists.txt, *.pro, Cargo.toml, "
    "pyproject.toml, Makefile ... whatever exists) and a few central source files. Then write the file with create_file (overwrite: true if it exists). Contents, in this order and in "
    "plain Markdown: (1) one paragraph: what the project is and does; (2) tech stack: language(s), frameworks, key libraries, versions that matter; "
    "(3) layout: the important folders and files and what lives where; (4) how to build, run and test, using only commands you saw in the build files or "
    "README; (5) code conventions you can actually observe (naming, formatting, patterns, where new code goes); (6) pitfalls and things not to touch. "
    "Only state what you verified in the files; leave a section out rather than guess. Keep it under about 120 lines. Do not change any other file. "
    "Finish with two sentences on what you wrote.";

// /init when AGENTS.md exists: a small, reviewable update instead of a rewrite.
const char *kInitUpdatePrompt =
    "AGENTS.md exists in the project root. Bring it up to date; do not rewrite it. First read it with read_file. Then check what it says "
    "against the project: directory_tree, the build files (package.json, build.gradle*, pom.xml, CMakeLists.txt, *.pro, Cargo.toml, "
    "pyproject.toml, Makefile ... whatever exists), the README and the test setup. Correct what is wrong or out of date (renamed or removed "
    "folders, build, run and test commands that changed) and add what is missing and verified (new important folders, commands you saw in "
    "the build files). Change only the lines that need it, with replace_text or edit_range, never create_file. Keep the order, the wording "
    "of the parts that are still right, and every section you cannot check (the user's own notes, conventions, pitfalls). Do not change "
    "any other file. If nothing needs to change, change nothing and say so. Finish with a short list of what you changed and why.";
} // namespace

void AgentPanel::recallPrompt(int delta)
{
    if (m_busy)
        return;
    QStringList prompts;
    for (const Message &m : std::as_const(m_session.messages))
        if (m.role == QLatin1String("user") && !m.text.trimmed().isEmpty())
            prompts << m.text.trimmed();
    if (!m_input->recalling())
        m_recallPos = int(prompts.size()); // a fresh start: Up goes to the newest
    m_recallPos = qBound(0, m_recallPos + delta, int(prompts.size()));
    m_input->setRecalled(m_recallPos < prompts.size() ? prompts.at(m_recallPos) : QString());
}

void AgentPanel::updateSlash()
{
    const QString text = m_input->toPlainText();
    // A recalled command stays plain text: Up / Down go on recalling instead of stepping the list.
    if (!text.startsWith(QLatin1Char('/')) || text.contains(QLatin1Char(' ')) || text.contains(QLatin1Char('\n')) || !m_input->isEnabled() || m_busy ||
        m_input->recalling()) {
        if (m_slash)
            closeMentions();
        return;
    }
    QStringList items;
    for (const SlashCommand &c : kSlash)
        if (QLatin1String(c.name).startsWith(text, Qt::CaseInsensitive))
            items << QStringLiteral("%1   %2").arg(QLatin1String(c.name), QLatin1String(c.help));
    if (items.isEmpty()) {
        if (m_slash)
            closeMentions();
        return;
    }
    m_slash = true;
    m_popup->setItems(items);
    m_input->setMentionOpen(true);
    m_popup->showAbove(m_inputBox);
}

// Handles /init, /compact, /undo, /redo, /mcp. False for anything else, which is then an ordinary prompt.
bool AgentPanel::runSlash(const QString &prompt)
{
    const QString cmd = prompt.section(QRegularExpression(QStringLiteral("\\s")), 0, 0).toLower();
    const QString arg = prompt.mid(cmd.size()).trimmed().toLower();
    if (cmd == QLatin1String("/init")) {
        const bool fresh = arg == QLatin1String("--fresh");
        if (QFileInfo::exists(m_root + QStringLiteral("/AGENTS.md")) && !fresh)
            startRun(QStringLiteral("/init"), QString::fromLatin1(kInitUpdatePrompt), {});
        else
            startRun(fresh ? QStringLiteral("/init --fresh") : QStringLiteral("/init"), QString::fromLatin1(kInitPrompt), {});
        return true;
    }
    if (cmd == QLatin1String("/rules")) {
        editRules();
        return true;
    }
    if (cmd == QLatin1String("/compact")) {
        compact();
        return true;
    }
    if (cmd == QLatin1String("/undo")) {
        const bool all = arg == QLatin1String("all");
        undoFromUi(all ? int(Journal::All) : int(Journal::Last), all ? tr("all of QODE's changes in this chat") : tr("QODE's last changes"));
        return true;
    }
    if (cmd == QLatin1String("/redo")) {
        redoFromUi();
        return true;
    }
    if (cmd == QLatin1String("/mcp")) {
        Message m;
        m.role = QStringLiteral("mcp"); // shown as the live card; not part of what the model gets
        m.time = QDateTime::currentDateTime();
        m_session.messages.append(m);
        saveSession();
        rebuild();
        return true;
    }
    return false;
}

void AgentPanel::addNote(const QString &text)
{
    Message m;
    m.role = QStringLiteral("note");
    m.text = text;
    m.time = QDateTime::currentDateTime();
    m_session.messages.append(m);
    saveSession();
    rebuild();
}

// --- compacting ---------------------------------------------------------------------------------------------------

void AgentPanel::compact()
{
    if (m_busy)
        return;
    const QJsonArray history = m_session.history();
    if (history.size() < 2) {
        addNote(tr("There is nothing to compact yet."));
        return;
    }
    QJsonArray contents = history;
    contents.append(QJsonObject{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text",
        "Write the summary now, as instructed."}}}}});

    const QString system = QStringLiteral(
        "You compact a conversation between a user and a coding agent so the work can continue from the summary alone. Write the summary for the "
        "agent itself, not for the user. Cover: the user's goals and requests; decisions, constraints and preferences they stated; facts learned about "
        "the project (stack, layout, commands, conventions); every file created, changed, moved or deleted, and why; commands run and what they showed; "
        "problems still open and the next steps. The agent's turns end with notes on its tool calls ([What I did in this turn]): keep from them what is "
        "still useful (the files and line ranges that matter, what searches found, command and test results). Be dense and factual, use short bullet "
        "lists, no filler, at most 700 words. Keep exact file paths, names and commands.");

    m_compacting = true;
    m_status = tr("Compacting the conversation…");
    setBusy(true);
    const int gen = ++m_compactGen;
    // Both clients answer with the same fields.
    auto done = [this, gen](bool ok, const QString &text, const QString &error, int promptTokens, int outputTokens) {
        if (gen != m_compactGen)
            return; // the chat was closed or switched meanwhile
        m_compacting = false;
        Message m;
        m.time = QDateTime::currentDateTime();
        if (ok) {
            m.role = QStringLiteral("summary");
            m.text = text.trimmed();
            m.model = m_modelName;
            m.promptTokens = promptTokens;
            m.outputTokens = outputTokens;
        } else {
            m.role = QStringLiteral("error");
            m.text = error == QLatin1String("Cancelled") ? tr("Stopped.") : error;
        }
        m_session.messages.append(m);
        setBusy(false);
        saveSession();
        rebuild();
        const bool go = ok || m_sendNow;
        m_sendNow = false;
        if (!m_queue.isEmpty()) {
            m_queueHeld = !go;
            updateQueue();
            if (go)
                QTimer::singleShot(0, this, &AgentPanel::sendNext);
        }
    };
    if (provider() == AiEnv::Provider::Claude) {
        ClaudeClient::Request req;
        req.apiKey = AiEnv::apiKey(provider(), m_root);
        req.model = m_modelName;
        req.contents = contents;
        req.system = system;
        m_claude->generate(req, [done](const ClaudeClient::Result &r) { done(r.ok, r.text, r.error, r.promptTokens, r.outputTokens); });
        return;
    }
    GeminiClient::Request req;
    req.apiKey = AiEnv::apiKey(provider(), m_root);
    req.model = m_modelName;
    req.contents = contents;
    req.systemInstruction = system;
    req.thinkingBudget = 512;
    m_gemini->generate(req, [done](const GeminiClient::Result &r) { done(r.ok, r.text, r.error, r.promptTokens, r.outputTokens + r.thoughtTokens); });
}

// --- undo / redo --------------------------------------------------------------------------------------------------

// Asks, then reverts. Files the user changed after the agent are listed and only overwritten on request.
void AgentPanel::undoFromUi(int turn, const QString &what)
{
    if (m_busy)
        return;
    if (turn == Journal::Last && m_journal.lastTurn() < 0) {
        addNote(tr("QODE has not changed anything in this chat (or it was already undone)."));
        return;
    }
    const auto entries = m_journal.entries(turn);
    if (entries.isEmpty()) {
        addNote(tr("There is nothing to undo."));
        return;
    }
    QStringList lines;
    for (const auto &e : entries)
        lines << QStringLiteral("%1 %2").arg(e.what, e.path);
    if (lines.size() > 14)
        lines = lines.mid(0, 14) + QStringList{tr("… and %1 more").arg(entries.size() - 14)};
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("Undo QODE's changes"));
    box.setText(tr("Undo %1?").arg(what));
    box.setInformativeText(lines.join(QLatin1Char('\n')));
    QPushButton *yes = box.addButton(tr("Undo"), QMessageBox::AcceptRole);
    box.addButton(tr("Cancel"), QMessageBox::RejectRole);
    box.setDefaultButton(yes);
    box.exec();
    if (box.clickedButton() != yes)
        return;

    Journal::Scope scope;
    scope.turn = turn;
    Journal::Result r = m_journal.undo(scope);
    QStringList leftover;
    if (!r.conflicts.isEmpty()) {
        QMessageBox ask(this);
        ask.setIcon(QMessageBox::Warning);
        ask.setWindowTitle(tr("Files changed since"));
        ask.setText(tr("These files were changed after QODE left them. Overwrite them with their earlier version?"));
        ask.setInformativeText(r.conflicts.join(QLatin1Char('\n')));
        QPushButton *force = ask.addButton(tr("Overwrite"), QMessageBox::DestructiveRole);
        ask.addButton(tr("Keep my changes"), QMessageBox::RejectRole);
        ask.exec();
        if (ask.clickedButton() == force) {
            for (const QString &p : std::as_const(r.conflictPaths)) {
                Journal::Scope one = scope;
                one.path = p;
                one.force = true;
                const Journal::Result more = m_journal.undo(one);
                r.done << more.done;
                leftover << more.conflicts;
            }
        } else {
            leftover = r.conflicts;
        }
    }
    saveJournal();
    scheduleProjectChanged();
    QString note = r.done.isEmpty() ? tr("Nothing was undone.") : tr("Undid %1 change(s): %2.").arg(r.done.size()).arg(r.done.join(QStringLiteral(", ")));
    if (!leftover.isEmpty())
        note += tr(" Left alone: %1.").arg(leftover.join(QStringLiteral("; ")));
    addNote(note);
}

void AgentPanel::redoFromUi()
{
    if (m_busy)
        return;
    if (!m_journal.canRedo()) {
        addNote(tr("There is nothing to redo."));
        return;
    }
    const Journal::Result r = m_journal.redo();
    if (!r.done.isEmpty())
        m_restored.clear(); // the project is back to where the model left it
    saveJournal();
    scheduleProjectChanged();
    QString note = r.done.isEmpty() ? tr("Nothing was redone.") : tr("Redid %1 change(s): %2.").arg(r.done.size()).arg(r.done.join(QStringLiteral(", ")));
    if (!r.conflicts.isEmpty())
        note += tr(" Not possible: %1.").arg(r.conflicts.join(QStringLiteral("; ")));
    addNote(note);
}

// --- related code for the inline edit ----------------------------------------------------------------------------

QString AgentPanel::relatedCode(const QString &query, const QString &excludeAbs, int maxSections, int maxChars) const
{
    if (m_root.isEmpty() || query.trimmed().isEmpty())
        return {};
    QHash<QString, QString> unsaved;
    if (m_editors)
        for (const QString &p : m_editors->openFilePaths()) {
            Document *d = m_editors->documentForPath(p);
            if (d && d->isModified() && Platform::isUnder(p, m_root) && !AiEnv::isSensitive(p))
                unsaved.insert(relative(p), d->text());
        }
    QString note;
    const QVector<CodeIndex::Hit> hits = m_index->search(query, QString(), maxSections * 3, unsaved, &note, true);
    QString out;
    int shown = 0;
    for (const CodeIndex::Hit &h : hits) {
        const QString abs = m_root + QLatin1Char('/') + h.path;
        if (shown >= maxSections || Platform::samePath(abs, excludeAbs) || AiEnv::isSensitive(abs))
            continue;
        QString text;
        if (unsaved.contains(h.path))
            text = unsaved.value(h.path);
        else if (!FileManager::readText(abs, &text))
            continue;
        const QStringList lines = text.split(QLatin1Char('\n'));
        const int last = qMin(int(lines.size()), qMin(h.end, h.start + 39));
        if (h.start < 1 || h.start > last)
            continue;
        QString block = QStringLiteral("== %1:%2-%3%4\n").arg(h.path).arg(h.start).arg(last).arg(h.symbol.isEmpty() ? QString() : QStringLiteral("  ") + h.symbol);
        block += lines.mid(h.start - 1, last - h.start + 1).join(QLatin1Char('\n')) + QLatin1Char('\n');
        if (out.size() + block.size() > maxChars)
            continue;
        out += block;
        ++shown;
    }
    return out;
}

// --- project rules ------------------------------------------------------------------------------------------------

QString AgentPanel::rulesFile() const
{
    const QString dir = m_root.isEmpty() ? QString() : SettingsManager::instance().projectDataDir();
    return dir.isEmpty() ? QString() : dir + QStringLiteral("/rules.md");
}

void AgentPanel::editRules()
{
    const QString file = rulesFile();
    if (file.isEmpty())
        return;
    ProjectRulesDialog dlg(file, QFileInfo(m_root).fileName(), this);
    if (dlg.exec() == QDialog::Accepted)
        addNote(ProjectRulesDialog::read(file).trimmed().isEmpty() ? tr("No project rules: QODE follows AGENTS.md only.")
                                                                    : tr("Project rules saved: they apply from the next message."));
}

// --- edit / restore an earlier message -----------------------------------------------------------------------------

// Messages before the last /compact are only in its summary: editing one would drop the summary.
bool AgentPanel::canEdit(int index) const
{
    if (m_busy || index < 0 || index >= m_session.messages.size())
        return false;
    const Message &m = m_session.messages.at(index);
    if (m.role != QLatin1String("user") || m.turn < 0)
        return false;
    for (int i = index + 1; i < m_session.messages.size(); ++i)
        if (m_session.messages.at(i).role == QLatin1String("summary"))
            return false;
    return true;
}

bool AgentPanel::canRestore(int index) const
{
    if (m_busy || index < 0 || index >= m_session.messages.size())
        return false;
    const Message &m = m_session.messages.at(index);
    return m.role == QLatin1String("user") && m.turn >= 0 && !m_journal.entriesFrom(m.turn).isEmpty();
}

void AgentPanel::beginEdit(int index)
{
    if (!canEdit(index) || !m_input->isEnabled())
        return;
    const Message &m = m_session.messages.at(index);
    m_editIndex = index;
    int later = 0;
    for (int i = index + 1; i < m_session.messages.size(); ++i)
        if (m_session.messages.at(i).role == QLatin1String("user"))
            ++later;
    QSet<QString> files;
    for (const Journal::Entry &e : m_journal.entriesFrom(m.turn))
        files.insert(e.path);
    QString text = later == 0 ? tr("Editing your last message: QODE's reply to it will be replaced.")
                              : tr("Editing this message: the %n later message(s) and their replies will be removed.", nullptr, later);
    if (!files.isEmpty())
        text += QLatin1Char(' ') + tr("QODE's changes to %n file(s) since then are undone.", nullptr, int(files.size()));
    text += QLatin1Char(' ') + tr("Commands that ran are not undone.");
    m_editLabel->setText(text);
    m_editBanner->show();
    m_input->setPlainText(m.text);
    m_input->moveCursor(QTextCursor::End);
    setQuote(m.quote);
    m_input->setFocus();
}

void AgentPanel::cancelEdit()
{
    if (m_editIndex < 0)
        return;
    m_editIndex = -1;
    m_editBanner->hide();
    m_input->clear();
    setQuote(QString());
}

QStringList AgentPanel::revertFrom(int turn, QStringList *leftAlone)
{
    Journal::Scope scope;
    scope.turn = turn;
    scope.andLater = true;
    const Journal::Result r = m_journal.undo(scope);
    leftAlone->clear();
    for (const QString &p : r.conflictPaths)
        if (!leftAlone->contains(p))
            leftAlone->append(p);
    scheduleProjectChanged();
    return r.done;
}

// Puts the project back to how it was before a message, without changing the chat. One undo group, so Redo brings
// it all back; files the user changed since stay as they are.
void AgentPanel::restoreTo(int index)
{
    if (!canRestore(index))
        return;
    const Message &m = m_session.messages.at(index);
    const auto entries = m_journal.entriesFrom(m.turn);
    QStringList lines;
    for (const auto &e : entries)
        lines << QStringLiteral("%1 %2").arg(e.what, e.path);
    if (lines.size() > 14)
        lines = lines.mid(0, 14) + QStringList{tr("… and %1 more").arg(entries.size() - 14)};
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("Restore the project"));
    box.setText(tr("Undo QODE's changes since \"%1\"? The chat stays as it is; Redo undone changes brings them back.")
                    .arg(m.text.simplified().left(60)));
    box.setInformativeText(lines.join(QLatin1Char('\n')));
    QPushButton *yes = box.addButton(tr("Restore"), QMessageBox::AcceptRole);
    box.addButton(tr("Cancel"), QMessageBox::RejectRole);
    box.setDefaultButton(yes);
    box.exec();
    if (box.clickedButton() != yes)
        return;
    const QString what = m.text.simplified().left(80);
    QStringList leftAlone;
    const QStringList done = revertFrom(m.turn, &leftAlone);
    saveJournal();
    if (!done.isEmpty())
        m_restored = QStringLiteral("[The user restored the project to how it was before their message \"%1\": your changes since then were undone.%2]\n\n")
                         .arg(what, leftAlone.isEmpty() ? QString() : QStringLiteral(" Files they changed since were kept: %1.").arg(leftAlone.join(QStringLiteral(", "))));
    QString note = done.isEmpty() ? tr("Nothing was undone.") : tr("Restored to before \"%1\": undid %2 change(s): %3.").arg(what).arg(done.size()).arg(done.join(QStringLiteral(", ")));
    if (!leftAlone.isEmpty())
        note += QLatin1Char(' ') + tr("Left alone, as they were changed since (earlier versions are in Local History): %1.").arg(leftAlone.join(QStringLiteral(", ")));
    addNote(note);
}

// Reject on a change card: reverts every change the turn made to that file (a later change of the user's asks first).
void AgentPanel::rejectFile(int turn, const QString &path)
{
    if (m_busy)
        return;
    Journal::Scope scope;
    scope.turn = turn;
    scope.path = path;
    Journal::Result r = m_journal.undo(scope);
    if (!r.conflicts.isEmpty()) {
        QMessageBox ask(this);
        ask.setIcon(QMessageBox::Warning);
        ask.setWindowTitle(tr("File changed since"));
        ask.setText(tr("%1 was changed after QODE left it. Revert it anyway (your later changes to it are lost)?").arg(path));
        QPushButton *force = ask.addButton(tr("Revert Anyway"), QMessageBox::DestructiveRole);
        ask.addButton(tr("Keep It"), QMessageBox::RejectRole);
        ask.exec();
        if (ask.clickedButton() == force) {
            scope.force = true;
            const Journal::Result more = m_journal.undo(scope);
            r.done << more.done;
            r.conflicts = more.conflicts;
        }
    }
    saveJournal();
    scheduleProjectChanged();
    if (!r.done.isEmpty() && !m_rejected.contains(path))
        m_rejected << path;
    rebuild(true);
    if (!r.error.isEmpty())
        addNote(tr("Nothing was reverted: %1.").arg(r.error));
}

// Restore on a rejected card: the revert is redone.
void AgentPanel::restoreFile(const QString &path)
{
    if (m_busy)
        return;
    const Journal::Result r = m_journal.redo(path);
    saveJournal();
    scheduleProjectChanged();
    if (!r.done.isEmpty())
        m_rejected.removeAll(path);
    rebuild(true);
    if (!r.conflicts.isEmpty())
        addNote(tr("Not restored: %1.").arg(r.conflicts.join(QStringLiteral("; "))));
    else if (!r.error.isEmpty())
        addNote(tr("Not restored: %1.").arg(r.error));
}

// Replaces a file's whole text: through the editor tab when it is open (so Ctrl+Z still works), saved at once so that
// the disk and the git status match; straight to disk otherwise.
bool AgentPanel::writeText(const QString &abs, const QString &text)
{
    const LocalHistory::Reason reason(LocalHistory::Kind::QodeEdit);
    if (m_editors) {
        if (Document *d = m_editors->documentForPath(abs)) {
            CodeEditor *ed = m_editors->editorFor(d);
            if (ed && !ed->isReadOnly()) {
                LspTextEdit t;
                t.startLine = 0;
                t.startColumn = 0;
                t.endLine = qMax(0, ed->document()->blockCount() - 1);
                t.endColumn = 1 << 28; // past the end: the editor clamps it
                t.text = text;
                if (!ed->applyTextEdits({t}))
                    return false;
                m_editors->saveQuietly(d);
                return true;
            }
        }
    }
    QDir().mkpath(QFileInfo(abs).absolutePath());
    const QByteArray bytes = FileManager::textBytes(abs, text); // keeps a BOM or UTF-16
    LocalHistory::recordWrite(abs, bytes);
    return FileManager::writeFile(abs, bytes, nullptr);
}

void AgentPanel::scheduleProjectChanged()
{
    m_changedTimer->start();
}

// --- language server diagnostics -----------------------------------------------------------------------------------

AgentTools::Hooks AgentPanel::ideHooks(std::function<bool()> cancelled)
{
    AgentTools::Hooks h = m_tools.hooks();
    h.apply = nullptr;
    h.saveFiles = nullptr;
    h.pathDeleted = nullptr;
    h.pathMoved = nullptr;
    h.approve = [](const QString &, const QString &, const QString &, const QJsonObject &, QString *) { return true; };
    h.diagnostics = [this, cancelled](const QString &abs, QVector<Diag> *rows, bool afterEdit, bool settle) {
        const QString out = collectDiagnostics(abs, rows, afterEdit, settle, cancelled);
        if (!m_run) // Claude Code asked: no chat run closes the background copy later
            closeBackgroundDocuments();
        return out;
    };
    return h;
}

Document *AgentPanel::lspDocument(const QString &abs, bool open)
{
    if (!m_editors)
        return nullptr;
    if (Document *d = m_editors->documentForPath(abs))
        return d;
    Document *d = m_background.value(abs);
    if (d && open) {
        QString disk; // the chat wrote the file since it was loaded: the server gets the new text as an edit
        if (FileManager::readText(abs, &disk) && disk.replace(QStringLiteral("\r\n"), QStringLiteral("\n")) != d->text()) {
            QTextCursor c(d->textDocument());
            c.select(QTextCursor::Document);
            c.insertText(disk);
        }
    }
    if (d || !open || !m_lsp)
        return d;
    d = new Document(this);
    QString err;
    if (!d->load(abs, &err)) {
        delete d;
        return nullptr;
    }
    d->setProperty("qodeBackground", true); // LspManager: a tab opened on the file replaces it
    m_background.insert(abs, d);
    m_lsp->documentOpened(d);
    return d;
}

void AgentPanel::closeBackgroundDocuments()
{
    const auto docs = std::exchange(m_background, {});
    for (Document *d : docs)
        delete d; // the server hears didClose
}

QString AgentPanel::collectDiagnostics(const QString &abs, QVector<Diag> *rows, bool afterEdit, bool settle, const std::function<bool()> &cancelled)
{
    if (!m_lsp || !m_editors)
        return tr("language server integration is not available");
    QStringList paths;
    if (!abs.isEmpty()) {
        if (!lspDocument(abs, true)) // the server only analyses open files: a copy in the background, no tab
            return tr("%1 could not be read").arg(QFileInfo(abs).fileName());
        paths << abs;
    } else {
        for (const QString &p : m_editors->openFilePaths())
            if (Platform::isUnder(p, m_root))
                paths << p;
    }
    auto served = [&] {
        for (const QString &p : std::as_const(paths))
            if (Document *d = lspDocument(p, false))
                if (m_lsp->isServed(d))
                    return true;
        return false;
    };
    auto wait = [this](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    // A server that was just asked to start needs a moment; after an edit it is known to be starting (the first Kotlin
    // or Java file of a session can take a while).
    QElapsedTimer clock;
    clock.start();
    const int startLimit = afterEdit ? 30000 : 4000;
    while (!served() && clock.elapsed() < startLimit && !cancelled())
        wait(150);
    if (!served())
        return tr("no language server is running for %1; use run_command to build or test instead").arg(abs.isEmpty() ? tr("the open files") : QFileInfo(abs).fileName());

    // Send the latest edits now and wait until the server has reported on exactly that text. A report counts even when
    // nothing changed (LspManager::diagnosticsVersion), so the errors of the text before an edit are never passed off as
    // the current ones, and an edit that changes nothing does not wait for a report that never comes.
    QVector<QPair<QString, int>> want; // path, version sent
    for (const QString &p : std::as_const(paths))
        if (Document *d = lspDocument(p, false)) {
            const int version = m_lsp->syncNow(d);
            if (version >= 0)
                want.append({p, version});
        }
    auto fresh = [&] {
        for (const auto &w : std::as_const(want)) {
            Document *d = lspDocument(w.first, false);
            if (d && m_lsp->diagnosticsVersion(d) < w.second)
                return false;
        }
        return true;
    };
    const int limit = afterEdit ? 15000 : 12000;
    clock.restart();
    if (!fresh()) {
        QEventLoop loop;
        QTimer poll;
        connect(m_lsp, &LspManager::diagnosticsReported, &loop, [&] {
            if (fresh())
                loop.quit();
        });
        connect(&poll, &QTimer::timeout, &loop, [&] {
            if (cancelled() || clock.elapsed() > limit || fresh())
                loop.quit();
        });
        poll.start(100);
        loop.exec();
    }
    const bool late = !fresh();
    if (settle && !late) {
        // Any report restarts the quiet time; LspManager re-pulls 800 ms after a server's refresh request.
        QEventLoop loop;
        QTimer quiet, cap, poll;
        quiet.setSingleShot(true);
        cap.setSingleShot(true);
        connect(&quiet, &QTimer::timeout, &loop, &QEventLoop::quit);
        connect(&cap, &QTimer::timeout, &loop, &QEventLoop::quit);
        connect(m_lsp, &LspManager::diagnosticsReported, &loop, [&quiet] { quiet.start(1500); });
        connect(&poll, &QTimer::timeout, &loop, [&] {
            if (cancelled())
                loop.quit();
        });
        quiet.start(1500);
        cap.start(6000);
        poll.start(100);
        loop.exec();
    }

    for (const QString &p : std::as_const(paths))
        for (const LspDiagnostic &d : m_lsp->diagnostics(p))
            rows->append(toDiag(p, d));
    if (late && !cancelled())
        return tr("the language server had not finished checking the latest text after %1 s; these results may be out of date").arg(limit / 1000);
    return {};
}

void AgentPanel::stop()
{
    endApproval(Approval::Deny); // a card waiting for the user answers Deny; the run then stops
    if (m_compacting) { // reports "Cancelled" through the callback
        m_gemini->cancel();
        m_claude->cancel();
    } else if (m_run) {
        for (const QPointer<AgentRun> &e : std::as_const(m_explores))
            if (e)
                e->cancel(); // the parent's explore call returns "cancelled", then the parent stops
        m_run->cancel(); // reports "Stopped." through failed()
    }
}

// Drops a run without reporting it (the chat or project it belonged to is going away).
void AgentPanel::abandonRun()
{
    if (m_compacting) {
        ++m_compactGen; // its answer belongs to a chat that is gone
        m_compacting = false;
        m_gemini->cancel();
        m_claude->cancel();
    }
    endApproval(Approval::Deny);
    for (const QPointer<AgentRun> &e : std::as_const(m_explores))
        if (e)
            e->cancel();
    if (!m_run)
        return;
    AgentRun *run = m_run;
    m_run = nullptr;
    run->disconnect(this);
    run->cancel();
    run->deleteLater();
    m_liveView = nullptr;
    m_live = Message();
}

void AgentPanel::finishRun(const QString &error)
{
    if (m_run)
        m_run->deleteLater();
    m_run = nullptr;
    if (m_liveView)
        m_liveView->endLive();
    m_liveView = nullptr;
    for (Block &b : m_live.blocks)
        b.done = true;
    if (!m_live.blocks.isEmpty()) {
        m_live.time = QDateTime::currentDateTime();
        m_live.ms = m_runClock.elapsed();
        // Frozen here: later requests replay it verbatim. Past the chat's budget a turn keeps only its actions() line,
        // so no earlier digest ever has to change (that would move the cached prefix); /compact starts the budget over.
        if (m_session.digestSize() < Session::kDigestBudget)
            m_live.digest = m_live.buildDigest(Session::kDigestChars);
        m_session.messages.append(m_live);
    }
    m_live = Message();
    if (!error.isEmpty()) {
        Message e;
        e.role = QStringLiteral("error");
        e.text = error;
        e.time = QDateTime::currentDateTime();
        m_session.messages.append(e);
    }
    setBusy(false);
    closeBackgroundDocuments();
    saveSession();
    saveJournal();
    scheduleProjectChanged();
    const bool go = error.isEmpty() || m_sendNow; // after Stop or an error the queue waits
    if (m_viewing && !(go && !m_queue.isEmpty())) {
        // It ended while another chat was shown: that one becomes the current chat, the bar offers the finished one.
        if (error != QLatin1String("Stopped."))
            notifyRunEnd(error);
        const QString ranId = m_session.id, ranTitle = m_session.title, shownId = m_viewSession.id;
        m_sendNow = false;
        endViewing();
        loadSession(shownId);
        m_bgId = ranId;
        m_bgTitle = ranTitle;
        m_bgDone = true;
        updateBgBanner();
        return;
    }
    rebuild();
    m_input->setFocus();
    if (error != QLatin1String("Stopped.") && !(go && !m_queue.isEmpty())) // queued messages: once, after the last
        notifyRunEnd(error);
    m_sendNow = false;
    if (m_queue.isEmpty())
        return;
    m_queueHeld = !go;
    updateQueue();
    if (go)
        QTimer::singleShot(0, this, &AgentPanel::sendNext);
}

// Shows `s` while QODE works on in m_session: the transcript only (no footers, no review buttons, no edit), the
// input off. The running turn and an approval card wait hidden (rebuild).
void AgentPanel::viewChat(const Session &s)
{
    m_viewing = true;
    m_viewSession = s;
    cancelEdit();
    updateBgBanner();
    updateNotice();
    rebuild();
}

void AgentPanel::backToRunningChat()
{
    if (!m_viewing)
        return;
    endViewing();
    updateNotice();
    rebuild();
}

void AgentPanel::endViewing()
{
    if (!m_viewing)
        return;
    m_viewing = false;
    m_viewSession = Session();
    if (!m_bgDone)
        clearBgBanner();
}

void AgentPanel::openFinishedChat()
{
    if (m_viewing)
        backToRunningChat();
    else if (m_bgDone && !m_bgId.isEmpty() && !m_run)
        loadSession(m_bgId);
}

void AgentPanel::updateBgBanner()
{
    const QString title = (m_viewing ? m_session.title : m_bgTitle).simplified().left(60);
    if (m_viewing) {
        m_bgLabel->setText(m_approval ? tr("QODE is waiting for your answer in “%1”.").arg(title)
                                      : tr("QODE is working in “%1”. This chat is read only until it is done.").arg(title));
        m_bgOpen->setText(tr("Back to It"));
        m_bgClose->hide();
    } else if (m_bgDone && !m_bgId.isEmpty()) {
        m_bgLabel->setText(tr("QODE finished in “%1”.").arg(title));
        m_bgOpen->setText(tr("Open It"));
        m_bgClose->show();
    }
    m_bgBanner->setVisible(m_viewing || (m_bgDone && !m_bgId.isEmpty()));
}

void AgentPanel::clearBgBanner()
{
    m_bgId.clear();
    m_bgTitle.clear();
    m_bgDone = false;
    if (m_bgBanner)
        m_bgBanner->setVisible(m_viewing);
    if (m_viewing)
        updateBgBanner();
}

// A run ended by itself: a desktop notice when QODE's window is not in front or the chat is hidden, and runFinished
// for the window's chip.
void AgentPanel::notifyRunEnd(const QString &error)
{
    QString summary;
    if (!error.isEmpty()) {
        summary = tr("Stopped: %1").arg(error.section(QLatin1Char('\n'), 0, 0).left(120));
    } else {
        const Message *last = nullptr;
        for (int i = m_session.messages.size() - 1; i >= 0 && !last; --i)
            if (m_session.messages.at(i).role == QLatin1String("assistant"))
                last = &m_session.messages.at(i);
        QSet<QString> files;
        if (last && last->turn >= 0)
            for (const Journal::Entry &e : m_journal.entries(last->turn))
                files.insert(e.path);
        QStringList parts;
        if (!files.isEmpty())
            parts << tr("%n file(s) changed", nullptr, int(files.size()));
        QString answer = last ? last->answer().simplified() : QString();
        if (answer.size() > 100)
            answer = answer.left(100) + QStringLiteral("…");
        parts << (answer.isEmpty() ? m_session.title : answer);
        summary = parts.join(QStringLiteral(" · "));
    }
    emit runFinished(summary);
    if (window()->isActiveWindow() && isVisible() && !m_viewing)
        return;
    QApplication::alert(window());
    DesktopNotify::instance().notify(error.isEmpty() ? tr("QODE finished") : tr("QODE stopped"), summary,
                                     QStringLiteral("qode-chat-%1-finished").arg(quintptr(this), 0, 16));
}

void AgentPanel::setBusy(bool busy)
{
    if (busy && !m_busy)
        m_runClock.start();
    m_busy = busy;
    if (busy && m_editIndex >= 0) { // a run started some other way: the draft stays, as a new message
        m_editIndex = -1;
        m_editBanner->hide();
    }
    if (busy)
        m_clockTimer->start();
    else
        m_clockTimer->stop();
    if (busy != m_keyWatch) { // only while a run goes: every event of the application passes the filter
        m_keyWatch = busy;
        if (busy)
            qApp->installEventFilter(this);
        else
            qApp->removeEventFilter(this);
        m_lastKeyDoc = nullptr;
    }
    m_modelBtn->setEnabled(!busy);
    m_send->setToolTip(busy ? tr("Stop (with a message written: queue it for after this run)") : tr("Send (Ctrl+Enter)"));
    applyTheme();
    updateMeter();
    updateNotice();
    updateContext();
}

// --- mentions -----------------------------------------------------------------------------------------------------

void AgentPanel::updateMentions(const QString &query)
{
    if (m_files.isEmpty() || !m_input->isEnabled()) {
        closeMentions();
        return;
    }
    QStringList result;
    if (query.isEmpty()) {
        if (m_editors)
            for (const QString &p : m_editors->openFilePaths())
                if (Platform::isUnder(p, m_root) && m_fileSet.contains(relative(p)))
                    result << relative(p);
        for (const QString &f : m_files) {
            if (result.size() >= 8)
                break;
            if (!result.contains(f))
                result << f;
        }
    } else {
        QVector<QPair<int, int>> scored;
        for (int i = 0; i < m_files.size(); ++i) {
            const QString &f = m_files.at(i);
            const int s = FuzzyMatcher::score(query, f, f.lastIndexOf(QLatin1Char('/')) + 1);
            if (s >= 0)
                scored.append({s, i});
        }
        std::sort(scored.begin(), scored.end(), [](const auto &a, const auto &b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        for (int i = 0; i < qMin(8, int(scored.size())); ++i)
            result << m_files.at(scored.at(i).second);
    }
    result = result.mid(0, 8);
    // The special mentions: first when the query names one, after the open files when nothing is typed yet.
    const QStringList specials = specialMentions(query);
    if (!query.isEmpty())
        result = (specials + result).mid(0, 10);
    else
        result = (result.mid(0, 4) + specials + result.mid(4)).mid(0, 10);
    if (result.isEmpty()) {
        closeMentions();
        return;
    }
    m_popup->setItems(result);
    m_input->setMentionOpen(true);
    m_popup->showAbove(m_inputBox);
}

void AgentPanel::closeMentions()
{
    m_slash = false;
    m_input->setMentionOpen(false);
    if (m_popup->isVisible())
        m_popup->hide();
}

// The same reply gives the same key, so rebuild() can keep its view.
QString AgentPanel::turnKey(const Message &m)
{
    return QStringLiteral("%1|%2|%3|%4|%5")
        .arg(m.turn)
        .arg(m.time.toMSecsSinceEpoch())
        .arg(m.blocks.size())
        .arg(qHash(m.answer()))
        .arg(m.model);
}

// --- transcript ---------------------------------------------------------------------------------------------------

namespace {
// A small icon button in a message's header, shown while the pointer is over the message.
class BubbleAction : public QToolButton
{
public:
    BubbleAction(QWidget *host, const QString &icon, const QString &tip)
        : QToolButton(host), m_host(host)
    {
        setAutoRaise(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(tip);
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        setIcon(Icons::tinted(icon, t.textMuted));
        const int s = SettingsManager::instance().scaled(13);
        setIconSize(QSize(s, s));
        QSizePolicy sp = sizePolicy();
        sp.setRetainSizeWhenHidden(true);
        setSizePolicy(sp);
        host->installEventFilter(this);
        hide();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_host && (event->type() == QEvent::Enter || event->type() == QEvent::Leave))
            QTimer::singleShot(0, this, [this] { setVisible(m_host->underMouse()); });
        return QToolButton::eventFilter(watched, event);
    }

private:
    QWidget *m_host;
};
} // namespace

QWidget *AgentPanel::userBubble(const Message &m, int index)
{
    auto *box = new QFrame;
    box->setObjectName(QStringLiteral("aiUser"));
    auto *l = new QVBoxLayout(box);
    l->setContentsMargins(10, 8, 10, 9);
    l->setSpacing(4);
    auto *who = new QLabel(tr("YOU"), box);
    who->setObjectName(QStringLiteral("aiWho"));
    auto *head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    head->addWidget(who, 1);
    if (canRestore(index)) {
        auto *restore = new BubbleAction(box, QStringLiteral(":/new-icons/history.svg"), tr("Restore the project to before this message"));
        connect(restore, &QToolButton::clicked, this, [this, index] { restoreTo(index); });
        head->addWidget(restore);
    }
    if (canEdit(index)) {
        auto *edit = new BubbleAction(box, QStringLiteral(":/new-icons/pencil.svg"), tr("Edit this message and send it again"));
        connect(edit, &QToolButton::clicked, this, [this, index] { beginEdit(index); });
        head->addWidget(edit);
    }
    auto *copy = new CopyButton(box, false);
    copy->setSource([text = m.text] { return text; });
    copy->revealOnHover(box);
    head->addWidget(copy);
    l->addLayout(head);
    if (!m.files.isEmpty()) {
        auto *files = new QLabel(m.files.join(QStringLiteral("  ·  ")), box);
        files->setObjectName(QStringLiteral("aiWho"));
        files->setWordWrap(true);
        l->addWidget(files);
    }
    if (!m.quote.isEmpty()) {
        auto *quote = new AiQuote(box);
        quote->setText(m.quote);
        l->addWidget(quote);
    }
    if (!m.text.isEmpty()) {
        auto *text = new QLabel(m.text, box);
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->addWidget(text);
    }
    if (!m.images.isEmpty()) {
        auto *row = new claudecode::FlowLayout;
        for (const QJsonValue &v : m.images) {
            const QJsonObject img = v.toObject();
            row->addWidget(claudecode::thumbnailLabel(
                claudecode::ImageAttachment::fromBase64(img.value("mimeType").toString(), img.value("data").toString().toLatin1()), 64, box));
        }
        l->addLayout(row);
    }
    return box;
}

void AgentPanel::wireTurn(AgentTurnView *view)
{
    connect(view, &AgentTurnView::openRequested, this, [this](const QString &rel) {
        QString abs;
        if (AiEdits::resolveInside(m_root, rel, &abs))
            emit openFileRequested(abs);
    });
    connect(view, &AgentTurnView::linkClicked, this, &AgentPanel::followLink);
    connect(view, &AgentTurnView::askRequested, this, &AgentPanel::askAbout);
    connect(view, &AgentTurnView::quoteRequested, this, &AgentPanel::setQuote);
}

QWidget *AgentPanel::emptyHint()
{
    const SettingsManager &s = SettingsManager::instance();
    const int allowed = int(s.commandRules(false, true).size() + (m_root.isEmpty() ? 0 : s.commandRules(true, true).size()));
    const QString link = QStringLiteral("<a href=\"qode:commands\" style=\"color: %1;\">%2</a>")
                             .arg(Theme::byName(s.theme()).agentView().accent.name(), tr("Command Permissions"));
    const QString asks = allowed == 0 ? tr("Running a command or deleting a file always asks you first (%1).").arg(link)
                         : allowed == 1
                             ? tr("Running a command or deleting a file asks you first, except 1 command you allowed (%1).").arg(link)
                             : tr("Running a command or deleting a file asks you first, except %1 commands you allowed (%2).").arg(allowed).arg(link);
    auto *l = new QLabel(tr("<p><b>Start talking to QODE.</b></p>"
                            "<p>QODE works on its own: it searches and reads your project, edits files, runs builds and tests, and reports what it did. "
                            "Files open in the editor get its edits as unsaved, undoable changes; other files are saved without opening a tab. "
                            "Each change can be reviewed and rejected in the chat.</p>"
                            "<p>%1 Type <b>@</b> to point at a file.</p>").arg(asks));
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    connect(l, &QLabel::linkActivated, this, [this](const QString &link) {
        if (link == QLatin1String("qode:commands"))
            showCommandRules();
    });
    l->setObjectName(QStringLiteral("aiHint"));
    l->setContentsMargins(6, 12, 6, 0);
    return l;
}

void AgentPanel::rebuild(bool keepScroll)
{
    const int scrollAt = m_scroll->verticalScrollBar()->value();
    // The live turn stays across a rebuild while its run goes (hidden while another chat is shown).
    AgentTurnView *live = m_busy ? m_liveView : nullptr;
    m_liveView = live;
    const Session &shown = m_viewing ? m_viewSession : m_session;
    updateUsage();        // every change of the chat (new, loaded, run finished, compacted) comes through here
    QWidget *card = m_approval ? m_approval->card.data() : nullptr; // a card waiting for the user stays
    // A reply's view (Markdown, tool rows, diff cards) is the costly part: an unchanged reply keeps its view, so a
    // finished run, a note or an undo in a long chat does not lay out every earlier reply again.
    QHash<QString, AgentTurnView *> cached;
    for (auto it = m_turnViews.cbegin(); it != m_turnViews.cend(); ++it)
        if (it.value())
            cached.insert(it.key(), it.value());
    m_turnViews.clear();
    while (m_listLayout->count() > 1) {
        QLayoutItem *it = m_listLayout->takeAt(0);
        if (QWidget *w = it->widget(); w && w != card && w != live) {
            auto *view = qobject_cast<AgentTurnView *>(w);
            if (!view || std::find(cached.cbegin(), cached.cend(), view) == cached.cend())
                w->deleteLater(); // a kept view stays shown: hiding and showing it would lay it out again
        }
        delete it;
    }
    int at = 0;
    auto add = [&](QWidget *w) { m_listLayout->insertWidget(at++, w); };
    m_lastTurn = nullptr;
    if (shown.messages.isEmpty() && (!m_busy || m_viewing))
        add(emptyHint());
    int lastReply = -1;
    for (int i = 0; i < shown.messages.size(); ++i)
        if (shown.messages.at(i).role == QLatin1String("assistant"))
            lastReply = i;
    for (int i = 0; i < shown.messages.size(); ++i) {
        const Message &m = shown.messages.at(i);
        if (m.role == QLatin1String("user")) {
            add(userBubble(m, i));
        } else if (m.role == QLatin1String("assistant")) {
            const QString key = turnKey(m);
            AgentTurnView *view = cached.take(key);
            const bool reused = view != nullptr;
            if (!reused) {
                view = new AgentTurnView(m.model, m_list);
                view->setBlocks(m.blocks);
                view->setPlan(m.plan);
                view->setStats(m);
                wireTurn(view);
            }
            m_turnViews.insert(key, view);
            bool review = false;
            if (m.turn >= 0 && !m_viewing) { // the journal is the running chat's
                // Each change card: Reject while its file's changes of this turn are in, Restore once they were reverted.
                QSet<QString> applied, reverted;
                for (const Journal::Entry &e : m_journal.entries(m.turn))
                    applied.insert(e.path);
                reverted = m_journal.revertedPaths(m.turn);
                // Not in the journal at all: undone and its redo dropped by a later change (an empty journal says nothing).
                const bool known = !m_journal.isEmpty() || m_journal.canRedo();
                review = view->setReview([&](const QString &path) {
                    return applied.contains(path) ? 1 : reverted.contains(path) ? 2 : known ? 3 : 0;
                });
                const int turn = m.turn;
                if (!reused) {
                    connect(view, &AgentTurnView::rejectRequested, this, [this, turn](const QString &path) { rejectFile(turn, path); });
                    connect(view, &AgentTurnView::restoreRequested, this, &AgentPanel::restoreFile);
                }
            }
            add(view);
            m_lastTurn = view;
            view->setCopyPinned(i == lastReply); // pinning each and unpinning it again showed and hid every Copy button
            if (QWidget *footer = m_viewing ? nullptr : turnFooter(m, review ? view : nullptr, i == lastReply))
                add(footer);
        } else if (m.role == QLatin1String("summary")) {
            add(summaryCard(m));
        } else if (m.role == QLatin1String("mcp")) {
            add(mcpCard());
        } else if (m.role == QLatin1String("note")) {
            auto *n = new QLabel(m.text);
            n->setObjectName(QStringLiteral("aiHint"));
            n->setWordWrap(true);
            n->setContentsMargins(6, 0, 6, 0);
            n->setTextInteractionFlags(Qt::TextSelectableByMouse);
            add(n);
        } else {
            auto *e = new QLabel(m.text);
            e->setObjectName(QStringLiteral("aiError"));
            e->setWordWrap(true);
            e->setTextInteractionFlags(Qt::TextSelectableByMouse);
            add(e);
        }
    }
    if (live) {
        live->setVisible(!m_viewing);
        if (!m_viewing) {
            add(live);
            m_lastTurn = live;
        }
    }
    if (card) {
        card->setVisible(!m_viewing);
        if (!m_viewing)
            add(card);
    }
    for (AgentTurnView *view : std::as_const(cached)) // replies that are gone (a new chat, a rewind)
        view->deleteLater();
    updateModeButton();
    m_stick = !keepScroll;
    QTimer::singleShot(0, this, [this, keepScroll, scrollAt] {
        m_scroll->verticalScrollBar()->setValue(keepScroll ? scrollAt : m_scroll->verticalScrollBar()->maximum());
    });
}

// Under each assistant turn: what it changed, with Undo / Redo (the time and tokens are in the turn view).
QWidget *AgentPanel::turnFooter(const Message &m, AgentTurnView *review, bool last)
{
    // A plan (Plan mode) that is the chat's last reply: Apply runs it, Edit puts it into the input to change first.
    const bool plan = last && !m_busy && m.mode == QLatin1String("plan") && !m.answer().isEmpty();
    const auto entries = m.turn >= 0 ? m_journal.entries(m.turn) : QVector<Journal::Entry>();
    const bool canRedo = m.turn >= 0 && m_journal.canRedo(m.turn);
    QStringList facts;
    if (!entries.isEmpty()) {
        QSet<QString> files;
        int added = 0, removed = 0;
        for (const auto &e : entries) {
            files.insert(e.path);
            added += e.added;
            removed += e.removed;
        }
        facts << tr("%n file(s) changed", nullptr, int(files.size())) + QStringLiteral("  +%1 −%2").arg(added).arg(removed);
    } else if (canRedo) {
        facts << tr("Changes undone");
    }
    if (m.contextTokens > 100000)
        facts << tr("context is large: /compact is advised");
    if (plan)
        facts.prepend(tr("Plan: nothing was changed"));
    if (facts.isEmpty())
        return nullptr;

    auto *row = new QWidget;
    auto *l = new QHBoxLayout(row);
    l->setContentsMargins(4, 0, 2, 0);
    l->setSpacing(6);
    auto *text = new QLabel(facts.join(QStringLiteral("   ·   ")), row);
    text->setObjectName(QStringLiteral("agentFooter"));
    text->setWordWrap(true);
    l->addWidget(text, 1);
    const int turn = m.turn;
    if (plan) {
        auto *apply = new QPushButton(tr("Apply Plan"), row);
        apply->setObjectName(QStringLiteral("agentFooterBtn"));
        apply->setToolTip(tr("Switch to Act and have QODE carry out this plan"));
        connect(apply, &QPushButton::clicked, this, [this, m] { applyPlan(m); });
        l->addWidget(apply, 0, Qt::AlignTop);
        auto *edit = new QPushButton(tr("Edit Plan"), row);
        edit->setObjectName(QStringLiteral("agentFooterBtn"));
        edit->setToolTip(tr("Put the plan into the input to change it before applying it"));
        connect(edit, &QPushButton::clicked, this, [this, m] { editPlan(m); });
        l->addWidget(edit, 0, Qt::AlignTop);
    }
    if (review) {
        auto *all = new QPushButton(tr("Review Changes"), row);
        all->setObjectName(QStringLiteral("agentFooterBtn"));
        all->setToolTip(tr("Show the changed lines of every file; Reject on a file reverts it"));
        connect(all, &QPushButton::clicked, review, &AgentTurnView::expandChanges);
        l->addWidget(all, 0, Qt::AlignTop);
    }
    if (!entries.isEmpty()) {
        auto *undo = new QPushButton(tr("Undo"), row);
        undo->setObjectName(QStringLiteral("agentFooterBtn"));
        undo->setToolTip(tr("Undo everything QODE changed in this turn"));
        connect(undo, &QPushButton::clicked, this, [this, turn] { undoFromUi(turn, tr("the changes of this turn")); });
        l->addWidget(undo, 0, Qt::AlignTop);
    }
    if (canRedo) {
        auto *redo = new QPushButton(tr("Redo"), row);
        redo->setObjectName(QStringLiteral("agentFooterBtn"));
        redo->setToolTip(tr("Bring back the changes that were undone"));
        connect(redo, &QPushButton::clicked, this, &AgentPanel::redoFromUi);
        l->addWidget(redo, 0, Qt::AlignTop);
    }
    return row;
}

// The typing guard: an edit to a document the user typed in during the last two seconds waits until they pause (at
// most ten seconds), so QODE's change does not land in the middle of their line. The journal's "changed since" check
// keeps a later undo safe either way.
void AgentPanel::waitForTypingPause(const QVector<AiEdits::Edit> &edits)
{
    if (!m_editors || !m_lastKeyDoc || !m_lastKey.isValid())
        return;
    QString typedIn;
    for (const AiEdits::Edit &e : edits)
        if (Document *d = m_editors->documentForPath(m_root + QLatin1Char('/') + e.path); d && d->textDocument() == m_lastKeyDoc) {
            typedIn = e.path;
            break;
        }
    if (typedIn.isEmpty() || m_lastKey.elapsed() >= 2000)
        return;
    const QString status = m_status;
    m_status = tr("Waiting for you to pause typing in %1").arg(QFileInfo(typedIn).fileName());
    updateContext();
    QElapsedTimer waited;
    waited.start();
    while (m_lastKeyDoc && m_lastKey.elapsed() < 2000 && waited.elapsed() < 10000 && !m_tools.cancelled()) {
        QEventLoop loop;
        QTimer::singleShot(200, &loop, &QEventLoop::quit);
        loop.exec();
    }
    m_status = status;
    updateContext();
}

namespace {
QString exploreKey(const QString &question, const QStringList &paths)
{
    return question.trimmed() + QLatin1Char('\n') + paths.join(QLatin1Char('\n'));
}
} // namespace

// One explore helper: a nested run with the read-only tools (AgentTools::setSubTask, set by the caller) and a fresh
// history. Its requests go into the live turn's log; finishExplore turns what it found into the tool's answer.
AgentPanel::ExploreJob *AgentPanel::startExplore(const QString &question, const QStringList &paths)
{
    const AiEnv::Provider prov = provider();
    const bool own = SettingsManager::instance().aiExploreWithChatModel();
    const QString model = own ? m_modelName
                              : prov == AiEnv::Provider::Claude ? QStringLiteral("claude-haiku-5-5") : QStringLiteral("gemini-3.5-flash-lite");
    AgentRun::Config cfg;
    cfg.provider = prov;
    cfg.apiKey = AiEnv::apiKey(prov, m_root);
    cfg.model = model;
    cfg.effort = QStringLiteral("low");
    cfg.thinkingLevel = QStringLiteral("low");
    cfg.maxRounds = 12;
    cfg.systemInstruction = QStringLiteral(
        "You research one question about a software project for another coding agent, which will act on your answer. Project root: %1 "
        "(tool paths are relative to it). You can only search and read: nothing you do changes anything. Work fast: issue independent calls "
        "together (several searches or reads in one turn), prefer semantic_search and search_text over reading whole files, and stop as soon as "
        "you can answer. You have at most 12 turns.\n\n"
        "Answer in at most 25 lines: first the answer in a few sentences, then `Evidence:` with one line per place, `path:line — what is "
        "there`. Name exact files, functions and line numbers. Say plainly what you could not find. No advice on what to change unless the "
        "question asks.").arg(m_root) + m_tools.environmentPrompt();
    QString ask = question.trimmed();
    if (!paths.isEmpty())
        ask += QStringLiteral("\n\nStart from: %1").arg(paths.join(QStringLiteral(", ")));
    cfg.contents = QJsonArray{QJsonObject{{"role", "user"}, {"parts", userParts(ask, {})}}};

    auto *job = new ExploreJob;
    job->run = new AgentRun(&m_tools, this);
    m_explores.append(job->run);
    AgentRun *run = job->run;
    connect(run, &AgentRun::textDelta, this, [job](const QString &t) { job->answer += t; });
    connect(run, &AgentRun::toolStarted, this, [this, job](const QString &, const QString &call) {
        ++job->calls;
        job->trail << call;
        m_status = m_explores.size() > 1 ? tr("Exploring (%1 at once): %2").arg(m_explores.size()).arg(call) : tr("Exploring: %1").arg(call);
        updateContext();
    });
    connect(run, &AgentRun::usage, this, [job](const AgentRun::Usage &u) { job->used = u; });
    connect(run, &AgentRun::requestProgress, this, [this, model](const RequestStats &r) {
        RequestStats x = r;
        x.model = model;
        if (x.done)
            m_live.requestLog.append(x);
        if (m_liveView)
            m_liveView->setLiveStats(m_live.requestLog, x, !x.done, m_runClock.elapsed());
        updateUsage();
    });
    connect(run, &AgentRun::finished, this, [job] { job->done = true; });
    connect(run, &AgentRun::failed, this, [job](const QString &e) {
        job->error = e;
        job->done = true;
    });
    run->start(cfg);
    if (!run->running())
        job->done = true;
    return job;
}

// Waits (a local event loop: the window stays live) until every job has finished.
void AgentPanel::waitExplore(const QVector<ExploreJob *> &jobs)
{
    auto allDone = [&jobs] {
        for (const ExploreJob *j : jobs)
            if (!j->done)
                return false;
        return true;
    };
    if (allDone())
        return;
    QEventLoop loop;
    for (ExploreJob *j : jobs) {
        connect(j->run, &AgentRun::finished, &loop, [&] { if (allDone()) loop.quit(); }, Qt::QueuedConnection);
        connect(j->run, &AgentRun::failed, &loop, [&] { if (allDone()) loop.quit(); }, Qt::QueuedConnection);
    }
    loop.exec();
}

// The job's answer as the explore tool's result (the job is deleted).
ToolResult AgentPanel::finishExplore(ExploreJob *job)
{
    AgentRun *run = job->run;
    m_explores.removeAll(QPointer<AgentRun>(run));
    run->disconnect(this);
    run->deleteLater();
    m_subUsage.requests += job->used.requests;
    m_subUsage.prompt += job->used.prompt;
    m_subUsage.cached += job->used.cached;
    m_subUsage.output += job->used.output;

    QString answer = job->answer.trimmed();
    const QString error = job->error;
    const int calls = job->calls;
    ToolResult r;
    r.output = job->trail.join(QLatin1Char('\n'));
    delete job;
    if (answer.size() > 3000)
        answer = answer.left(3000) + QStringLiteral("\n… (clipped)");
    if (answer.isEmpty()) {
        r.ok = false;
        r.response = QJsonObject{{"error", error.isEmpty() ? QStringLiteral("the helper found no answer; search and read yourself") : error}};
        r.summary = error.isEmpty() ? tr("no answer") : tr("failed");
        return r;
    }
    QJsonObject resp{{"answer", answer}, {"tool_calls", calls}};
    if (!error.isEmpty())
        resp.insert("note", QStringLiteral("the helper stopped early (%1); the answer may be incomplete").arg(error.left(200)));
    r.response = resp;
    r.summary = tr("answered after %n call(s)", nullptr, calls);
    return r;
}

// Runs `jobs` (at most kExploreAtOnce side by side) and returns their results in the same order.
QVector<ToolResult> AgentPanel::runExplores(const QVector<QPair<QString, QStringList>> &questions)
{
    constexpr int kExploreAtOnce = 4; // more would mostly meet the provider's rate limit
    QVector<ToolResult> results;
    const bool wasReadOnly = m_tools.readOnly();
    const QString parentStatus = m_status;
    m_tools.setSubTask(true);
    for (int from = 0; from < questions.size(); from += kExploreAtOnce) {
        QVector<ExploreJob *> jobs;
        for (int i = from; i < qMin(from + kExploreAtOnce, int(questions.size())); ++i)
            jobs.append(startExplore(questions.at(i).first, questions.at(i).second));
        waitExplore(jobs);
        for (ExploreJob *j : jobs)
            results.append(finishExplore(j));
        if (m_tools.cancelled())
            break;
    }
    m_tools.setSubTask(false);
    m_tools.setReadOnly(wasReadOnly);
    m_status = parentStatus;
    updateContext();
    return results;
}

ToolResult AgentPanel::runExplore(const QString &question, const QStringList &paths)
{
    const auto ready = m_exploreReady.find(exploreKey(question, paths));
    if (ready != m_exploreReady.end()) { // answered side by side with the round's other explore calls (exploreAhead)
        const ToolResult r = ready.value();
        m_exploreReady.erase(ready);
        return r;
    }
    if (!m_explores.isEmpty() || !m_run) {
        ToolResult busy;
        busy.ok = false;
        busy.response = QJsonObject{{"error", "explore is busy"}};
        busy.summary = QStringLiteral("busy");
        return busy;
    }
    return runExplores({{question, paths}}).value(0);
}

void AgentPanel::exploreAhead(const QVector<QPair<QString, QStringList>> &questions)
{
    m_exploreReady.clear();
    if (!m_explores.isEmpty() || !m_run)
        return;
    const QVector<ToolResult> results = runExplores(questions);
    for (int i = 0; i < results.size(); ++i)
        m_exploreReady.insert(exploreKey(questions.at(i).first, questions.at(i).second), results.at(i));
}

void AgentPanel::setMode(const QString &mode)
{
    if (m_session.mode == mode)
        return;
    m_session.mode = mode;
    if (!m_session.messages.isEmpty())
        saveSession();
    updateModeButton();
    if (!m_busy)
        rebuild(true); // a plan's Apply / Edit only while its chat is in a state to apply it
}

void AgentPanel::updateModeButton()
{
    if (!m_modeBtn)
        return;
    for (const auto &c : kModes)
        if (m_session.mode == QLatin1String(c.id)) {
            m_modeBtn->setText(tr(c.label) + QStringLiteral("  ▾"));
            m_modeBtn->setToolTip(tr("Mode of the next message: %1").arg(tr(c.hint)));
        }
    m_modeBtn->setProperty("readOnly", !m_session.mode.isEmpty());
    m_modeBtn->style()->unpolish(m_modeBtn);
    m_modeBtn->style()->polish(m_modeBtn);
    for (QAction *a : m_modeBtn->menu()->actions())
        a->setChecked(a->data().toString() == m_session.mode);
}

// The plan is the reply just above, so it is in the history already: the request only points at it.
void AgentPanel::applyPlan(const Message &plan)
{
    if (m_busy)
        return;
    cancelEdit();
    updateNotice();
    if (!m_input->isEnabled())
        return;
    setMode(QString());
    const QStringList steps = planSteps(plan.answer());
    QString request = QStringLiteral("Carry out the plan from your last answer, step by step. Check the result (build, tests or "
                                     "diagnostics) when you are done, and say what differs from the plan, if anything.");
    m_pendingPlan.clear();
    if (steps.size() >= 2) {
        request += QStringLiteral("\n\nIts steps, numbered:\n");
        for (int i = 0; i < steps.size(); ++i) {
            request += QStringLiteral("%1. %2\n").arg(i + 1).arg(steps.at(i));
            m_pendingPlan.append({steps.at(i), false});
        }
        request += QStringLiteral("\nEach time you finish a step, call plan_progress with its number (together with your next calls), so "
                                  "the user sees how far you are. A step that turns out not to be needed: mark it done and say why at the end.");
    }
    startRun(tr("Apply the plan."), request, {});
}

void AgentPanel::editPlan(const Message &plan)
{
    cancelEdit();
    setMode(QString());
    m_input->setPlainText(tr("Carry out this plan, as changed here:") + QStringLiteral("\n\n") + plan.answer());
    m_input->moveCursor(QTextCursor::End);
    m_input->setFocus();
}

QWidget *AgentPanel::summaryCard(const Message &m)
{
    auto *box = new QFrame;
    box->setObjectName(QStringLiteral("aiUser"));
    auto *l = new QVBoxLayout(box);
    l->setContentsMargins(10, 8, 10, 8);
    l->setSpacing(4);
    auto *head = new QHBoxLayout;
    auto *who = new QLabel(tr("CONVERSATION COMPACTED"), box);
    who->setObjectName(QStringLiteral("aiWho"));
    auto *toggle = new QPushButton(tr("Show summary"), box);
    toggle->setObjectName(QStringLiteral("agentFooterBtn"));
    head->addWidget(who, 1);
    head->addWidget(toggle);
    l->addLayout(head);
    auto *hint = new QLabel(tr("The messages above are no longer sent to the model; it continues from this summary."), box);
    hint->setObjectName(QStringLiteral("aiHint"));
    hint->setWordWrap(true);
    l->addWidget(hint);
    auto *view = new MarkdownView(box);
    view->document()->setDocumentMargin(2);
    view->setStyleSheet(QStringLiteral("QTextBrowser { background: transparent; }"));
    view->setAutoHeight(true);
    view->showMarkdown(m.text);
    view->setVisible(false);
    l->addWidget(view);
    connect(toggle, &QPushButton::clicked, this, [view, toggle, this] {
        view->setVisible(!view->isVisible());
        toggle->setText(view->isVisible() ? tr("Hide summary") : tr("Show summary"));
    });
    return box;
}

void AgentPanel::followLink(const QUrl &url)
{
    QString abs;
    int line = 0;
    if (AiEdits::resolveFileLink(m_root, url, &abs, &line)) {
        emit openFileRequested(abs, line);
        return;
    }
    if (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https"))
        QDesktopServices::openUrl(url);
}

// On a wide window the transcript, model row and input stay one readable column in the middle.
void AgentPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    constexpr int kColumn = 920;
    const int side = qMax(10, (width() - kColumn) / 2);
    m_modelRow->setContentsMargins(side, 10, side, 6);
    m_noticeRow->setContentsMargins(side, 0, side, 6);
    m_listLayout->setContentsMargins(side, 8, side, 8);
    m_bottom->setContentsMargins(side, 4, side, 10);
}

bool AgentPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (m_keyWatch && event->type() == QEvent::KeyPress)
        if (auto *editor = qobject_cast<CodeEditor *>(watched)) {
            m_lastKeyDoc = editor->document();
            m_lastKey.restart();
        }
    if (watched == m_input && event->type() == QEvent::KeyPress && m_editIndex >= 0 && !m_popup->isVisible()
        && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        cancelEdit();
        return true;
    }
    if (watched == m_input && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
        m_inputBox->setProperty("focused", event->type() == QEvent::FocusIn);
        m_inputBox->style()->unpolish(m_inputBox);
        m_inputBox->style()->polish(m_inputBox);
    }
    return QWidget::eventFilter(watched, event);
}

void AgentPanel::applyTheme()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme()).agentView();
    // Called for every run's start and end (the send button): setting the same sheet again re-polished every widget of
    // the chat, which in a long chat took a few hundred ms.
    const QString sheet = QStringLiteral(
                      "QWidget#agentRoot, QWidget#aiList { background: %1; }"
                      "QWidget#agentHeader { background: %4; border-bottom: 1px solid %5; }"
                      "QWidget#agentHeader QLabel { background: transparent; border: none; }"
                      "QLabel#aiWho { color: %2; font-size: 8pt; letter-spacing: 1px; }"
                      "QLabel#aiHint { color: %2; }"
                      "QLabel#aiError { color: %3; background: transparent; padding: 2px 4px; }"
                      "QFrame#aiUser { background: %4; border: 1px solid %5; border-radius: 10px; }"
                      "QFrame#aiUser QLabel { background: transparent; }"
                      "QFrame#aiNotice { background: %4; border: 1px solid %5; border-radius: 10px; }"
                      "QFrame#aiNotice QLabel { background: transparent; }"
                      // the approval card (AgentPanelApproval.cpp), as the Claude Code view's permission card
                      "QLabel#ccCardTitle { font-weight: 600; }"
                      "QLabel#ccCode { font-family: monospace; background: %6; border: 1px solid %5; border-radius: 6px; padding: 6px 8px; }"
                      "QPushButton#ccPrimary { background: %7; color: %8; border: none; border-radius: 6px; padding: 3px 14px; font-size: 8pt; }"
                      "QFrame#aiInputBox { background: %6; border: 1px solid %5; border-radius: 10px; }"
                      "QFrame#aiInputBox[focused=\"true\"] { border-color: %7; }"
                      "AiInput { background: transparent; border: none; padding: 2px; }"
                      "QPushButton#aiModel { background: %6; border: 1px solid %5; border-radius: 8px; padding: 6px 12px; text-align: left; }"
                      "QLabel#aiModelText { background: transparent; }"
                      "QPushButton#aiModel:hover { border-color: %7; }"
                      "QPushButton#aiModel:disabled { color: %2; }"
                      "QPushButton#aiModel::menu-indicator { image: none; width: 0px; }"
                      "QToolButton#aiMode { color: %2; background: transparent; border: 1px solid %5; border-radius: 8px; padding: 5px 10px; }"
                      "QToolButton#aiMode:hover { border-color: %7; }"
                      "QToolButton#aiMode[readOnly=\"true\"] { color: %7; border-color: %7; }"
                      "QToolButton#aiMode::menu-indicator { image: none; width: 0px; }"
                      "QLineEdit#aiCustomModel { background: %6; border: 1px solid %5; border-radius: 6px; padding: 5px 8px; min-width: 200px; }"
                      "QLineEdit#aiCustomModel:focus { border-color: %7; }"
                      "QToolButton#aiSend { background: %7; border: none; border-radius: 13.5px; padding: 0px; }"
                      "QToolButton#aiSend:disabled { background: %4; }"
                      "QToolButton#aiUsage { color: %2; font-size: 8pt; padding: 2px 6px; }"
                      "QToolButton#aiUsage::menu-indicator { image: none; width: 0px; }"
                      "QLabel#agentFooter { color: %2; font-size: 8pt; background: transparent; }"
                      "QPushButton#agentFooterBtn { background: transparent; border: 1px solid %5; border-radius: 6px; padding: 2px 10px; font-size: 8pt; }"
                      "QPushButton#agentFooterBtn:hover { border-color: %7; }"
                      "QToolButton#aiAttach { background: transparent; border: none; border-radius: 6px; padding: 0px; }"
                      "QToolButton#aiAttach:hover { background: %4; }"
                      // image chips (claudecode::AttachmentBar) and the bubble's thumbnails, as in the Claude Code view
                      "QFrame#ccChip { background: %4; border: 1px solid %5; border-radius: 6px; }"
                      "QPushButton#ccChipText { background: transparent; border: none; padding: 1px 3px; text-align: left; }"
                      "QToolButton#ccChipX { background: transparent; border: none; border-radius: 4px; padding: 0px; }"
                      "QFrame#ccQueued { background: %4; border: 1px dashed %5; border-radius: 8px; }"
                      "QFrame#ccQueued QLabel { background: transparent; }"
                      "QToolButton#ccChipX:hover { background: %5; }"
                      "QLabel#ccThumb { background: %6; border: 1px solid %5; border-radius: 4px; }"
                      // The /mcp card (claudecode::McpCard, shared with the Claude Code view)
                      "QFrame#ccInfo { background: %4; border: 1px solid %5; border-radius: 10px; }"
                      "QFrame#ccInfo QLabel, QFrame#ccInfo QWidget { background: transparent; }"
                      "QLabel#ccInfoTitle { font-weight: 600; font-size: 11pt; }"
                      "QLabel#ccInfoStrong { font-weight: 600; }"
                      "QLabel#ccInfoSmall { color: %2; font-size: 8pt; }"
                      "QToolButton#ccInfoRefresh { border: none; border-radius: 4px; padding: 2px; }"
                      "QToolButton#ccInfoRefresh:hover { background: %5; }"
                      "QFrame#ccFileRow { background: transparent; border-radius: 6px; }"
                      "QFrame#ccFileRow:hover { background: %5; }"
                      "QPushButton#ccLink { background: transparent; border: none; padding: 2px 0px; color: %7; text-align: left; }"
                      "QPushButton#ccLink:hover { text-decoration: underline; }")
                      .arg(t.window.name(), t.textMuted.name(), t.danger.name(), t.panel.name(), t.border.name(), t.editorBg.name(), t.accent.name(),
                           t.onAccent().name());
    if (styleSheet() != sheet)
        setStyleSheet(sheet);
    const QString res = m_busy ? QStringLiteral(":/new-icons/square.svg") : QStringLiteral(":/new-icons/arrow-up.svg");
    m_modelArrow->setPixmap(Icons::pixmap(QStringLiteral(":/new-icons/chevron-down.svg"), t.textMuted, 14));
    updateModelButton();
    m_send->setIcon(Icons::tinted(res, t.onAccent()));
    m_send->setIconSize(QSize(16, 16));
    m_attachBtn->setIcon(Icons::tinted(QStringLiteral(":/new-icons/image.svg"), t.textMuted));
    m_attachBtn->setIconSize(QSize(16, 16));
}

} // namespace agent
