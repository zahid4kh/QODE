#include "AiWorkspace.h"
#include "filesystem/FileManager.h"
#include "history/LocalHistory.h"

#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/TextEncoding.h"
#include "editor/EditorManager.h"
#include "lsp/LspTypes.h"

#include "AiEnv.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QTextBlock>
#include <QTextDocument>
#include <algorithm>
#include <memory>

namespace {
constexpr qint64 kMaxFileBytes = 1024 * 1024;
constexpr int kEndOfLine = 1 << 28; // column past the end: the editor clamps it
}

bool AiWorkspace::readFile(const QString &absolute, QString *text) const
{
    if (AiEnv::isSensitive(absolute))
        return false; // secrets are never sent to the model, not even from an open editor
    if (Document *doc = m_editors->documentForPath(absolute)) {
        *text = doc->text();
        return true;
    }
    QFile f(absolute);
    if (!QFileInfo(f).isFile() || f.size() > kMaxFileBytes || !f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray data = f.readAll();
    const bool utf16 = data.startsWith("\xFF\xFE") || data.startsWith("\xFE\xFF"); // its zero bytes are text
    if (!utf16 && data.left(8000).contains('\0'))
        return false;
    *text = TextEncoding::decode(data).text; // UTF-8, UTF-16, else Latin-1 / Windows-1252: as the editor reads it
    return true;
}

QVector<AiEdits::Outcome> AiWorkspace::apply(const QVector<AiEdits::Edit> &edits) const
{
    using AiEdits::Edit;
    QVector<AiEdits::Outcome> outcomes(edits.size());
    for (int i = 0; i < edits.size(); ++i)
        outcomes[i].edit = edits.at(i);

    auto fail = [&](int i, const QString &why) {
        outcomes[i].ok = false;
        outcomes[i].note = why;
    };

    // Indexes of the edits per file, in the order the model gave them.
    QMap<QString, QVector<int>> perFile;
    for (int i = 0; i < edits.size(); ++i) {
        QString abs;
        if (!AiEdits::resolveInside(m_root, edits.at(i).path, &abs)) {
            fail(i, QStringLiteral("the path is outside the project"));
            continue;
        }
        perFile[abs].append(i);
    }

    for (auto it = perFile.begin(); it != perFile.end(); ++it) {
        const QString abs = it.key();
        const QVector<int> idx = it.value();
        const bool exists = QFileInfo(abs).isFile();

        // --- a new file ---------------------------------------------------------------------------------------
        if (edits.at(idx.first()).op == Edit::Create) {
            if (exists) {
                for (int i : idx)
                    fail(i, QStringLiteral("the file already exists; use replace or insert"));
                continue;
            }
            QDir().mkpath(QFileInfo(abs).absolutePath());
            QString code = edits.at(idx.first()).code;
            if (!code.isEmpty() && !code.endsWith(QLatin1Char('\n')))
                code += QLatin1Char('\n');
            if (!FileManager::writeFile(abs, code.toUtf8(), nullptr)) {
                for (int i : idx)
                    fail(i, QStringLiteral("the file could not be written"));
                continue;
            }
            LocalHistory::record(abs, code.toUtf8(), LocalHistory::Kind::QodeEdit); // no tab: the chat's files stay closed
            outcomes[idx.first()].ok = true;
            outcomes[idx.first()].note = QStringLiteral("created (%1 lines)").arg(code.count(QLatin1Char('\n')));
            for (int k = 1; k < idx.size(); ++k)
                fail(idx.at(k), QStringLiteral("only one create per file is allowed"));
            continue;
        }

        // --- edits of an existing file --------------------------------------------------------------------------
        if (!exists) {
            for (int i : idx)
                fail(i, QStringLiteral("the file does not exist"));
            continue;
        }
        // A file open in a tab is edited there (unsaved, undoable with Ctrl+Z). Any other file is edited in a copy in
        // memory and saved at once, without opening a tab: a long task would otherwise fill the editor with tabs.
        Document *doc = m_editors->documentForPath(abs);
        CodeEditor *editor = doc ? m_editors->editorFor(doc) : nullptr;
        if (doc && (!editor || editor->isReadOnly())) {
            for (int i : idx)
                fail(i, QStringLiteral("the file is not editable"));
            continue;
        }
        std::unique_ptr<QTextDocument> diskCopy;
        bool crlf = false;
        if (!editor) {
            QString text;
            if (!FileManager::readText(abs, &text)) {
                for (int i : idx)
                    fail(i, QStringLiteral("the file could not be read"));
                continue;
            }
            const int crlfCount = int(text.count(QStringLiteral("\r\n")));
            crlf = crlfCount > 0 && crlfCount >= int(text.count(QLatin1Char('\n'))) - crlfCount; // as Document::load decides
            text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            diskCopy = std::make_unique<QTextDocument>();
            diskCopy->setPlainText(text);
        }

        QTextDocument *td = editor ? editor->document() : diskCopy.get();
        const int blocks = td->blockCount();
        const bool endsWithNewline = td->findBlockByNumber(blocks - 1).length() <= 1;
        const int lines = endsWithNewline ? blocks - 1 : blocks; // lines as the model counted them

        // Validate ranges, then reject overlaps (the earlier edit wins).
        QVector<int> accepted;
        for (int i : idx) {
            const Edit &e = edits.at(i);
            if (e.op == Edit::Create) {
                fail(i, QStringLiteral("create used for an existing file"));
            } else if (e.op == Edit::Replace && (e.startLine < 1 || e.endLine < e.startLine || e.endLine > lines)) {
                fail(i, QStringLiteral("line range %1-%2 is outside the file (%3 lines)").arg(e.startLine).arg(e.endLine).arg(lines));
            } else if (e.op == Edit::Insert && (e.startLine < 1 || e.startLine > lines + 1)) {
                fail(i, QStringLiteral("insert position %1 is outside the file (%2 lines)").arg(e.startLine).arg(lines));
            } else {
                accepted.append(i);
            }
        }
        QVector<int> usable;
        for (int i : accepted) {
            const Edit &e = edits.at(i);
            bool clash = false;
            for (int j : usable) {
                const Edit &o = edits.at(j);
                const int as = e.startLine, ae = e.op == Edit::Insert ? e.startLine - 1 : e.endLine;
                const int bs = o.startLine, be = o.op == Edit::Insert ? o.startLine - 1 : o.endLine;
                if (e.op == Edit::Insert && o.op == Edit::Insert)
                    continue; // inserts at one spot keep their order
                if (e.op == Edit::Insert) // inside (bs, be], not at its start
                    clash = clash || (as > bs && as <= be);
                else if (o.op == Edit::Insert)
                    clash = clash || (bs > as && bs <= ae);
                else
                    clash = clash || (as <= be && bs <= ae);
            }
            if (clash)
                fail(i, QStringLiteral("overlaps another edit of this file"));
            else
                usable.append(i);
        }
        if (usable.isEmpty())
            continue;

        QVector<LspTextEdit> list;
        for (int i : usable) {
            const Edit &e = edits.at(i);
            LspTextEdit t;
            QString code = e.code;
            if (e.op == Edit::Replace) {
                t.startLine = e.startLine - 1;
                t.startColumn = 0;
                if (e.endLine < blocks) {
                    t.endLine = e.endLine;
                    t.endColumn = 0;
                    t.text = code.isEmpty() ? QString() : (code.endsWith(QLatin1Char('\n')) ? code : code + QLatin1Char('\n'));
                } else { // runs to the very end of the document, which has no newline after it
                    t.endLine = blocks - 1;
                    t.endColumn = kEndOfLine;
                    if (code.endsWith(QLatin1Char('\n')))
                        code.chop(1);
                    t.text = code;
                    if (code.isEmpty() && e.startLine > 1) { // also drop the line break in front of the deleted tail
                        t.startLine = e.startLine - 2;
                        t.startColumn = kEndOfLine;
                    }
                }
            } else if (endsWithNewline || e.startLine <= lines) { // in front of an existing block
                t.startLine = t.endLine = e.startLine - 1;
                t.text = code.endsWith(QLatin1Char('\n')) ? code : code + QLatin1Char('\n');
            } else { // append behind a last line without newline
                t.startLine = t.endLine = blocks - 1;
                t.startColumn = t.endColumn = kEndOfLine;
                t.text = QLatin1Char('\n') + (code.endsWith(QLatin1Char('\n')) ? code.chopped(1) : code);
            }
            list.append(t);
        }

        QHash<int, QString> beforeText;
        for (int i : usable) {
            const Edit &e = edits.at(i);
            if (e.op != Edit::Replace)
                continue;
            QStringList old;
            for (int n = e.startLine - 1; n < e.endLine; ++n)
                old << td->findBlockByNumber(n).text();
            beforeText.insert(i, old.join(QLatin1Char('\n')));
        }

        if (editor && !editor->applyTextEdits(list)) {
            for (int i : usable)
                fail(i, QStringLiteral("the editor refused the edit"));
            continue;
        }
        if (!editor) {
            CodeEditor::applyTextEdits(td, list);
            QString text = td->toRawText(); // keeps non-breaking spaces, as Document::text does
            text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
            if (crlf)
                text.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
            const LocalHistory::Reason reason(LocalHistory::Kind::QodeEdit);
            const QByteArray bytes = FileManager::textBytes(abs, text); // keeps a BOM or UTF-16
            LocalHistory::recordWrite(abs, bytes);
            if (!FileManager::writeFile(abs, bytes, nullptr)) {
                for (int i : usable)
                    fail(i, QStringLiteral("the file could not be written"));
                continue;
            }
        }
        for (int i : usable) {
            const Edit &e = edits.at(i);
            outcomes[i].ok = true;
            const int added = e.code.isEmpty() ? 0 : e.code.count(QLatin1Char('\n')) + (e.code.endsWith(QLatin1Char('\n')) ? 0 : 1);
            if (e.op == Edit::Insert) {
                outcomes[i].note = QStringLiteral("inserted %1 line(s)").arg(added);
            } else {
                const int removed = e.endLine - e.startLine + 1;
                outcomes[i].note = added == 0 ? QStringLiteral("deleted %1 line(s)").arg(removed)
                                              : QStringLiteral("replaced %1 line(s) with %2").arg(removed).arg(added);
                outcomes[i].before = beforeText.value(i);
            }
        }
    }
    return outcomes;
}
