// Android resources in code: Extract String Resource (Alt+Enter on a string literal or a text attribute), Rename and Find
// Usages of a resource (declarations, files and every R.x.y / @x/y reference in the modules' sources), and value hints
// after R.string.x / @string/x.
#include "MainWindow.h"

#include "SideSections.h"
#include "android/AndroidProject.h"
#include "android/AndroidResources.h"
#include "android/NewResourceDialog.h"
#include "android/ResourceBrowser.h"
#include "android/ResourceXml.h"
#include "dialogs/ReferencesDialog.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "lsp/LspTypes.h"
#include "project/ProjectManager.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextCursor>

namespace {

bool isCode(const QString &path)
{
    return (path.endsWith(QLatin1String(".kt")) && !path.endsWith(QLatin1String(".kts"))) || path.endsWith(QLatin1String(".java"));
}

bool isResOrManifestXml(const QString &path)
{
    if (!path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        return false;
    if (QFileInfo(path).fileName() == QLatin1String("AndroidManifest.xml"))
        return true;
    QDir d = QFileInfo(path).absoluteDir();
    d.cdUp();
    return d.dirName() == QLatin1String("res");
}

// A string literal on a line of Kotlin / Java around `column`: [start, end) including the quotes, its raw content.
struct Literal {
    int start = -1, end = -1;
    QString raw;
};

Literal literalAt(const QString &line, int column)
{
    Literal out;
    int i = 0;
    while (i < line.size()) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('/') && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('/'))
            break; // a comment
        if (c == QLatin1Char('\'')) { // a char literal: '"' must not open a string
            i += line.mid(i, 4).startsWith(QLatin1String("'\\")) ? 4 : 3;
            continue;
        }
        if (c != QLatin1Char('"')) {
            ++i;
            continue;
        }
        if (line.mid(i, 3) == QLatin1String("\"\"\"")) { // raw strings: not offered
            const int close = int(line.indexOf(QLatin1String("\"\"\""), i + 3));
            i = close < 0 ? int(line.size()) : close + 3;
            continue;
        }
        int j = i + 1;
        int depth = 0; // inside ${ … }
        while (j < line.size()) {
            const QChar d = line.at(j);
            if (d == QLatin1Char('\\')) {
                j += 2;
                continue;
            }
            if (d == QLatin1Char('$') && j + 1 < line.size() && line.at(j + 1) == QLatin1Char('{')) {
                ++depth;
                j += 2;
                continue;
            }
            if (depth > 0 && d == QLatin1Char('}')) {
                --depth;
                ++j;
                continue;
            }
            if (depth == 0 && d == QLatin1Char('"'))
                break;
            ++j;
        }
        if (j >= line.size())
            return out; // not closed on this line
        if (column >= i && column <= j + 1) {
            out.start = i;
            out.end = j + 1;
            out.raw = line.mid(i + 1, j - i - 1);
            return out;
        }
        i = j + 1;
    }
    return out;
}

// The text a Kotlin / Java literal means, with string templates ($name, ${expr}) turned into %1$s … and listed in `args`.
QString literalText(const QString &raw, bool kotlin, QStringList *args)
{
    QString out;
    for (int i = 0; i < raw.size(); ++i) {
        const QChar c = raw.at(i);
        if (c == QLatin1Char('\\') && i + 1 < raw.size()) {
            const QChar e = raw.at(++i);
            switch (e.unicode()) {
            case 'n': out += QLatin1Char('\n'); break;
            case 't': out += QLatin1Char('\t'); break;
            case 'r': break;
            case 'u':
                if (i + 4 < raw.size()) {
                    out += QChar(raw.mid(i + 1, 4).toUShort(nullptr, 16));
                    i += 4;
                }
                break;
            default: out += e;
            }
            continue;
        }
        if (kotlin && c == QLatin1Char('$') && i + 1 < raw.size()) {
            if (raw.at(i + 1) == QLatin1Char('{')) {
                int depth = 1, j = i + 2;
                while (j < raw.size() && depth > 0) {
                    if (raw.at(j) == QLatin1Char('{'))
                        ++depth;
                    else if (raw.at(j) == QLatin1Char('}'))
                        --depth;
                    ++j;
                }
                *args << raw.mid(i + 2, j - i - 3).trimmed();
                out += QStringLiteral("\x01%1\x01").arg(args->size());
                i = j - 1;
                continue;
            }
            if (raw.at(i + 1).isLetter() || raw.at(i + 1) == QLatin1Char('_')) {
                int j = i + 1;
                while (j < raw.size() && (raw.at(j).isLetterOrNumber() || raw.at(j) == QLatin1Char('_')))
                    ++j;
                *args << raw.mid(i + 1, j - i - 1);
                out += QStringLiteral("\x01%1\x01").arg(args->size());
                i = j - 1;
                continue;
            }
        }
        out += c;
    }
    if (!args->isEmpty()) { // a formatted string: a literal % is %%, the arguments %1$s …
        out.replace(QLatin1Char('%'), QStringLiteral("%%"));
        static const QRegularExpression mark(QStringLiteral("\\x01(\\d+)\\x01"));
        out.replace(mark, QStringLiteral("%\\1$s"));
    }
    return out;
}

