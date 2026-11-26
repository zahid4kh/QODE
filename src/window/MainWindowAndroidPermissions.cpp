// The permission helper: calls that need a permission the module's manifest lacks are flagged, and Alt+Enter adds the
// <uses-permission> lines and the run-time request (android/PermissionCheck; see dev-docs/android.md).

#include "MainWindow.h"
#include "android/AndroidProject.h"
#include "android/PermissionCheck.h"
#include "android/ResourceXml.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"

#include <QDateTime>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPointer>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextCursor>

namespace {

bool isTestSource(const QString &path)
{
    return path.contains(QLatin1String("/src/test/")) || path.contains(QLatin1String("/src/androidTest/"))
        || path.contains(QLatin1String("/src/testDebug/")) || path.contains(QLatin1String("/src/testRelease/"));
}

// Permissions the libraries add: the merged manifest of the module's last build (AGP writes it under
// build/intermediates/merged_manifest(s)/<variant>/…). Looked for at most every 10 s per module.
QSet<QString> mergedPermissions(const QString &moduleDir)
{
    struct Entry {
        QElapsedTimer scanned;
        QString file;
        QDateTime modified;
        QSet<QString> permissions;
    };
    static QHash<QString, Entry> cache;
    Entry &e = cache[moduleDir];
    if (!e.scanned.isValid() || e.scanned.elapsed() > 10000) {
        e.scanned.start();
        QString newest;
        QDateTime newestTime;
        for (const QString &sub : {QStringLiteral("merged_manifests"), QStringLiteral("merged_manifest")}) {
            QDirIterator it(moduleDir + QStringLiteral("/build/intermediates/") + sub, {QStringLiteral("AndroidManifest.xml")}, QDir::Files,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString f = it.next();
                const QDateTime t = QFileInfo(f).lastModified();
                if (newest.isEmpty() || t > newestTime) {
                    newest = f;
                    newestTime = t;
                }
            }
        }
        if (newest != e.file || newestTime != e.modified) {
            e.file = newest;
            e.modified = newestTime;
            e.permissions.clear();
            QFile f(newest);
            if (!newest.isEmpty() && f.open(QIODevice::ReadOnly))
                e.permissions = PermissionCheck::declared(QString::fromUtf8(f.readAll()));
        }
    }
    return e.permissions;
}

QString joined(const QStringList &permissions)
{
    return permissions.join(QStringLiteral(" and "));
}

} // namespace

void MainWindow::setupAndroidPermissions()
{
    // A saved manifest changes what is missing in every open source file; an opened or saved source file is checked
    // even before a language server answers.
    connect(m_editors, &EditorManager::documentSaved, this, [this](Document *doc) {
        const QString path = doc->filePath();
        if (path.endsWith(QLatin1String("AndroidManifest.xml"))) {
            for (Document *d : m_editors->documents())
                if (d->filePath().endsWith(QLatin1String(".kt")) || d->filePath().endsWith(QLatin1String(".java")))
                    applyDiagnostics(d->filePath());
        } else if (path.endsWith(QLatin1String(".kt")) || path.endsWith(QLatin1String(".java"))) {
            applyDiagnostics(path);
        }
    });
}

// The manifest of the Android module holding `path` ("" when there is none), and what it and its libraries declare.
QString MainWindow::androidManifestFor(const QString &path, QSet<QString> *declared) const
{
    if (!m_projects->hasProject() || !inAndroidModule(path))
        return QString();
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.moduleOf(path);
    if (!m || m->manifest.file.isEmpty() || !QFileInfo::exists(m->manifest.file))
        return QString();
    if (declared) {
        *declared = PermissionCheck::declared(resourceText(m->manifest.file));
        *declared += mergedPermissions(m->dir);
    }
    return m->manifest.file;
}

