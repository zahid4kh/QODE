// The QODE chat's special mentions: @problems, @git, @terminal, @selection, @preview, @logcat. They are offered in the
// @ popup next to the files and, when a message is sent, replaced by what the matching read-only tools answer now,
// frozen into the message (Message::sent), so the model does not need a tool call for them. See dev-docs/agent.md.
#include "AgentPanel.h"
#include "agent/AgentToolHelpers.h"
#include "editor/CodeEditor.h"
#include "editor/EditorManager.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>

namespace agent {

namespace {

constexpr int kBlockChars = 4000; // per mention

struct Special {
    const char *name, *hint, *group; // group: only offered when that tool group is on ("" = always)
};
const Special kSpecials[] = {
    {"problems", "errors and warnings QODE knows about", ""},
    {"git", "git status and the diff summary", ""},
    {"terminal", "the terminal's last lines", ""},
    {"selection", "the lines selected in the editor", ""},
    {"preview", "the web preview: page and console errors", "preview"},
    {"logcat", "the Android device log", "android"},
};
const QString kSep = QStringLiteral("  —  ");

// A tool's answer as text for the model: its output / text field when it has one, else the JSON.
QString answerText(const ToolResult &r)
{
    if (!r.ok)
        return QStringLiteral("(not available: %1)").arg(r.response.value("error").toString());
    for (const char *key : {"output", "text", "lines"}) {
        const QJsonValue v = r.response.value(QLatin1String(key));
        if (v.isString() && r.response.size() <= 3)
            return v.toString();
    }
    return QString::fromUtf8(QJsonDocument(r.response).toJson(QJsonDocument::Indented));
}

QString clip(QString text)
{
    text = text.trimmed();
    if (text.size() > kBlockChars)
        text = text.left(kBlockChars) + QStringLiteral("\n…(cut)");
    return text;
}

} // namespace

QStringList AgentPanel::specialMentions(const QString &query) const
{
    QStringList groups;
    if (m_ide)
        for (const QJsonValue &v : m_ide(QStringLiteral("tool_groups"), {}).value("groups").toArray())
            groups << v.toString();
    QStringList out;
    for (const Special &s : kSpecials) {
        const QString name = QLatin1String(s.name);
        if (qstrlen(s.group) && !groups.contains(QLatin1String(s.group)))
            continue;
        if (query.isEmpty() || name.startsWith(query, Qt::CaseInsensitive))
            out << name + kSep + tr(s.hint);
    }
    return out;
}

QString AgentPanel::mentionValue(const QString &item)
{
    const int at = item.indexOf(kSep);
    if (at <= 0)
        return item;
    const QString head = item.left(at);
    for (const Special &s : kSpecials)
        if (head == QLatin1String(s.name))
            return head;
    return item;
}

QString AgentPanel::expandMentions(const QString &prompt)
{
    static const QRegularExpression re(QStringLiteral("(?:^|\\s)@(problems|git|terminal|selection|preview|logcat)(?=$|[\\s.,;:!?)])"));
    QStringList seen;
    auto it = re.globalMatch(prompt);
    while (it.hasNext()) {
        const QString name = it.next().captured(1);
        if (!seen.contains(name))
            seen << name;
    }
    if (seen.isEmpty())
        return {};
    m_tools.resetCancel();
    auto run = [this](const char *tool, const QJsonObject &args = {}) { return answerText(m_tools.execute(QLatin1String(tool), args)); };
    QString out;
    for (const QString &name : std::as_const(seen)) {
        QString body;
        if (name == QLatin1String("problems")) {
            body = run("get_problems");
        } else if (name == QLatin1String("git")) {
            body = run("git_status") + QStringLiteral("\n\n") + run("git_diff");
        } else if (name == QLatin1String("terminal")) {
            body = run("terminal_output", QJsonObject{{"lines", 80}});
        } else if (name == QLatin1String("selection")) {
            CodeEditor *ed = m_editors ? m_editors->currentEditor() : nullptr;
            const QString path = focusedFile();
            const QTextCursor c = ed ? ed->textCursor() : QTextCursor();
            if (!ed || !c.hasSelection() || path.isEmpty()) {
                body = QStringLiteral("(nothing is selected in the editor)");
            } else if (AiEnv::isSensitive(path)) {
                body = QStringLiteral("(the selection is in a file that can hold secrets; not included)");
            } else {
                const QTextDocument *doc = ed->document();
                const int first = doc->findBlock(c.selectionStart()).blockNumber() + 1;
                const int last = doc->findBlock(c.selectionEnd()).blockNumber() + 1;
                QString text = c.selectedText();
                text.replace(QChar::ParagraphSeparator, QLatin1Char('\n')).replace(QChar::LineSeparator, QLatin1Char('\n'));
                body = QStringLiteral("%1, lines %2-%3:\n%4").arg(relative(path)).arg(first).arg(last).arg(text);
            }
        } else if (name == QLatin1String("preview")) {
            body = run("preview_status") + QStringLiteral("\n\n") + run("preview_console");
        } else if (name == QLatin1String("logcat")) {
            body = run("logcat", QJsonObject{{"lines", 60}});
        }
        out += QStringLiteral("[@%1, as the user sent this message]\n%2\n\n").arg(name, clip(maskSecrets(body)));
    }
    return out;
}

} // namespace agent