// A resource name from text: "Hello, World!" → hello_world (four words at most).
QString suggestName(const QString &text)
{
    QString plain = text;
    static const QRegularExpression placeholders(QStringLiteral("%(?:\\d+\\$)?[sd]|%%"));
    plain.replace(placeholders, QStringLiteral(" "));
    QStringList words;
    QString word;
    for (const QChar c : plain.toLower()) {
        if (c.isLetterOrNumber() && c.unicode() < 128) {
            word += c;
        } else if (!word.isEmpty()) {
            words << word;
            word.clear();
        }
    }
    if (!word.isEmpty())
        words << word;
    QString name = words.mid(0, 4).join(QLatin1Char('_'));
    if (name.isEmpty())
        name = QStringLiteral("text");
    if (name.at(0).isDigit())
        name.prepend(QStringLiteral("text_"));
    return name;
}

// Inside a @Composable function: the nearest `fun` above the line has @Composable on it or on the lines just before.
bool inComposable(QTextDocument *doc, int line)
{
    static const QRegularExpression fun(QStringLiteral("\\bfun\\s+(?:<[^>]*>\\s*)?[\\w.]+\\s*\\("));
    for (int n = line; n >= 0; --n) {
        const QString text = doc->findBlockByNumber(n).text();
        if (!fun.match(text).hasMatch())
            continue;
        if (text.contains(QLatin1String("@Composable")))
            return true;
        for (int k = n - 1; k >= 0 && k >= n - 4; --k) {
            const QString above = doc->findBlockByNumber(k).text().trimmed();
            if (above.contains(QLatin1String("@Composable")))
                return true;
            if (!above.startsWith(QLatin1Char('@')) && !above.isEmpty())
                break;
        }
        return false;
    }
    return false;
}

// Adds `import <qualified>` to Kotlin / Java text unless it is there (after the last import, else after the package).
QList<ResourceXml::Edit> importEdit(const QString &text, const QString &qualified, bool java)
{
    const QString line = QStringLiteral("import ") + qualified + (java ? QStringLiteral(";") : QString());
    const QRegularExpression has(QStringLiteral("^\\s*import\\s+") + QRegularExpression::escape(qualified) + QStringLiteral("\\s*;?\\s*$"),
                                 QRegularExpression::MultilineOption);
    if (has.match(text).hasMatch())
        return {};
    static const QRegularExpression imports(QStringLiteral("^\\s*import\\s+[^\\n]*$"), QRegularExpression::MultilineOption);
    int at = -1;
    for (auto it = imports.globalMatch(text); it.hasNext();)
        at = int(it.next().capturedEnd());
    if (at >= 0)
        return {{at, 0, QLatin1Char('\n') + line}};
    static const QRegularExpression package(QStringLiteral("^\\s*package\\s+[^\\n]*$"), QRegularExpression::MultilineOption);
    const QRegularExpressionMatch m = package.match(text);
    if (m.hasMatch())
        return {{int(m.capturedEnd()), 0, QStringLiteral("\n\n") + line}};
    return {{0, 0, line + QStringLiteral("\n\n")}};
}

QString packageOf(const QString &text)
{
    static const QRegularExpression re(QStringLiteral("^\\s*package\\s+([\\w.]+)"), QRegularExpression::MultilineOption);
    return re.match(text).captured(1);
}

} // namespace