QVector<LspDiagnostic> MainWindow::androidPermissionDiagnostics(const QString &path)
{
    QVector<LspDiagnostic> out;
    const bool kotlin = path.endsWith(QLatin1String(".kt"));
    if ((!kotlin && !path.endsWith(QLatin1String(".java"))) || isTestSource(path))
        return out;
    Document *doc = m_editors->documentForPath(path);
    if (!doc)
        return out;
    QSet<QString> declared;
    const QString manifest = androidManifestFor(path, &declared);
    if (manifest.isEmpty())
        return out;
    const QString text = doc->text();
    for (const PermissionCheck::Use &u : PermissionCheck::find(text, kotlin)) {
        QStringList missing;
        for (const QString &p : u.permissions)
            if (!declared.contains(p))
                missing << p;
        // Location: either one is enough to call the API (coarse gives an approximate place).
        if (u.permissions.size() > 1 && missing.size() < u.permissions.size())
            continue;
        if (missing.isEmpty())
            continue;
        LspDiagnostic d;
        const int line = int(QStringView(text).left(u.start).count(QLatin1Char('\n')));
        const int column = u.start - (int(text.lastIndexOf(QLatin1Char('\n'), qMax(0, u.start - 1))) + 1);
        d.startLine = d.endLine = line;
        d.startColumn = column;
        d.endColumn = column + u.length;
        d.severity = LspDiagnostic::Warning;
        d.source = QStringLiteral("QODE");
        d.code = QStringLiteral("MissingPermission");
        d.message = u.runtime ? tr("%1 needs the %2 permission: AndroidManifest.xml does not declare it, and the user must allow it at run time "
                                   "(Alt+Enter adds both)")
                                    .arg(u.api, joined(missing))
                              : tr("%1 needs the %2 permission: AndroidManifest.xml does not declare it (Alt+Enter adds it)").arg(u.api, joined(missing));
        out << d;
    }
    return out;
}

QList<QPair<QString, std::function<void()>>> MainWindow::androidPermissionActions(Document *doc, CodeEditor *editor)
{
    QList<QPair<QString, std::function<void()>>> out;
    const QString path = doc->filePath();
    const bool kotlin = path.endsWith(QLatin1String(".kt"));
    if ((!kotlin && !path.endsWith(QLatin1String(".java"))) || isTestSource(path))
        return out;
    QSet<QString> declared;
    const QString manifest = androidManifestFor(path, &declared);
    if (manifest.isEmpty())
        return out;
    const QString text = doc->text();
    const int line = editor->textCursor().blockNumber();
    QPointer<CodeEditor> guard(editor);
    QStringList offered;
    for (const PermissionCheck::Use &u : PermissionCheck::find(text, kotlin)) {
        if (int(QStringView(text).left(u.start).count(QLatin1Char('\n'))) != line || offered.contains(u.name))
            continue;
        offered << u.name;
        const bool inManifest = std::any_of(u.permissions.cbegin(), u.permissions.cend(), [&](const QString &p) { return declared.contains(p); });
        // The run-time request (none where the scope asks already: runtimeInserts is empty then).
        const QList<PermissionCheck::Insert> code = u.runtime ? PermissionCheck::runtimeInserts(text, u, kotlin) : QList<PermissionCheck::Insert>();
        auto apply = [this, guard, path, manifest, u](const QList<PermissionCheck::Insert> &inserts, bool addToManifest) {
            if (addToManifest) {
                const QList<PermissionCheck::Insert> lines = PermissionCheck::manifestInserts(resourceText(manifest), u.permissions);
                QList<ResourceXml::Edit> edits;
                for (const PermissionCheck::Insert &i : lines)
                    edits << ResourceXml::Edit{i.position, 0, i.text};
                QString error;
                if (!edits.isEmpty() && !applyResourceEdits(manifest, edits, &error)) {
                    statusBar()->showMessage(tr("Could not change AndroidManifest.xml: %1").arg(error), 10000);
                    return;
                }
            }
            if (guard && !inserts.isEmpty()) {
                // From the end backwards, as one undo step.
                QTextCursor c(guard->document());
                c.beginEditBlock();
                for (auto it = inserts.crbegin(); it != inserts.crend(); ++it) {
                    c.setPosition(qMin(it->position, guard->document()->characterCount() - 1));
                    c.insertText(it->text);
                }
                c.endEditBlock();
            }
            statusBar()->showMessage(addToManifest && !inserts.isEmpty()
                                         ? tr("Added %1 to AndroidManifest.xml and the request at run time").arg(joined(u.permissions))
                                     : addToManifest ? tr("Added %1 to AndroidManifest.xml").arg(joined(u.permissions))
                                                     : tr("The app now asks for %1 at run time").arg(joined(u.permissions)),
                                     8000);
            applyDiagnostics(path);
        };
        if (!inManifest) {
            out << qMakePair(tr("Add %1 to AndroidManifest.xml").arg(joined(u.permissions)),
                             std::function<void()>([apply] { apply({}, true); }));
            if (!code.isEmpty())
                out << qMakePair(tr("Add %1 to AndroidManifest.xml and ask for it at run time").arg(joined(u.permissions)),
                                 std::function<void()>([apply, code] { apply(code, true); }));
        } else if (!code.isEmpty()) {
            out << qMakePair(tr("Ask for %1 at run time").arg(joined(u.permissions)), std::function<void()>([apply, code] { apply(code, false); }));
        }
    }
    return out;
}
