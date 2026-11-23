// Android resources as things to look at and change: the writer every resource editor goes through (values files edited
// in place, the open document's undo kept) and the Resources section of the left panel.
#include "MainWindow.h"

#include "SideSections.h"
#include "android/AndroidProject.h"
#include "android/AndroidResources.h"
#include "android/NewResourceDialog.h"
#include "android/ResourceBrowser.h"
#include "android/ResourceXml.h"
#include "explorer/ProjectExplorer.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "history/LocalHistory.h"
#include "project/ProjectManager.h"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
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

// ---- The Resources section ----

QString MainWindow::androidResDir(const QString &moduleDir) const
{
    QString dir = moduleDir;
    if (dir.isEmpty()) {
        const AndroidProject p = AndroidProject::detect(m_projects->root());
        if (const AndroidProject::Module *m = p.mainModule())
            dir = m->dir;
    }
    return dir.isEmpty() ? QString() : dir + QStringLiteral("/src/main/res");
}

void MainWindow::setupResourceBrowser()
{
    m_resBrowser = new ResourceBrowser(m_side);
    m_resSection = m_side->addSection(tr("Resources"), m_resBrowser);
    m_side->setSectionVisible(m_resSection, false);
    connect(m_resBrowser, &ResourceBrowser::openRequested, this, &MainWindow::openResourceDeclaration);
    connect(m_resBrowser, &ResourceBrowser::addRequested, this, [this](const QString &kind, const QString &module) { addAndroidResource(kind, module); });
    connect(m_resBrowser, &ResourceBrowser::deleteRequested, this, &MainWindow::deleteAndroidResources);
    connect(m_resBrowser, &ResourceBrowser::revealRequested, this, [this](const QString &file) {
        m_explorerAct->setChecked(true);
        m_side->setExpanded(0, true);
        m_explorer->revealPaths({file});
    });
}

void MainWindow::updateResourceBrowser(const QString &root)
{
    if (!m_resBrowser)
        return;
    const bool android = !root.isEmpty() && AndroidProject::detect(root).isValid();
    m_side->setSectionVisible(m_resSection, android);
    if (!android) {
        m_resBrowser->clear();
        return;
    }
    m_resBrowser->setSource([this, root] {
        ResourceBrowser::Data d;
        const AndroidProject p = AndroidProject::detect(root);
        d.items = AndroidResources::all(p);
        for (const AndroidProject::Module &m : p.modules())
            d.modules.append({m.path.mid(1), m.dir});
        return d;
    });
}

void MainWindow::openResourceDeclaration(const QString &file, int line, const QString &name)
{
    int col = 1;
    if (line > 1) { // on the name="…" of the declaration
        const QString lineText = resourceText(file).section(QLatin1Char('\n'), line - 1, line - 1);
        const int at = int(lineText.indexOf(QLatin1Char('"') + name + QLatin1Char('"')));
        const int id = int(lineText.indexOf(QStringLiteral("@+id/") + name));
        col = (at >= 0 ? at + 1 : id >= 0 ? id + 5 : 0) + 1;
    }
    m_editors->openFileAt(file, line, col);
}

bool MainWindow::addAndroidResource(const QString &kind, const QString &moduleDir, const QString &name, const QString &value, QString *added)
{
    const QString resDir = androidResDir(moduleDir);
    if (resDir.isEmpty())
        return false;
    const QList<AndroidResources::Item> items = AndroidResources::all(AndroidProject::detect(m_projects->root()));
    NewResourceDialog dlg(kind, resDir, items, this);
    dlg.setName(name);
    dlg.setValue(value);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    const QString file = dlg.file();
    const QString text = resourceText(file);
    QList<ResourceXml::Edit> edits;
    if (!QFileInfo::exists(file) && !m_editors->documentForPath(file))
        edits = {{0, 0, ResourceXml::newFile({dlg.element()})}};
    else
        edits = ResourceXml::add(text, ResourceXml::parse(text), ResourceXml::tagOf(kind), dlg.element());
    QString error;
    if (edits.isEmpty() || !applyResourceEdits(file, edits, &error)) {
        QMessageBox::warning(this, tr("Add Resource"), error.isEmpty() ? tr("%1 could not be changed.").arg(QDir::toNativeSeparators(file)) : error);
        return false;
    }
    if (added)
        *added = dlg.name();
    if (m_resBrowser)
        m_resBrowser->refresh();
    statusBar()->showMessage(tr("Added R.%1.%2 to %3").arg(kind, AndroidResources::field(dlg.name()), QFileInfo(file).dir().dirName() + QLatin1Char('/') + QFileInfo(file).fileName()), 5000);
    return true;
}

void MainWindow::deleteAndroidResources(const QList<AndroidResources::Item> &decls)
{
    if (decls.isEmpty())
        return;
    const AndroidResources::Item &first = decls.first();
    QStringList places;
    for (const AndroidResources::Item &i : decls)
        places << QStringLiteral("%1/%2").arg(i.folder, QFileInfo(i.file).fileName());
    const bool values = first.folder.startsWith(QLatin1String("values"));
    QString question = values ? tr("Delete R.%1.%2 from %3?").arg(first.type, AndroidResources::field(first.name), places.join(QStringLiteral(", ")))
                              : decls.size() > 1 ? tr("Delete the files %1?").arg(places.join(QStringLiteral(", ")))
                                                 : tr("Delete the file %1?").arg(places.join(QStringLiteral(", ")));
    if (QMessageBox::question(this, tr("Delete Resource"), question + QStringLiteral("\n\n") + tr("Local history keeps a copy of each changed file."),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    QStringList failed;
    if (values) {
        QSet<QString> done;
        for (const AndroidResources::Item &i : decls) {
            if (done.contains(i.file))
                continue;
            done.insert(i.file);
            const QString text = resourceText(i.file);
            const ResourceXml::File f = ResourceXml::parse(text);
            QList<ResourceXml::Edit> edits;
            for (const ResourceXml::Entry &e : f.entries)
                if (e.type == i.type && AndroidResources::field(e.name) == AndroidResources::field(i.name))
                    edits += ResourceXml::remove(text, e);
            QString error;
            if (edits.isEmpty() || !applyResourceEdits(i.file, edits, &error))
                failed << QFileInfo(i.file).fileName();
        }
    } else {
        for (const AndroidResources::Item &i : decls) {
            m_editors->closeDocumentsUnder(i.file);
            QString error;
            if (!FileManager::removePath(i.file, &error))
                failed << error;
        }
        AndroidResources::invalidate(m_projects->root());
    }
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Delete Resource"), tr("Not deleted: %1").arg(failed.join(QStringLiteral(", "))));
    if (m_resBrowser)
        m_resBrowser->refresh();
}