QList<MainWindow::ResUse> MainWindow::androidResourceUses(const QString &type, const QString &name, bool declarations) const
{
    QList<ResUse> out;
    const QString root = m_projects->root();
    const AndroidProject project = AndroidProject::detect(root);
    if (!project.isValid())
        return out;
    const QString field = AndroidResources::field(name);
    const QRegularExpression code(QStringLiteral("\\bR\\.") + QRegularExpression::escape(type) + QStringLiteral("\\.(") +
                                  QRegularExpression::escape(field) + QStringLiteral(")\\b"));
    QString xmlPattern;
    if (type == QLatin1String("attr"))
        xmlPattern = QStringLiteral("\\?(?:attr/)?(") + QRegularExpression::escape(name) + QStringLiteral(")(?![\\w.])");
    else if (type == QLatin1String("id"))
        xmlPattern = QStringLiteral("@\\+?id/(") + QRegularExpression::escape(name) + QStringLiteral(")(?![\\w.])");
    else
        xmlPattern = QStringLiteral("@") + QRegularExpression::escape(type) + QStringLiteral("/(") + QRegularExpression::escape(name) +
                     QStringLiteral(")(?![\\w.])");
    const QRegularExpression xml(xmlPattern);
    QSet<QString> seen;
    for (const AndroidProject::Module &m : project.modules()) {
        QDirIterator it(m.dir + QStringLiteral("/src"), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const bool isKt = isCode(path);
            const bool isXml = path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive);
            if ((!isKt && !isXml) || seen.contains(path))
                continue;
            seen.insert(path);
            const QString text = resourceText(path);
            const QRegularExpression &re = isKt ? code : xml;
            if (!text.contains(name) && !text.contains(field))
                continue;
            for (auto mi = re.globalMatch(text); mi.hasNext();) {
                const QRegularExpressionMatch match = mi.next();
                const int at = int(match.capturedStart(0));
                if (isKt && at >= 8 && text.mid(at - 8, 8) == QLatin1String("android."))
                    continue; // the platform's android.R
                ResUse u;
                u.path = path;
                u.start = int(match.capturedStart(1));
                u.length = int(match.capturedLength(1));
                const int lineStart = int(text.lastIndexOf(QLatin1Char('\n'), u.start - 1)) + 1;
                u.line = int(text.left(u.start).count(QLatin1Char('\n')));
                u.column = u.start - lineStart;
                u.lineText = text.mid(lineStart, text.indexOf(QLatin1Char('\n'), lineStart) - lineStart);
                out << u;
            }
            // Declarations: name="…" of the values elements.
            if (declarations && isXml && QFileInfo(path).absoluteDir().dirName().startsWith(QLatin1String("values"))) {
                const ResourceXml::File f = ResourceXml::parse(text);
                for (const ResourceXml::Entry &e : f.entries) {
                    if (e.type != type || AndroidResources::field(e.name) != field)
                        continue;
                    const ResourceXml::Attr *a = e.attr(QStringLiteral("name"));
                    if (!a)
                        continue;
                    ResUse u;
                    u.path = path;
                    u.start = a->valueStart;
                    u.length = a->valueEnd - a->valueStart;
                    const int lineStart = int(text.lastIndexOf(QLatin1Char('\n'), u.start - 1)) + 1;
                    u.line = int(text.left(u.start).count(QLatin1Char('\n')));
                    u.column = u.start - lineStart;
                    u.lineText = text.mid(lineStart, text.indexOf(QLatin1Char('\n'), lineStart) - lineStart);
                    u.declaration = true;
                    out << u;
                }
            }
        }
    }
    return out;
}

void MainWindow::findAndroidResourceUsages(const QString &type, const QString &name)
{
    const QList<ResUse> uses = androidResourceUses(type, name, true);
    QVector<ReferencesDialog::Entry> entries;
    // File resources: each file is a declaration too.
    for (const AndroidResources::Item &i : AndroidResources::find(AndroidResources::all(AndroidProject::detect(m_projects->root())), type, name))
        if (!i.folder.startsWith(QLatin1String("values")))
            entries.append({i.file, 0, 0, i.folder + QLatin1Char('/') + QFileInfo(i.file).fileName()});
    for (const ResUse &u : uses)
        entries.append({u.path, u.line, u.column, u.lineText.trimmed()});
    if (entries.isEmpty()) {
        statusBar()->showMessage(tr("R.%1.%2 is not used or declared in this project's sources").arg(type, AndroidResources::field(name)), 5000);
        return;
    }
    if (!m_refsDialog) {
        m_refsDialog = new ReferencesDialog(this);
        m_refsDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_refsDialog, &ReferencesDialog::openRequested, this,
                [this](const QString &path, int line, int column) { m_editors->openFileAt(path, line + 1, column + 1); });
    }
    int refs = 0;
    for (const ResUse &u : uses)
        refs += u.declaration ? 0 : 1;
    m_refsDialog->setReferences(QStringLiteral("R.%1.%2").arg(type, AndroidResources::field(name)), entries, m_projects->project().root);
    m_refsDialog->show();
    m_refsDialog->raise();
    m_refsDialog->activateWindow();
    statusBar()->showMessage(tr("R.%1.%2: %n reference(s)", nullptr, refs).arg(type, AndroidResources::field(name)), 5000);
}

