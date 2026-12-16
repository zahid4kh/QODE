#pragma once

#include "ai/AiEdits.h"

#include <QString>
#include <QVector>

class EditorManager;

// The AI agent's view of the editor: reads files (open buffers first) and applies its edits. A file open in a tab is
// edited there as an ordinary, undoable, unsaved edit; any other file (and a new one) is written to disk without opening
// a tab, so a long task does not fill the editor.
class AiWorkspace
{
public:
    AiWorkspace(EditorManager *editors, const QString &root)
        : m_editors(editors)
        , m_root(root)
    {
    }

    // Text of a file for the model; false for missing, binary or very large files.
    bool readFile(const QString &absolute, QString *text) const;
    QVector<AiEdits::Outcome> apply(const QVector<AiEdits::Edit> &edits) const;

private:
    EditorManager *m_editors;
    QString m_root;
};
