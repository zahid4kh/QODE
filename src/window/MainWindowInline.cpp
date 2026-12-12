// MainWindow's inline edit box: Ctrl+K, "/?" typed in the text, and "Ask about this to make a change" at the top of the
// editor's context menu while text is selected. The box itself is ai/InlineEdit.
#include "MainWindow.h"

#include "ai/AiEnv.h"
#include "ai/AiHub.h"
#include "ai/InlineEdit.h"
#include "lsp/LspManager.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "project/ProjectManager.h"
#include "settings/Icons.h"

#include <QAction>
#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPointer>
#include <QStatusBar>
#include <QTextBlock>

void MainWindow::createInlineActions()
{
    m_inlineEditAct = new QAction(tr("Inline Edit…"), this);
    m_inlineEditAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    m_inlineEditAct->setToolTip(tr("Ask QODE to change the selected lines (or the caret line), right in the editor"));
    Icons::bind(m_inlineEditAct, QStringLiteral(":/new-icons/sparkles.svg"));
    connect(m_inlineEditAct, &QAction::triggered, this, [this] { openInlineEdit(m_editors->currentDocument(), m_editors->currentEditor(), -1); });

    // The context menu shows Ctrl+K through the tab column; two actions with one shortcut would be ambiguous.
    m_askChangeAct = new QAction(tr("Ask about this to make a change") + QStringLiteral("\tCtrl+K"), this);
    Icons::bind(m_askChangeAct, QStringLiteral(":/new-icons/sparkles.svg"));
    connect(m_askChangeAct, &QAction::triggered, this, [this] { openInlineEdit(m_editors->currentDocument(), m_editors->currentEditor(), -1); });
}

void MainWindow::wireInline(Document *doc, CodeEditor *ed)
{
    ed->setSelectionContextActions({m_askChangeAct});
    QPointer<CodeEditor> guard(ed);
    QPointer<Document> docGuard(doc);
    connect(ed, &CodeEditor::inlineAskRequested, this, [this, guard, docGuard](int position) {
        if (guard && docGuard)
            openInlineEdit(docGuard, guard, position);
    });
}

void MainWindow::openInlineEdit(Document *doc, CodeEditor *ed, int triggerPosition)
{
    if (!ed || !doc) {
        statusBar()->showMessage(tr("Open a file to edit it inline"), 4000);
        return;
    }
    QTextCursor c = ed->textCursor();
    int first = c.blockNumber(), last = first;
    if (c.hasSelection()) {
        QTextDocument *td = ed->document();
        const QTextBlock a = td->findBlock(c.selectionStart());
        const QTextBlock b = td->findBlock(c.selectionEnd());
        first = a.blockNumber();
        last = b.blockNumber();
        if (last > first && c.selectionEnd() == b.position()) // a selection of whole lines ends at the next line's start
            --last;
    }
    const QString root = m_projects->hasProject() ? m_projects->root() : QFileInfo(doc->filePath()).absolutePath();
    bool created = false;
    InlineEdit *box = InlineEdit::open(ed, doc, root, first, last, triggerPosition, &created);
    if (box && created) {
        connect(box, &InlineEdit::statusMessage, this, [this](const QString &text) { statusBar()->showMessage(text, 5000); });
        QPointer<Document> docGuard(doc);
        box->setContextProvider([this, docGuard](const QString &instruction, const QString &marked, int first, int last) {
            return docGuard && !docGuard->filePath().isEmpty() ? inlineContext(docGuard->filePath(), instruction, marked, first, last) : QString();
        });
    }
}

QString MainWindow::inlineContext(const QString &path, const QString &instruction, const QString &marked, int firstLine, int lastLine)
{
    if (AiEnv::isSensitive(path))
        return {};
    QElapsedTimer timer;
    timer.start();
    QString out;

    // What the language servers report in and near the marked lines first, then the file's other errors.
    constexpr int kNear = 3, kMaxDiagnostics = 10;
    QStringList near, elsewhere;
    for (const LspDiagnostic &d : m_lsp->diagnostics(path)) {
        const int from = d.startLine + 1, to = qMax(d.endLine, d.startLine) + 1;
        const bool isNear = to >= firstLine - kNear && from <= lastLine + kNear;
        if (!isNear && d.severity != LspDiagnostic::Error)
            continue;
        const char *kind = d.severity == LspDiagnostic::Error ? "error" : d.severity == LspDiagnostic::Warning ? "warning" : "note";
        const QString line = QStringLiteral("line %1 (%2): %3%4")
                                 .arg(from)
                                 .arg(QLatin1String(kind), d.message.simplified(), d.source.isEmpty() ? QString() : QStringLiteral(" [%1]").arg(d.source));
        (isNear ? near : elsewhere) << line;
    }
    const QStringList diagnostics = (near + elsewhere).mid(0, kMaxDiagnostics);
    if (!diagnostics.isEmpty())
        out += QStringLiteral("<diagnostics>\n%1\n</diagnostics>").arg(diagnostics.join(QLatin1Char('\n')));

    // Code from other files that the request may need (a helper, a type): the index's keyword ranking, local and quick.
    if (m_ai && m_projects->hasProject()) {
        const QString related = m_ai->relatedCode(instruction + QLatin1Char('\n') + marked.left(2000), path, 3, 4000);
        if (!related.isEmpty())
            out += (out.isEmpty() ? QString() : QStringLiteral("\n\n")) + QStringLiteral("<related>\n%1</related>").arg(related);
    }
    if (timer.elapsed() > 300)
        qInfo().noquote() << QStringLiteral("inline edit: gathering context took %1 ms").arg(timer.elapsed());
    return out;
}
