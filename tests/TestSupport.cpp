#include "TestSupport.h"

#include "FakeClaude.h"

#include "agent/AgentPanel.h"
#include "mcp/McpManager.h"
#include "ai/AiInput.h"
#include "editor/CodeEditor.h"
#include "editor/EditorManager.h"
#include "settings/SettingsManager.h"
#include "window/MainWindow.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <memory>

namespace {
std::unique_ptr<QTemporaryDir> g_home;
QString g_realHome;
std::vector<std::unique_ptr<QTemporaryDir>> g_projects;
} // namespace

namespace TestSupport {

void initEnvironment()
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    if (!qEnvironmentVariableIsSet("QTEST_FUNCTION_TIMEOUT"))
        qputenv("QTEST_FUNCTION_TIMEOUT", "180000"); // a hung test fails after 3 minutes
    g_home = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/qode-tests-XXXXXX"));
    if (!g_home->isValid())
        qFatal("no scratch home");
    const QString home = g_home->path();
    g_realHome = QDir::homePath();
    // The Gradle cache stays the user's own (a scratch one would download Gradle and every library again).
    if (!qEnvironmentVariableIsSet("GRADLE_USER_HOME"))
        qputenv("GRADLE_USER_HOME", (QDir::homePath() + QStringLiteral("/.gradle")).toUtf8());
    if (!qEnvironmentVariableIsSet("ANDROID_HOME") && QFileInfo::exists(QDir::homePath() + QStringLiteral("/Android/Sdk")))
        qputenv("ANDROID_HOME", (QDir::homePath() + QStringLiteral("/Android/Sdk")).toUtf8());
    qputenv("HOME", home.toUtf8());
    for (const char *var : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"}) {
        const QString sub = home + QLatin1Char('/') + QString::fromLatin1(var).mid(4).toLower();
        QDir().mkpath(sub);
        qputenv(var, sub.toUtf8());
    }
    qunsetenv("GEMINI_API_KEY");
    qunsetenv("GOOGLE_API_KEY");
    qputenv("ANTHROPIC_API_KEY", "sk-ant-test-0000");
    qunsetenv("ANTHROPIC_AUTH_TOKEN");
    // git commits in test projects
    qputenv("GIT_AUTHOR_NAME", "QODE Tests");
    qputenv("GIT_AUTHOR_EMAIL", "tests@example.invalid");
    qputenv("GIT_COMMITTER_NAME", "QODE Tests");
    qputenv("GIT_COMMITTER_EMAIL", "tests@example.invalid");
}

QString realHome()
{
    return g_realHome;
}

QString scratchHome()
{
    return g_home ? g_home->path() : QString();
}

QString makeProject(const QMap<QString, QString> &files, bool git)
{
    g_projects.push_back(std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/qode-proj-XXXXXX")));
    const QString root = QFileInfo(g_projects.back()->path()).canonicalFilePath();
    for (auto it = files.begin(); it != files.end(); ++it)
        writeFile(root + QLatin1Char('/') + it.key(), it.value());
    if (git) {
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(root);
            p.start(QStringLiteral("git"), args);
            p.waitForFinished(20000);
        };
        run({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        run({QStringLiteral("add"), QStringLiteral("-A")});
        run({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("start")});
    }
    return root;
}

QString readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("<missing>");
    return QString::fromUtf8(f.readAll());
}

void writeFile(const QString &path, const QString &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(content.toUtf8());
}

MainWindow *openWindow(const QString &root)
{
    SettingsManager::instance().setAiModel(QStringLiteral("claude-sonnet-5-5"));
    auto *w = new MainWindow;
    w->resize(1400, 900);
    w->show();
    // Active like a window the user works in: focus, hasFocus() and the completion popup depend on it.
    w->activateWindow();
    if (!QTest::qWaitForWindowActive(w, 2000))
        qWarning("test window did not become active");
    w->openInitialPaths({root}, false);
    settle(200);
    // View > QODE Chat
    if (!QodeTest::chat(w) || !QodeTest::chat(w)->isVisible())
        for (QAction *a : w->findChildren<QAction *>())
            if (a->text().remove(QLatin1Char('&')) == QLatin1String("QODE Chat") && !a->isChecked()) {
                a->trigger();
                break;
            }
    waitFor([w] { return QodeTest::chat(w) != nullptr; }, 5000);
    // A git project: the chat's input opens once the repository check is back.
    if (QFileInfo::exists(root + QStringLiteral("/.git")))
        waitFor([w] { return QodeTest::ready(QodeTest::chat(w)); }, 10000);
    settle(200);
    return w;
}

void closeWindow(MainWindow *window)
{
    if (!window)
        return;
    // Unsaved tabs: Don't Save (only boxes of this window, and only while it exists).
    for (int i = 0; i < 20; ++i)
        QTimer::singleShot(100 * (i + 1), window, [window] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box || !box->parentWidget() || box->parentWidget()->window() != window)
                return;
            for (QAbstractButton *b : box->buttons())
                if (b->text().contains(QStringLiteral("Don't")) || b->text().contains(QStringLiteral("Discard"))) {
                    b->click();
                    return;
                }
        });
    window->close();
    window->deleteLater();
    settle(300);
}