void MainWindow::renameAndroidResource(const QString &type, const QString &name)
{
    const QList<AndroidResources::Item> items = AndroidResources::all(AndroidProject::detect(m_projects->root()));
    const QList<AndroidResources::Item> decls = AndroidResources::find(items, type, name);
    if (decls.isEmpty())
        return;
    const bool files = !decls.first().folder.startsWith(QLatin1String("values"));
    bool ok = false;
    QString newName = QInputDialog::getText(this, tr("Rename Resource"), tr("New name for R.%1.%2:").arg(type, AndroidResources::field(name)),
                                            QLineEdit::Normal, name, &ok).trimmed();
    if (!ok || newName.isEmpty() || newName == name)
        return;
    QString problem = NewResourceDialog::nameProblem(newName);
    if (files && newName.contains(QLatin1Char('.')))
        problem = tr("A file resource's name has letters, digits and _ only.");
    if (problem.isEmpty() && !AndroidResources::find(items, type, newName).isEmpty())
        problem = tr("R.%1.%2 already exists.").arg(type, AndroidResources::field(newName));
    if (problem.isEmpty() && files && newName != newName.toLower())
        problem = tr("A file resource's name must be lower case.");
    if (!problem.isEmpty()) {
        QMessageBox::warning(this, tr("Rename Resource"), problem);
        return;
    }
    const QList<ResUse> uses = androidResourceUses(type, name, !files);
    int refs = 0;
    QSet<QString> touched;
    for (const ResUse &u : uses) {
        refs += u.declaration ? 0 : 1;
        touched.insert(u.path);
    }
    QString what = files ? tr("%n file(s)", nullptr, int(decls.size())) : tr("%n declaration(s)", nullptr, int(decls.size()));
    if (QMessageBox::question(this, tr("Rename Resource"),
                              tr("Rename R.%1.%2 to %3: %4 and %n reference(s) in the modules' sources?", nullptr, refs)
                                      .arg(type, AndroidResources::field(name), AndroidResources::field(newName), what) +
                                  QStringLiteral("\n\n") + tr("Local history keeps the version before of each changed file."),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes) != QMessageBox::Yes)
        return;
    // Text edits per file: references take the new R field in code, the new name in XML; declarations the new name.
    QHash<QString, QList<ResourceXml::Edit>> edits;
    for (const ResUse &u : uses)
        edits[u.path].append({u.start, u.length, isCode(u.path) ? AndroidResources::field(newName) : newName});
    QStringList failed;
    for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
        QString error;
        if (!applyResourceEdits(it.key(), it.value(), &error))
            failed << (error.isEmpty() ? QFileInfo(it.key()).fileName() : error);
    }
    if (files)
        for (const AndroidResources::Item &i : decls) {
            const QFileInfo fi(i.file);
            const QString rest = fi.fileName().mid(name.size()); // ".xml", ".9.png"
            const QString target = fi.absoluteDir().filePath(newName + rest);
            QString error;
            if (QFileInfo::exists(target) || !FileManager::renamePath(i.file, target, &error)) {
                failed << (error.isEmpty() ? tr("%1 exists").arg(QDir::toNativeSeparators(target)) : error);
                continue;
            }
            m_editors->pathRenamed(i.file, target);
        }
    AndroidResources::invalidate(m_projects->root());
    if (m_resBrowser)
        m_resBrowser->refresh();
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Rename Resource"), tr("Not everything was renamed:\n%1").arg(failed.join(QLatin1Char('\n'))));
    else
        statusBar()->showMessage(tr("Renamed R.%1.%2 to %3 in %n file(s)", nullptr, int(touched.size() + (files ? decls.size() : 0)))
                                     .arg(type, AndroidResources::field(name), AndroidResources::field(newName)),
                                 6000);
}

