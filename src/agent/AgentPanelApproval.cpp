// The QODE chat's approval card: a call that needs the user's say (a command, a deletion, a git change, a page action,
// an MCP tool) waits in a card at the end of the live turn instead of a modal dialog. See dev-docs/agent.md.
#include "AgentPanel.h"
#include "agent/CommandRules.h"
#include "agent/CommandRulesDialog.h"
#include "agent/AgentToolHelpers.h"
#include "ai/AiInput.h"
#include "app/DesktopNotify.h"
#include "settings/SettingsManager.h"

#include <QApplication>
#include <QEventLoop>
#include <QFontMetrics>
#include <QFrame>
#include <QJsonObject>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace agent {

namespace {

// Enter clicks the focused button (Allow once when none has focus; Deny with the note while the note is focused),
// Esc denies.
class ApprovalCard : public QFrame
{
public:
    std::function<void()> allowOnce, deny, denyWithNote;
    QLineEdit *note = nullptr;

protected:
    void keyPressEvent(QKeyEvent *e) override
    {
        if (e->key() == Qt::Key_Escape) {
            deny();
            return;
        }
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            QWidget *f = focusWidget();
            if (auto *b = qobject_cast<QPushButton *>(f))
                b->click();
            else if (f == note)
                denyWithNote();
            else
                allowOnce();
            return;
        }
        QFrame::keyPressEvent(e);
    }
};

QLabel *cardLabel(const QString &text, QWidget *parent, const char *name)
{
    auto *l = new QLabel(text, parent);
    l->setObjectName(QLatin1String(name));
    l->setWordWrap(true);
    l->setTextFormat(Qt::PlainText);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

QPushButton *cardButton(const QString &text, QWidget *parent, QHBoxLayout *row, bool primary = false)
{
    auto *b = new QPushButton(text, parent);
    b->setObjectName(primary ? QStringLiteral("ccPrimary") : QStringLiteral("agentFooterBtn"));
    b->setCursor(Qt::PointingHandCursor);
    row->addWidget(b);
    return b;
}

QString notifyKey(const QObject *panel)
{
    return QStringLiteral("qode-chat-%1-waiting").arg(quintptr(panel), 0, 16);
}

} // namespace