EditorManager *editors(MainWindow *window)
{
    return window->findChild<EditorManager *>();
}

bool waitFor(const std::function<bool()> &condition, int timeoutMs)
{
    return QTest::qWaitFor(condition, timeoutMs);
}

void settle(int ms)
{
    QTest::qWait(ms);
}

void answerNextDialog(const QString &button, int timeoutMs)
{
    auto *timer = new QTimer;
    auto *elapsed = new int(0);
    QObject::connect(timer, &QTimer::timeout, [timer, elapsed, button, timeoutMs] {
        *elapsed += 50;
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            for (QAbstractButton *b : box->buttons())
                if (b->text().remove(QLatin1Char('&')) == button) {
                    timer->stop();
                    timer->deleteLater();
                    delete elapsed;
                    b->click();
                    return;
                }
        }
        if (*elapsed > timeoutMs) {
            timer->stop();
            timer->deleteLater();
            delete elapsed;
        }
    });
    timer->start(50);
}

} // namespace TestSupport

// --- QodeTest ---------------------------------------------------------------------------------------------------------

using agent::AgentPanel;

AgentPanel *QodeTest::chat(MainWindow *window)
{
    return window ? window->findChild<AgentPanel *>() : nullptr;
}

void QodeTest::send(AgentPanel *chat, const QString &text)
{
    chat->m_input->setPlainText(text);
    chat->send();
}

bool QodeTest::busy(AgentPanel *chat)
{
    return chat->m_busy;
}

bool QodeTest::waitIdle(AgentPanel *chat, int timeoutMs)
{
    TestSupport::settle(30);
    return TestSupport::waitFor([chat] { return !chat->m_busy; }, timeoutMs);
}

int QodeTest::queued(AgentPanel *chat)
{
    return int(chat->m_queue.size());
}

QString QodeTest::mode(AgentPanel *chat)
{
    return chat->m_session.mode;
}

void QodeTest::setMode(AgentPanel *chat, const QString &mode)
{
    chat->setMode(mode == QLatin1String("act") ? QString() : mode);
}

bool QodeTest::approvalShown(AgentPanel *chat)
{
    return chat->m_approval != nullptr;
}

void QodeTest::answerApproval(AgentPanel *chat, bool allow)
{
    chat->endApproval(allow ? AgentPanel::Approval::Once : AgentPanel::Approval::Deny);
}

QStringList QodeTest::journalPaths(AgentPanel *chat, int turn)
{
    QStringList out;
    for (const auto &e : chat->m_journal.entries(turn))
        out << e.path;
    return out;
}

int QodeTest::lastTurn(AgentPanel *chat)
{
    return chat->m_journal.lastTurn();
}