QList<QPair<QString, std::function<void()>>> MainWindow::androidResourceActions(Document *doc, CodeEditor *editor)
{
    QList<QPair<QString, std::function<void()>>> out;
    const QString path = doc->filePath();
    const bool code = isCode(path);
    const bool xml = isResOrManifestXml(path);
    if ((!code && !xml) || !inAndroidModule(path))
        return out;
    const QTextCursor caret = editor->textCursor();
    const QString line = caret.block().text();
    const int column = caret.positionInBlock();
    const int blockPos = caret.block().position();
    QPointer<CodeEditor> guard(editor);

    // On a resource reference: rename, usages, the strings table.
    const AndroidResources::Ref ref = AndroidResources::refAt(line, column, xml);
    if (!ref.type.isEmpty()) {
        const QString type = ref.type, name = ref.name;
        const QString label = QStringLiteral("R.%1.%2").arg(type, AndroidResources::field(name));
        out << qMakePair(tr("Rename Resource %1…").arg(label), std::function<void()>([this, type, name] { renameAndroidResource(type, name); }));
        out << qMakePair(tr("Find Usages of %1").arg(label), std::function<void()>([this, type, name] { findAndroidResourceUsages(type, name); }));
        if (type == QLatin1String("string") || type == QLatin1String("plurals")) {
            const AndroidProject p = AndroidProject::detect(m_projects->root());
            const AndroidProject::Module *m = p.moduleOf(path);
            const QString module = m ? m->dir : QString();
            out << qMakePair(tr("Open %1 in Strings and Translations").arg(label),
                             std::function<void()>([this, module, name] { openValuesTable(QStringLiteral("string"), module, name); }));
        }
        return out;
    }

    // Extract String Resource: a literal in code, a text attribute in XML.
    const AndroidProject project = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *module = project.moduleOf(path);
    if (!module)
        return out;
    const QString moduleDir = module->dir;
    const QString ns = module->effectiveNamespace();
    if (code) {
        const Literal lit = literalAt(line, column);
        if (lit.start < 0 || lit.raw.isEmpty())
            return out;
        const bool kotlin = path.endsWith(QLatin1String(".kt"));
        QStringList args;
        const QString text = literalText(lit.raw, kotlin, &args);
        const int from = blockPos + lit.start, to = blockPos + lit.end;
        out << qMakePair(tr("Extract String Resource…"), std::function<void()>([this, guard, doc, from, to, text, args, kotlin, moduleDir, ns] {
                             if (!guard)
                                 return;
                             QTextCursor range(guard->document());
                             range.setPosition(from);
                             range.setPosition(to, QTextCursor::KeepAnchor);
                             QString added;
                             if (!addAndroidResource(QStringLiteral("string"), moduleDir, suggestName(text), text, &added) || !guard)
                                 return;
                             const bool composable = kotlin && inComposable(guard->document(), range.block().blockNumber());
                             const QString call = composable ? QStringLiteral("stringResource") : QStringLiteral("getString");
                             QString replacement = QStringLiteral("%1(R.string.%2").arg(call, AndroidResources::field(added));
                             for (const QString &a : args)
                                 replacement += QStringLiteral(", ") + a;
                             replacement += QLatin1Char(')');
                             // One undo step: the call, then the imports it needs.
                             QTextCursor edit(guard->document());
                             edit.beginEditBlock();
                             range.insertText(replacement);
                             const QString docText = doc->text();
                             QList<ResourceXml::Edit> imports;
                             if (composable)
                                 imports += importEdit(docText, QStringLiteral("androidx.compose.ui.res.stringResource"), false);
                             if (!ns.isEmpty() && packageOf(docText) != ns)
                                 imports += importEdit(docText, ns + QStringLiteral(".R"), !kotlin);
                             std::sort(imports.begin(), imports.end(), [](const ResourceXml::Edit &a, const ResourceXml::Edit &b) { return a.start > b.start; });
                             for (const ResourceXml::Edit &e : std::as_const(imports)) {
                                 QTextCursor c(guard->document());
                                 c.setPosition(e.start);
                                 c.insertText(e.text);
                             }
                             edit.endEditBlock();
                         }));
        return out;
    }
    // XML: android:text="Hello" (and hint, contentDescription, title, label, summary …) not yet a reference.
    static const QRegularExpression attr(QStringLiteral("([\\w]+:(?:text|hint|contentDescription|title|label|summary|description|subtitle|"
                                                        "tooltipText|titleCondensed))\\s*=\\s*\"([^\"]*)\""));
    for (auto it = attr.globalMatch(line); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        if (column < m.capturedStart(0) || column > m.capturedEnd(0))
            continue;
        const QString raw = m.captured(2);
        if (raw.isEmpty() || raw.startsWith(QLatin1Char('@')) || raw.startsWith(QLatin1Char('?')))
            return out;
        const QString text = ResourceXml::plainValue(raw);
        const int from = blockPos + int(m.capturedStart(2)), to = blockPos + int(m.capturedEnd(2));
        out << qMakePair(tr("Extract String Resource…"), std::function<void()>([this, guard, from, to, text, moduleDir] {
                             if (!guard)
                                 return;
                             QTextCursor range(guard->document());
                             range.setPosition(from);
                             range.setPosition(to, QTextCursor::KeepAnchor);
                             QString added;
                             if (!addAndroidResource(QStringLiteral("string"), moduleDir, suggestName(text), text, &added) || !guard)
                                 return;
                             range.insertText(QStringLiteral("@string/") + added);
                         }));
        break;
    }
    return out;
}

