#include "GhostText.h"

#include "ai/AiEnv.h"
#include "ai/InlineClient.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTextBlock>
#include <QTimer>

namespace {
constexpr int kLinesBefore = 60;
constexpr int kLinesAfter = 20;
constexpr int kMaxLines = 8;          // of a suggestion
constexpr int kMaxTokens = 160;
constexpr int kFirstTextMs = 5000;    // no text by then: give up (typing drops an answer earlier anyway)
constexpr int kTotalMs = 10000;

const char kSystem[] =
    "You complete code in a code editor. The user's file is shown with <CURSOR> where the caret is. Reply with only the text "
    "to insert at <CURSOR>: the rest of the current line and, when the code clearly goes on, up to 6 more lines, indented like "
    "the code around them. Never repeat text that is already before or after <CURSOR>. No explanations, no Markdown fences. "
    "When nothing obvious should be inserted, reply with an empty answer.";
} // namespace

GhostText::GhostText(QObject *parent)
    : QObject(parent)
    , m_client(new InlineClient(this))
    , m_deadline(new QTimer(this))
{
    m_deadline->setSingleShot(true);
    connect(m_deadline, &QTimer::timeout, this, &GhostText::cancel);
    connect(m_client, &InlineClient::textDelta, this, [this](const QString &delta) {
        if (!m_editor)
            return;
        if (!m_firstText) {
            m_firstText = true;
            m_lastMs = int(m_clock.elapsed());
            m_deadline->start(qMax(500, kTotalMs - m_lastMs));
        }
        m_answer += delta;
        const QString text = clean(m_answer, m_prefix, m_rest);
        if (!text.isEmpty())
            m_editor->setGhostText(m_id, text);
    });
    connect(m_client, &InlineClient::finished, this, [this](bool ok, const QString &error, const QString &) {
        m_deadline->stop();
        // An empty answer ("nothing to suggest") and our own cancel are not errors.
        if (!ok && error != tr("Stopped.") && !error.contains(QLatin1String("empty"), Qt::CaseInsensitive))
            m_error = error.section(QLatin1Char('\n'), 0, 0).left(160);
        else if (ok)
            m_error.clear();
        emit statusChanged();
    });
}

void GhostText::attach(CodeEditor *editor, Document *doc)
{
    QPointer<Document> docGuard(doc);
    connect(editor, &CodeEditor::ghostTextWanted, this, [this, editor, docGuard](int id, int position) {
        if (docGuard)
            request(editor, docGuard, id, position);
    });
    connect(editor, &CodeEditor::ghostTextCancelled, this, [this, editor] {
        if (m_editor == editor)
            cancel();
    });
}

QString GhostText::pickModel(QString *key) const
{
    const QString root = m_root ? m_root() : QString();
    const AiEnv::Provider preferred = AiEnv::providerForModel(SettingsManager::instance().inlineModel());
    const AiEnv::Provider other = preferred == AiEnv::Provider::Claude ? AiEnv::Provider::Gemini : AiEnv::Provider::Claude;
    for (const AiEnv::Provider p : {preferred, other}) {
        const QString k = AiEnv::apiKey(p, root);
        if (k.isEmpty())
            continue;
        if (key)
            *key = k;
        return p == AiEnv::Provider::Claude ? QStringLiteral("claude-haiku-5-5") : QStringLiteral("gemini-3.5-flash-lite");
    }
    return {};
}

GhostText::Status GhostText::status() const
{
    Status s;
    s.on = SettingsManager::instance().ghostText();
    s.model = pickModel(nullptr);
    const qint64 hourAgo = QDateTime::currentMSecsSinceEpoch() - 3600 * 1000;
    for (qint64 t : m_sent)
        s.lastHour += t > hourAgo;
    if (s.lastHour >= kHourlyCap && !m_sent.isEmpty())
        s.capUntil = QDateTime::fromMSecsSinceEpoch(m_sent.at(m_sent.size() - kHourlyCap) + 3600 * 1000);
    s.lastMs = m_lastMs;
    s.error = m_error;
    return s;
}