bool AgentPanel::approve(const QString &tool, const QString &title, const QString &detail, const QJsonObject &args, QString *note)
{
    // run_command: grants are command prefixes ("npm test"), never the whole tool (see agent/CommandRules).
    const bool command = tool == QLatin1String("run_command");
    CommandRules::Verdict rules;
    if (command) {
        const SettingsManager &s = SettingsManager::instance();
        const QStringList allow = m_commandAllow + (m_root.isEmpty() ? QStringList() : s.commandRules(true, true)) + s.commandRules(false, true);
        const QStringList ask = (m_root.isEmpty() ? QStringList() : s.commandRules(true, false)) + s.commandRules(false, false);
        const QString line = args.value(QStringLiteral("command")).toString();
        if (!commandDenied(line).isEmpty())
            return true; // run_command refuses it with the reason; asking first would only add a click
        rules = CommandRules::check(line, allow, ask);
        if (rules.allowed)
            return true;
    } else if (m_alwaysAllow.contains(tool)) {
        return true;
    }
    if (m_approval) // never two at once (the tools run one by one; this is only a guard)
        return false;
    // Clicking and typing in the web preview are one grant: a test of a form needs both, and asking per kind was a
    // second card for the same session. preview_eval (any JavaScript) keeps its own.
    const QStringList pageActions{QStringLiteral("preview_click"), QStringLiteral("preview_type")};
    const bool pageAction = pageActions.contains(tool);

    QEventLoop loop;
    Approval state;
    state.loop = &loop;
    m_approval = &state;

    auto *card = new ApprovalCard;
    card->setObjectName(QStringLiteral("aiNotice"));
    auto *body = new QVBoxLayout(card);
    body->setContentsMargins(12, 10, 12, 10);
    body->setSpacing(8);
    body->addWidget(cardLabel(tr("QODE wants to: %1").arg(title), card, "ccCardTitle"));
    QString shown = detail.trimmed();
    if (shown.size() > 1500)
        shown = shown.left(1500) + QStringLiteral("…");
    if (!shown.isEmpty() && shown != title)
        body->addWidget(cardLabel(shown, card, "ccCode"));
    card->note = new QLineEdit(card);
    card->note->setObjectName(QStringLiteral("aiCustomModel"));
    card->note->setPlaceholderText(tr("Or tell QODE what to do instead (Enter denies with this note)"));
    card->note->setClearButtonEnabled(true);
    body->addWidget(card->note);
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 2, 0, 0);
    row->setSpacing(6);
    body->addLayout(row);
    QPushButton *once = cardButton(tr("Allow once"), card, row, true);
    QPushButton *always = nullptr, *project = nullptr;
    if (!command) {
        always = cardButton(pageAction ? tr("Allow page clicks and typing for this chat") : tr("Allow for this chat"), card, row);
    } else if (!rules.offer.isEmpty()) {
        QString what = rules.offer.join(QStringLiteral(", "));
        what = QFontMetrics(font()).elidedText(what, Qt::ElideRight, 260);
        always = cardButton(tr("Allow “%1” for this chat").arg(what), card, row);
        always->setToolTip(tr("Commands that start with %1 run without asking for the rest of this chat. Every part of a command "
                              "line (between &&, |, ;) must be allowed.").arg(rules.offer.join(QStringLiteral(", "))));
        if (!m_root.isEmpty()) {
            project = cardButton(tr("Always in this project"), card, row);
            project->setToolTip(tr("Adds %1 to this project's Command Permissions (the model menu)").arg(rules.offer.join(QStringLiteral(", "))));
        }
    } else if (!rules.why.isEmpty()) {
        body->insertWidget(body->count() - 2, cardLabel(tr("No grant for later is offered: %1.").arg(rules.why), card, "aiHint"));
    }
    QPushButton *denyBtn = cardButton(tr("Deny"), card, row);
    row->addStretch(1);
    once->setToolTip(tr("Enter"));
    denyBtn->setToolTip(tr("Esc. With a note written above, QODE is told what to do instead."));

    card->allowOnce = [this] { endApproval(Approval::Once); };
    card->deny = [this, card] { endApproval(Approval::Deny, card->note->text()); };
    card->denyWithNote = [this, card] {
        if (!card->note->text().trimmed().isEmpty())
            endApproval(Approval::Deny, card->note->text());
    };
    connect(once, &QPushButton::clicked, card, [card] { card->allowOnce(); });
    if (always)
        connect(always, &QPushButton::clicked, card, [this] { endApproval(Approval::Always); });
    if (project)
        connect(project, &QPushButton::clicked, card, [this] { endApproval(Approval::AlwaysProject); });
    connect(denyBtn, &QPushButton::clicked, card, [card] { card->deny(); });
    // The label says what Deny will do.
    connect(card->note, &QLineEdit::textChanged, denyBtn,
            [denyBtn](const QString &t) { denyBtn->setText(t.trimmed().isEmpty() ? tr("Deny") : tr("Deny with note")); });

    state.card = card;
    if (m_viewing) { // another chat is shown: the card waits hidden until Back to It (rebuild adds it)
        card->setParent(m_list);
        card->hide();
        updateBgBanner();
    } else {
        m_listLayout->insertWidget(m_listLayout->count() - 1, card);
    }
    m_stick = true;
    QTimer::singleShot(0, this, [this] { m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum()); });
    // Focus goes to the card unless the user is writing the next message.
    if (!(m_input->hasFocus() && !m_input->toPlainText().trimmed().isEmpty()))
        once->setFocus();

    const QString status = m_status;
    m_status = tr("Waiting for your approval");
    updateContext();
    QApplication::alert(window());
    if (!window()->isActiveWindow() || !isVisible() || m_viewing)
        DesktopNotify::instance().notify(tr("QODE is waiting for you"), title, notifyKey(this));

    loop.exec();

    m_approval = nullptr;
    if (m_viewing)
        updateBgBanner();
    DesktopNotify::instance().close(notifyKey(this));
    if (state.card) {
        const bool hadFocus = state.card->isAncestorOf(QApplication::focusWidget());
        state.card->deleteLater(); // the tool's row in the turn shows what came of it (its result, or "denied")
        if (hadFocus)
            m_input->setFocus();
    }
    if (m_status == tr("Waiting for your approval"))
        m_status = status;
    updateContext();
    if (command && state.answer == Approval::Always) {
        for (const QString &p : std::as_const(rules.offer))
            if (!m_commandAllow.contains(p))
                m_commandAllow << p;
    } else if (command && state.answer == Approval::AlwaysProject) {
        QStringList list = SettingsManager::instance().commandRules(true, true);
        for (const QString &p : std::as_const(rules.offer))
            if (!list.contains(p))
                list << p;
        SettingsManager::instance().setCommandRules(true, true, list);
    } else if (state.answer == Approval::Always) {
        if (pageAction)
            for (const QString &t : pageActions)
                m_alwaysAllow.insert(t);
        else
            m_alwaysAllow.insert(tool);
    }
    if (note)
        *note = state.answer == Approval::Deny ? state.note.trimmed() : QString();
    return state.answer != Approval::Deny;
}

void AgentPanel::showCommandRules()
{
    CommandRulesDialog dialog(!m_root.isEmpty(), m_commandAllow, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    dialog.save();
    if (m_session.messages.isEmpty() && !m_busy)
        rebuild(); // the empty chat's hint counts them
}

void AgentPanel::endApproval(int answer, const QString &note)
{
    if (!m_approval || !m_approval->loop)
        return;
    m_approval->answer = answer;
    m_approval->note = note;
    m_approval->loop->quit();
    m_approval->loop = nullptr; // answered: a second click before the loop returns changes nothing
}

} // namespace agent