QVector<LspInlayHint> MainWindow::androidResourceHints(Document *doc, int firstLine, int lastLine)
{
    QVector<LspInlayHint> out;
    const QString path = doc->filePath();
    const bool code = isCode(path);
    const bool xml = isResOrManifestXml(path);
    if ((!code && !xml) || !inAndroidModule(path))
        return out;
    static const QRegularExpression codeRef(QStringLiteral("\\bR\\.(string|dimen|integer|bool)\\.(\\w+)\\b"));
    static const QRegularExpression xmlRef(QStringLiteral("@(string|dimen|integer|bool)/([\\w.]+)"));
    const QRegularExpression &re = code ? codeRef : xmlRef;
    QList<AndroidResources::Item> items;
    QTextDocument *text = doc->textDocument();
    const bool valuesFile = xml && QFileInfo(path).absoluteDir().dirName().startsWith(QLatin1String("values"));
    for (int n = qMax(0, firstLine); n <= lastLine && n < text->blockCount(); ++n) {
        const QString line = text->findBlockByNumber(n).text();
        if (!line.contains(code ? QStringLiteral("R.") : QStringLiteral("@")))
            continue;
        for (auto it = re.globalMatch(line); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            if (code && m.capturedStart(0) >= 8 && line.mid(m.capturedStart(0) - 8, 8) == QLatin1String("android."))
                continue;
            if (valuesFile && m.capturedStart(0) > 0 && line.at(m.capturedStart(0) - 1) == QLatin1Char('>'))
                continue; // <color name="x">@color/y</color> in a values file: the value is the reference
            if (items.isEmpty())
                items = AndroidResources::all(AndroidProject::detect(m_projects->root()));
            const QList<AndroidResources::Item> hits = AndroidResources::find(items, m.captured(1), m.captured(2));
            if (hits.isEmpty())
                continue;
            QString value = hits.first().value;
            if (m.captured(1) == QLatin1String("string")) {
                value = ResourceXml::unescape(value);
                value.replace(QLatin1Char('\n'), QStringLiteral("⏎"));
                if (value.size() > 32)
                    value = value.left(31) + QChar(0x2026);
                value = QLatin1Char('"') + value + QLatin1Char('"');
            }
            if (value.isEmpty())
                continue;
            LspInlayHint h;
            h.line = n;
            h.column = int(m.capturedEnd(0));
            h.label = value;
            h.kind = 1;
            h.padLeft = true;
            out << h;
        }
    }
    return out;
}

// ---- The chat's and Claude Code's android_resources tool (window side) ----

namespace {

// Splices of `text` as one replacement of whole lines, the way the chat's edits are applied (and journaled): 1-based
// startLine..endLine and the lines that replace them. The block takes one line more than the edits touch, so it never
// becomes empty when a whole line is removed.
QJsonObject lineEdit(const QString &path, const QString &text, const QList<ResourceXml::Edit> &edits)
{
    int first = int(text.size()), last = 0;
    for (const ResourceXml::Edit &e : edits) {
        first = qMin(first, e.start);
        last = qMax(last, e.start + e.length);
    }
    const QStringList lines = QString(text).remove(QLatin1Char('\r')).split(QLatin1Char('\n'));
    // Offsets count \r too when the file has them: line numbers from the raw text.
    const int startLine = int(text.left(first).count(QLatin1Char('\n'))) + 1;
    int endLine = int(text.left(qMax(first, last - 1)).count(QLatin1Char('\n'))) + 1;
    int fromLine = startLine;
    if (endLine < lines.size() - (text.endsWith(QLatin1Char('\n')) ? 1 : 0))
        ++endLine; // one line after
    else if (fromLine > 1)
        --fromLine; // or one before, at the end of the file
    const QString after = ResourceXml::apply(text, edits);
    const QStringList afterLines = QString(after).remove(QLatin1Char('\r')).split(QLatin1Char('\n'));
    const int removed = endLine - fromLine + 1;
    const int added = removed + int(afterLines.size()) - int(lines.size());
    QStringList code = afterLines.mid(fromLine - 1, qMax(0, added));
    return QJsonObject{{"path", path}, {"op", "replace"}, {"start_line", fromLine}, {"end_line", endLine}, {"code", code.join(QLatin1Char('\n'))}};
}

} // namespace

