// Android resources as things to look at and change: the writer every resource editor goes through (values files edited
// in place, the open document's undo kept).
#include "MainWindow.h"

#include "android/AndroidResources.h"
#include "android/ResourceXml.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "history/LocalHistory.h"
#include "project/ProjectManager.h"

#include <QDir>
#include <QFileInfo>
#include <QTextCursor>
#include <QTextDocument>

QString MainWindow::resourceText(const QString &path) const
{
    if (Document *doc = m_editors->documentForPath(path))
        return doc->text();
    QString text;
    FileManager::readText(path, &text);
    return text;
}

bool MainWindow::applyResourceEdits(const QString &path, const QList<ResourceXml::Edit> &edits, QString *error)
{
    if (edits.isEmpty())
        return true;
    QList<ResourceXml::Edit> sorted = edits;
    std::sort(sorted.begin(), sorted.end(), [](const ResourceXml::Edit &a, const ResourceXml::Edit &b) { return a.start > b.start; });
    if (Document *doc = m_editors->documentForPath(path)) {
        // Through the editor: one undo step. A file without unsaved changes is saved, so Gradle and live reload see it.
        const bool wasClean = !doc->isModified();
        QTextDocument *text = doc->textDocument();
        QTextCursor c(text);
        c.beginEditBlock();
        for (const ResourceXml::Edit &e : std::as_const(sorted)) {
            c.setPosition(qMin(e.start, text->characterCount() - 1));
            c.setPosition(qMin(e.start + e.length, text->characterCount() - 1), QTextCursor::KeepAnchor);
            c.insertText(e.text);
        }
        c.endEditBlock();
        if (wasClean) {
            const LocalHistory::Reason reason(LocalHistory::Kind::QodeEdit);
            m_editors->saveQuietly(doc);
        }
    } else {
        QString before;
        const bool exists = QFileInfo::exists(path);
        if (exists && !FileManager::readText(path, &before)) {
            if (error)
                *error = tr("%1 cannot be read").arg(QDir::toNativeSeparators(path));
            return false;
        }
        if (!exists && !QDir().mkpath(QFileInfo(path).absolutePath())) {
            if (error)
                *error = tr("The folder of %1 cannot be created").arg(QDir::toNativeSeparators(path));
            return false;
        }
        const QString after = ResourceXml::apply(before, sorted);
        if (exists)
            LocalHistory::recordDisk(path, LocalHistory::Kind::QodeEdit);
        if (!FileManager::writeText(path, after, error))
            return false;
        LocalHistory::record(path, FileManager::textBytes(path, after), LocalHistory::Kind::QodeEdit);
    }
    AndroidResources::invalidate(m_projects->root());
    return true;
}