QString QodeTest::undo(AgentPanel *chat)
{
    TestSupport::answerNextDialog(QStringLiteral("Undo"));
    chat->undoFromUi(agent::Journal::Last, QStringLiteral("the last changes"));
    return chat->m_session.messages.isEmpty() ? QString() : chat->m_session.messages.last().text;
}

QString QodeTest::redo(AgentPanel *chat)
{
    chat->redoFromUi();
    return chat->m_session.messages.isEmpty() ? QString() : chat->m_session.messages.last().text;
}

QStringList QodeTest::messageRoles(AgentPanel *chat)
{
    QStringList out;
    for (const auto &m : chat->m_session.messages)
        out << m.role;
    return out;
}

QString QodeTest::lastReply(AgentPanel *chat)
{
    for (int i = chat->m_session.messages.size() - 1; i >= 0; --i)
        if (chat->m_session.messages.at(i).role == QLatin1String("assistant"))
            return chat->m_session.messages.at(i).answer();
    return QString();
}

int QodeTest::userIndex(AgentPanel *chat, int n)
{
    int seen = 0;
    for (int i = 0; i < chat->m_session.messages.size(); ++i)
        if (chat->m_session.messages.at(i).role == QLatin1String("user") && seen++ == n)
            return i;
    return -1;
}

void QodeTest::editMessage(AgentPanel *chat, int userMessage, const QString &newText)
{
    const int index = userIndex(chat, userMessage);
    chat->beginEdit(index);
    chat->m_input->setPlainText(newText);
    chat->send();
}

void QodeTest::restoreBefore(AgentPanel *chat, int userMessage)
{
    TestSupport::answerNextDialog(QStringLiteral("Restore"));
    chat->restoreTo(userIndex(chat, userMessage));
}

bool QodeTest::ready(AgentPanel *chat)
{
    return chat && chat->m_input->isEnabled();
}

QString QodeTest::inputText(AgentPanel *chat)
{
    return chat->m_input->toPlainText();
}

QString QodeTest::describe(AgentPanel *chat)
{
    return QStringLiteral("root=%1 keyOk=%2 busy=%3 inputEnabled=%4 model=%5 messages=%6 queue=%7")
        .arg(chat->m_root)
        .arg(chat->m_keyOk)
        .arg(chat->m_busy)
        .arg(chat->m_input->isEnabled())
        .arg(chat->m_modelName)
        .arg(chat->m_session.messages.size())
        .arg(chat->m_queue.size());
}

void QodeTest::rejectFile(AgentPanel *chat, int turn, const QString &path, const QString &ifAsked)
{
    if (!ifAsked.isEmpty())
        TestSupport::answerNextDialog(ifAsked);
    chat->rejectFile(turn, path);
}

QStringList QodeTest::rejectedNote(AgentPanel *chat)
{
    return chat->m_rejected;
}

QString QodeTest::restoredNote(AgentPanel *chat)
{
    return chat->m_restored;
}

QString QodeTest::lastNote(AgentPanel *chat)
{
    for (int i = chat->m_session.messages.size() - 1; i >= 0; --i)
        if (chat->m_session.messages.at(i).role == QLatin1String("note"))
            return chat->m_session.messages.at(i).text;
    return QString();
}

void QodeTest::stop(AgentPanel *chat)
{
    chat->stop();
}

QTimer *QodeTest::answerApprovalWhenAsked(AgentPanel *chat, bool allow, int *asked)
{
    // From a timer: the card waits in its own event loop, above whatever the test is waiting in. The timer ends with the
    // first card, or when the run it saw ends without one (it must never write to `asked` after the test returned).
    auto *timer = new QTimer(chat);
    auto sawBusy = std::make_shared<bool>(false);
    QObject::connect(timer, &QTimer::timeout, chat, [chat, timer, allow, asked, sawBusy] {
        if (!chat->m_approval) {
            if (chat->m_busy)
                *sawBusy = true;
            else if (*sawBusy) {
                timer->stop();
                timer->deleteLater();
            }
            return;
        }
        timer->stop();
        timer->deleteLater();
        if (asked)
            ++*asked;
        chat->endApproval(allow ? AgentPanel::Approval::Once : AgentPanel::Approval::Deny);
    });
    timer->start(30);
    return timer;
}