QJsonObject MainWindow::ideAndroidResources(const QJsonObject &args)
{
    const QString action = args.value("action").toString();
    const AndroidProject project = AndroidProject::detect(m_projects->root());
    const QList<AndroidResources::Item> items = AndroidResources::all(project);
    const QString type = args.value("type").toString();
    const QString name = args.value("name").toString();
    auto shown = [](const AndroidResources::Item &i) { return i.type == QLatin1String("string") ? ResourceXml::unescape(i.value) : i.value; };
    if (action == QLatin1String("list")) {
        const QString query = args.value("query").toString();
        QStringList lines;
        int total = 0;
        for (int n = 0; n < items.size();) {
            const AndroidResources::Item &first = items[n];
            int m = n;
            QStringList folders;
            while (m < items.size() && items[m].type == first.type && items[m].name == first.name) {
                const QString q = items[m].folder.section(QLatin1Char('-'), 1);
                if (!q.isEmpty() && !folders.contains(q))
                    folders << q;
                ++m;
            }
            n = m;
            if (first.type == QLatin1String("styleable") || (first.type == QLatin1String("id") && !first.folder.startsWith(QLatin1String("values"))))
                continue;
            if (!type.isEmpty() && first.type != type)
                continue;
            const QString value = shown(first);
            if (!query.isEmpty() && !first.name.contains(query, Qt::CaseInsensitive) && !value.contains(query, Qt::CaseInsensitive))
                continue;
            ++total;
            if (lines.size() >= 300)
                continue;
            QString line = QStringLiteral("%1 %2").arg(first.type, first.name);
            if (!value.isEmpty())
                line += QStringLiteral(" = ") + (value.size() > 80 ? value.left(79) + QChar(0x2026) : value);
            else if (!first.folder.startsWith(QLatin1String("values")))
                line += QStringLiteral(" (") + QFileInfo(first.file).suffix() + QLatin1Char(')');
            if (!folders.isEmpty())
                line += QStringLiteral(" [%1]").arg(folders.join(QLatin1Char(' ')));
            lines << line;
        }
        QJsonObject o{{"summary", tr("%n resource(s)", nullptr, total)}, {"resources", lines.join(QLatin1Char('\n'))}};
        if (total > lines.size())
            o.insert("more", QStringLiteral("%1 more: narrow it with type or query").arg(total - lines.size()));
        return o;
    }
    if (action == QLatin1String("get")) {
        if (type.isEmpty() || name.isEmpty())
            return QJsonObject{{"error", "get needs type and name"}};
        const QList<AndroidResources::Item> hits = AndroidResources::find(items, type, name);
        if (hits.isEmpty())
            return QJsonObject{{"error", QStringLiteral("R.%1.%2 is not declared in this project's resources").arg(type, AndroidResources::field(name))}};
        QStringList lines;
        for (const AndroidResources::Item &i : hits) {
            QString line = QStringLiteral("%1:%2").arg(ideRelative(i.file)).arg(i.line);
            if (i.folder.startsWith(QLatin1String("values")))
                line += QStringLiteral(" = ") + shown(i);
            lines << line;
        }
        return QJsonObject{{"summary", QStringLiteral("R.%1.%2").arg(type, AndroidResources::field(name))}, {"declarations", lines.join(QLatin1Char('\n'))}};
    }
    if (action == QLatin1String("missing_translations")) {
        // Per language folder of each module's main res/: the translatable strings it lacks.
        QStringList lines;
        int missingTotal = 0;
        for (const AndroidProject::Module &m : project.modules()) {
            const QString res = m.dir + QStringLiteral("/src/main/res");
            QSet<QString> translatable;
            QHash<QString, QSet<QString>> have; // folder → names
            for (const AndroidResources::Item &i : items) {
                if (!i.file.startsWith(res + QLatin1Char('/')) || (i.type != QLatin1String("string") && i.type != QLatin1String("plurals")))
                    continue;
                if (i.folder == QLatin1String("values")) {
                    const ResourceXml::File f = ResourceXml::parse(resourceText(i.file));
                    const ResourceXml::Entry *e = f.find(i.type, i.name);
                    if (!e || e->translatable())
                        translatable.insert(i.type + QLatin1Char('/') + i.name);
                } else {
                    have[i.folder].insert(i.type + QLatin1Char('/') + i.name);
                }
            }
            static const QRegularExpression locale(QStringLiteral("^values-(?:[a-z]{2,3}(?:-r[A-Z]{2})?|b\\+[\\w+]+)(?:-|$)"));
            for (const QString &folder : QDir(res).entryList({QStringLiteral("values-*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                if (!locale.match(folder).hasMatch())
                    continue;
                QStringList missing;
                for (const QString &k : std::as_const(translatable))
                    if (!have.value(folder).contains(k))
                        missing << k.section(QLatin1Char('/'), 1);
                missing.sort();
                missingTotal += int(missing.size());
                lines << QStringLiteral("%1%2: %3").arg(project.modules().size() > 1 ? m.path + QLatin1Char(' ') : QString(), folder,
                                                        missing.isEmpty() ? QStringLiteral("complete") : missing.join(QStringLiteral(", ")));
            }
        }
        if (lines.isEmpty())
            return QJsonObject{{"summary", "no language folders (values-xx) yet"}};
        return QJsonObject{{"summary", tr("%n missing translation(s)", nullptr, missingTotal)}, {"languages", lines.join(QLatin1Char('\n'))}};
    }
    if (action == QLatin1String("plan_set") || action == QLatin1String("plan_remove")) {
        static const QStringList settable{QStringLiteral("string"), QStringLiteral("color"), QStringLiteral("dimen"), QStringLiteral("bool"), QStringLiteral("integer")};
        if (!settable.contains(type))
            return QJsonObject{{"error", "type is one of: string, color, dimen, bool, integer (other resources: edit their files)"}};
        if (const QString p = NewResourceDialog::nameProblem(name); !p.isEmpty())
            return QJsonObject{{"error", p}};
        QString moduleDir = args.value("module").toString();
        if (!moduleDir.isEmpty())
            for (const AndroidProject::Module &m : project.modules())
                if (m.path == moduleDir || m.path.mid(1) == moduleDir)
                    moduleDir = m.dir;
        const QString res = androidResDir(QFileInfo(moduleDir).isDir() ? moduleDir : QString());
        QString folder = args.value("folder").toString().trimmed();
        if (folder.isEmpty())
            folder = QStringLiteral("values");
        if (!folder.startsWith(QLatin1String("values")))
            folder = QStringLiteral("values-") + folder; // "de" → values-de
        QJsonArray edits;
        if (action == QLatin1String("plan_remove")) {
            const bool all = args.value("folder").toString().isEmpty();
            for (const AndroidResources::Item &i : AndroidResources::find(items, type, name)) {
                if (!i.file.startsWith(res + QLatin1Char('/')) || (!all && i.folder != folder))
                    continue;
                const QString text = resourceText(i.file);
                const ResourceXml::File f = ResourceXml::parse(text);
                for (const ResourceXml::Entry &e : f.entries)
                    if (e.type == type && AndroidResources::field(e.name) == AndroidResources::field(name))
                        edits.append(lineEdit(ideRelative(i.file), text, ResourceXml::remove(text, e)));
            }
            if (edits.isEmpty())
                return QJsonObject{{"error", QStringLiteral("R.%1.%2 is not declared%3").arg(type, AndroidResources::field(name), all ? QString() : QStringLiteral(" in ") + folder)}};
            return QJsonObject{{"edits", edits}};
        }
        const QString value = args.value("value").toString();
        if (type != QLatin1String("string")) {
            if (const QString p = NewResourceDialog::valueProblem(type, value); !p.isEmpty() || value.trimmed().isEmpty())
                return QJsonObject{{"error", p.isEmpty() ? QStringLiteral("value is empty") : p}};
        }
        const QString inner = type == QLatin1String("string") ? ResourceXml::escape(value) : ResourceXml::attrEscape(value.trimmed()).replace(QStringLiteral("&quot;"), QStringLiteral("\""));
        // Changed where the folder declares it, else added to the folder's usual file.
        QString file;
        for (const AndroidResources::Item &i : AndroidResources::find(items, type, name))
            if (i.file.startsWith(res + QLatin1Char('/')) && i.folder == folder)
                file = i.file;
        const bool translatableSet = args.contains("translatable");
        if (!file.isEmpty()) {
            const QString text = resourceText(file);
            const ResourceXml::File f = ResourceXml::parse(text);
            const ResourceXml::Entry *e = f.find(type, name);
            if (!e)
                return QJsonObject{{"error", QStringLiteral("%1 changed meanwhile: try again").arg(ideRelative(file))}};
            QList<ResourceXml::Edit> list = ResourceXml::setInner(text, *e, inner);
            if (translatableSet)
                list += ResourceXml::setAttr(text, *e, QStringLiteral("translatable"), args.value("translatable").toBool() ? QString() : QStringLiteral("false"));
            if (list.isEmpty())
                return QJsonObject{{"edits", edits}, {"summary", "already so"}};
            edits.append(lineEdit(ideRelative(file), text, list));
            return QJsonObject{{"edits", edits}};
        }
        file = res + QLatin1Char('/') + folder + QLatin1Char('/') + NewResourceDialog::defaultFile(type);
        const QString extra = translatableSet && !args.value("translatable").toBool() ? QStringLiteral("translatable=\"false\"") : QString();
        const QString element = ResourceXml::element(ResourceXml::tagOf(type), name, inner, extra);
        const QString text = resourceText(file);
        if (!QFileInfo::exists(file)) {
            edits.append(QJsonObject{{"path", ideRelative(file)}, {"op", "create"}, {"code", ResourceXml::newFile({element})}});
            return QJsonObject{{"edits", edits}};
        }
        if (text.trimmed().isEmpty()) { // there, but empty: its lines replaced
            edits.append(QJsonObject{{"path", ideRelative(file)}, {"op", "replace"}, {"start_line", 1},
                                     {"end_line", qMax(1, int(text.count(QLatin1Char('\n'))))}, {"code", ResourceXml::newFile({element}).trimmed()}});
            return QJsonObject{{"edits", edits}};
        }
        const ResourceXml::File f = ResourceXml::parse(text);
        if (!f.valid)
            return QJsonObject{{"error", QStringLiteral("%1 has no <resources> element").arg(ideRelative(file))}};
        edits.append(lineEdit(ideRelative(file), text, ResourceXml::add(text, f, ResourceXml::tagOf(type), element)));
        return QJsonObject{{"edits", edits}};
    }
    return QJsonObject{{"error", "action is one of: list, get, missing_translations, set, remove"}};
}