void GhostText::request(CodeEditor *editor, Document *doc, int id, int position)
{
    cancel();
    if (!SettingsManager::instance().ghostText() || doc->filePath().isEmpty() || AiEnv::isSensitive(doc->filePath()))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    while (!m_sent.isEmpty() && m_sent.first() <= now - 3600 * 1000)
        m_sent.removeFirst();
    if (m_sent.size() >= kHourlyCap) {
        emit statusChanged();
        return;
    }
    QString key;
    const QString model = pickModel(&key);
    if (model.isEmpty())
        return;

    QTextDocument *td = editor->document();
    const QTextBlock caretBlock = td->findBlock(position);
    const int col = position - caretBlock.position();
    m_prefix = caretBlock.text().left(col);
    m_rest = caretBlock.text().mid(col);
    QStringList before, after;
    for (QTextBlock b = caretBlock.previous(); b.isValid() && before.size() < kLinesBefore; b = b.previous())
        before.prepend(b.text());
    for (QTextBlock b = caretBlock.next(); b.isValid() && after.size() < kLinesAfter; b = b.next())
        after.append(b.text());
    QString code = before.join(QLatin1Char('\n'));
    if (!before.isEmpty())
        code += QLatin1Char('\n');
    code += m_prefix + QStringLiteral("<CURSOR>") + m_rest;
    if (!after.isEmpty())
        code += QLatin1Char('\n') + after.join(QLatin1Char('\n'));

    const QString root = m_root ? m_root() : QString();
    const QString path = !root.isEmpty() && Platform::isUnder(doc->filePath(), root) ? QDir(root).relativeFilePath(doc->filePath())
                                                                                     : QFileInfo(doc->filePath()).fileName();
    const QString prompt = QStringLiteral("File: %1 (%2)\n\n%3").arg(path, doc->languageName(), code);

    m_editor = editor;
    m_id = id;
    m_answer.clear();
    m_firstText = false;
    m_sent.append(now);
    m_clock.start();
    m_deadline->start(kFirstTextMs);
    m_client->setFast(kMaxTokens);
    m_client->start(key, model, QString::fromLatin1(kSystem),
                    QJsonArray{QJsonObject{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text", prompt}}}}}});
    emit statusChanged();
}

void GhostText::cancel()
{
    m_deadline->stop();
    m_editor = nullptr;
    if (m_client->busy())
        m_client->cancel();
}

// The insertion from an answer: Markdown fences, a repeated line start or a repeated line end taken off, at most
// kMaxLines lines, no trailing blanks.
QString GhostText::clean(const QString &answer, const QString &linePrefix, const QString &lineRest)
{
    QString t = answer;
    t.remove(QStringLiteral("<CURSOR>"));
    if (t.startsWith(QLatin1String("```"))) {
        const int nl = t.indexOf(QLatin1Char('\n'));
        t = nl < 0 ? QString() : t.mid(nl + 1);
    }
    const int fence = t.indexOf(QLatin1String("```"));
    if (fence >= 0)
        t.truncate(fence);
    const QString trimmedPrefix = linePrefix.trimmed();
    if (trimmedPrefix.size() >= 3 && t.trimmed().startsWith(trimmedPrefix)) {
        // The model wrote the whole line again: keep what comes after the part already typed.
        const int at = t.indexOf(trimmedPrefix);
        t = t.mid(at + trimmedPrefix.size());
    }
    QStringList lines = t.split(QLatin1Char('\n'));
    if (lines.size() > kMaxLines)
        lines = lines.mid(0, kMaxLines);
    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    for (QString &l : lines)
        while (!l.isEmpty() && l.back().isSpace())
            l.chop(1);
    t = lines.join(QLatin1Char('\n'));
    Q_UNUSED(lineRest) // a first line that ends with it replaces it (CodeEditor::ghostReplacesRest)
    if (linePrefix.trimmed().isEmpty() && !lines.isEmpty() && lines.first().startsWith(linePrefix) && !linePrefix.isEmpty())
        t = t.mid(linePrefix.size()); // an empty indented line: the indentation is already there
    return t;
}