void QodeTest::stopWhenAsked(AgentPanel *chat)
{
    auto *timer = new QTimer(chat);
    QObject::connect(timer, &QTimer::timeout, chat, [chat, timer] {
        if (!chat->m_approval)
            return;
        timer->stop();
        timer->deleteLater();
        chat->stop();
    });
    timer->start(30);
}

mcp::Manager *QodeTest::mcp(AgentPanel *chat)
{
    return chat->m_mcp;
}

QTimer *QodeTest::grantForChatWhenAsked(AgentPanel *chat, int *asked)
{
    auto *timer = new QTimer(chat);
    auto sawBusy = std::make_shared<bool>(false);
    QObject::connect(timer, &QTimer::timeout, chat, [chat, timer, asked, sawBusy] {
        if (!chat->m_approval) {
            if (chat->m_busy)
                *sawBusy = true;
            else if (*sawBusy) {
                timer->stop();
                timer->deleteLater();
            }
            return;
        }
        timer->stop();
        timer->deleteLater();
        if (asked)
            ++*asked;
        chat->endApproval(AgentPanel::Approval::Always);
    });
    timer->start(30);
    return timer;
}

QStringList QodeTest::chatGrants(AgentPanel *chat)
{
    return chat->m_commandAllow + QStringList(chat->m_alwaysAllow.cbegin(), chat->m_alwaysAllow.cend());
}

void QodeTest::applyLastPlan(AgentPanel *chat)
{
    for (int i = chat->m_session.messages.size() - 1; i >= 0; --i)
        if (chat->m_session.messages.at(i).role == QLatin1String("assistant")) {
            const agent::Message plan = chat->m_session.messages.at(i);
            chat->applyPlan(plan);
            return;
        }
}

QVector<bool> QodeTest::liveOrLastPlan(AgentPanel *chat)
{
    QVector<bool> out;
    const QVector<agent::Message::PlanStep> *steps = nullptr;
    if (chat->m_busy)
        steps = &chat->m_live.plan;
    else
        for (int i = chat->m_session.messages.size() - 1; i >= 0 && !steps; --i)
            if (chat->m_session.messages.at(i).role == QLatin1String("assistant"))
                steps = &chat->m_session.messages.at(i).plan;
    if (steps)
        for (const auto &st : *steps)
            out << st.done;
    return out;
}

QString QodeTest::sessionId(AgentPanel *chat)
{
    return chat->m_viewing ? chat->m_viewSession.id : chat->m_session.id;
}

void QodeTest::newChat(AgentPanel *chat)
{
    chat->startNewChat();
}

void QodeTest::loadChat(AgentPanel *chat, const QString &id)
{
    chat->loadSession(id);
}

bool QodeTest::viewing(AgentPanel *chat)
{
    return chat->m_viewing;
}

bool QodeTest::finishedElsewhere(AgentPanel *chat)
{
    return chat->m_bgDone && !chat->m_bgId.isEmpty();
}

void QodeTest::openFinishedChat(AgentPanel *chat)
{
    chat->openFinishedChat();
}

QString QodeTest::rulesFile(AgentPanel *chat)
{
    return chat->rulesFile();
}

QHash<qint64, QPair<qreal, qreal>> QodeTest::selectionSpans(SmoothTextEdit *ed)
{
    QHash<qint64, QPair<qreal, qreal>> out;
    for (auto it = ed->m_selSpans.cbegin(); it != ed->m_selSpans.cend(); ++it)
        out.insert(it.key(), {it->x1, it->x2});
    return out;
}

bool QodeTest::selectionMoving(SmoothTextEdit *ed)
{
    return ed->m_selTimer->isActive();
}

qreal QodeTest::selectionFade(SmoothTextEdit *ed)
{
    return ed->m_fadeAlpha;
}

qint64 QodeTest::selectionKey(int blockNumber, int line)
{
    return SmoothTextEdit::lineKey(blockNumber, line);
}
