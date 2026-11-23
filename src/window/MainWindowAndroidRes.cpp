// Android resources in the editor: completion of R.<type>.<name> (Kotlin / Java) and @<type>/<name>, ?attr/<name>
// (resource XML and the manifest), Go to Definition of those and of the manifest's class names, colour swatches on
// colour literals (resource XML, Compose's Color(0xFF…) / Color.Red) and the preview of vector drawables.
#include "MainWindow.h"

#include "android/AndroidManifestSchema.h"
#include "android/AndroidProject.h"
#include "android/AndroidResources.h"
#include "android/AndroidSdk.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "lsp/LspTypes.h"
#include "platform/Platform.h"
#include "project/ProjectManager.h"

#include <QColorDialog>
#include <QCursor>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTextBlock>
#include <QTimer>

#include <memory>

namespace {

bool isKotlinOrJava(const QString &path)
{
    return (path.endsWith(QLatin1String(".kt")) && !path.endsWith(QLatin1String(".gradle.kts"))) || path.endsWith(QLatin1String(".java"));
}

bool isManifest(const QString &path) { return QFileInfo(path).fileName() == QLatin1String("AndroidManifest.xml"); }

// <…>/res/<folder>/<file>.xml
bool isResXml(const QString &path)
{
    if (!path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        return false;
    const QDir folder = QFileInfo(path).absoluteDir();
    return QFileInfo(folder.absolutePath()).dir().dirName() == QLatin1String("res");
}

// "values-de/strings.xml"
QString shortPlace(const AndroidResources::Item &i) { return i.folder + QLatin1Char('/') + QFileInfo(i.file).fileName(); }

// The source of a class the manifest names, in the module's source sets (src/<set>/java|kotlin/<package>/…).
QString classSource(const QString &moduleDir, const QString &qualified)
{
    const QString outer = qualified.section(QLatin1Char('$'), 0, 0);
    const QString pkgPath = outer.section(QLatin1Char('.'), 0, -2).replace(QLatin1Char('.'), QLatin1Char('/'));
    const QString simple = outer.section(QLatin1Char('.'), -1);
    const QDir src(moduleDir + QStringLiteral("/src"));
    QStringList packageDirs;
    for (const QString &set : src.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        for (const char *lang : {"java", "kotlin"}) {
            const QString dir = src.filePath(set) + QLatin1Char('/') + QLatin1String(lang) + QLatin1Char('/') + pkgPath;
            for (const char *ext : {".kt", ".java"}) {
                const QString file = dir + QLatin1Char('/') + simple + QLatin1String(ext);
                if (QFileInfo::exists(file))
                    return file;
            }
            if (QFileInfo(dir).isDir())
                packageDirs << dir;
        }
    // Kotlin allows any file name: a file of the package that declares the class.
    const QRegularExpression decl(QStringLiteral("\\bclass\\s+") + QRegularExpression::escape(simple) + QStringLiteral("\\b"));
    for (const QString &dir : packageDirs)
        for (const QFileInfo &fi : QDir(dir).entryInfoList({QStringLiteral("*.kt"), QStringLiteral("*.java")}, QDir::Files)) {
            QFile f(fi.absoluteFilePath());
            if (f.open(QIODevice::ReadOnly) && decl.match(QString::fromUtf8(f.readAll())).hasMatch())
                return fi.absoluteFilePath();
        }
    return {};
}

} // namespace

void MainWindow::wireAndroidResources(Document *doc, CodeEditor *ed)
{
    const QString path = doc->filePath();
    const bool xml = isResXml(path) || isManifest(path);
    if (path.isEmpty() || (!xml && !isKotlinOrJava(path)))
        return;
    QPointer<CodeEditor> guard(ed);
    ed->addLocalCompletions([this, path, xml](const QString &beforeWord) {
        QVector<LspCompletionItem> out;
        const AndroidResources::Context ctx = AndroidResources::contextOf(beforeWord, xml);
        if (ctx.kind == AndroidResources::Context::None || !inAndroidModule(path))
            return out;
        const QList<AndroidResources::Item> items = AndroidResources::all(AndroidProject::detect(m_projects->root()));
        if (ctx.kind == AndroidResources::Context::Types) {
            const bool idOnly = beforeWord.endsWith(QLatin1String("@+"));
            for (const QString &type : AndroidResources::types(items)) {
                if (idOnly && type != QLatin1String("id"))
                    continue;
                if (xml && type == QLatin1String("styleable")) // R.styleable is code-only
                    continue;
                LspCompletionItem it;
                it.label = xml ? type + QLatin1Char('/') : type;
                it.kind = 7;
                it.detail = tr("resources");
                it.sortText = QStringLiteral("0");
                out << it;
            }
            return out;
        }
        // One entry per name: the default folder's value, every folder in the details panel.
        for (int i = 0; i < items.size();) {
            const AndroidResources::Item &first = items[i];
            int j = i;
            QStringList places;
            while (j < items.size() && items[j].type == first.type && items[j].name == first.name) {
                places << QStringLiteral("- `%1`%2").arg(shortPlace(items[j]), items[j].value.isEmpty() ? QString() : QStringLiteral(": ") + items[j].value);
                ++j;
            }
            const int count = j - i;
            i = j;
            if (first.type != ctx.type || (ctx.xml && !first.name.startsWith(ctx.dotted)))
                continue;
            LspCompletionItem it;
            it.label = ctx.xml ? first.name : AndroidResources::field(first.name);
            if (ctx.xml && !ctx.dotted.isEmpty()) // "@style/Theme." + the rest of the name
                it.filterText = it.insertText = first.name.mid(ctx.dotted.size());
            it.kind = first.type == QLatin1String("color") ? 16 : ctx.xml ? 12 : 5;
            it.detail = first.value.isEmpty() ? first.folder : first.value;
            if (count > 1)
                it.detail += tr(" (+%1)").arg(count - 1);
            it.documentation = QStringLiteral("**R.%1.%2**\n\n%3").arg(first.type, AndroidResources::field(first.name), places.join(QLatin1Char('\n')));
            it.resolved = true;
            out << it;
        }
        return out;
    });
    if (isManifest(path)) { // elements, android: attributes and their values, from the compileSdk platform's data
        auto platform = std::make_shared<QString>();
        auto looked = std::make_shared<bool>(false);
        ed->addLocalCompletions([this, guard, path, platform, looked](const QString &beforeWord) {
            QVector<LspCompletionItem> out;
            if (!guard)
                return out;
            const int upTo = guard->textCursor().block().position() + int(beforeWord.size());
            const AndroidManifestSchema::Where w = AndroidManifestSchema::whereIn(guard->document()->toPlainText().left(upTo));
            if (w.kind == AndroidManifestSchema::Where::None || w.typed.startsWith(QLatin1Char('@')) || w.typed.startsWith(QLatin1Char('?')))
                return out;
            if (!*looked && inAndroidModule(path)) { // once per editor: the SDK and compileSdk of the manifest's module
                *looked = true;
                const QString root = m_projects->root();
                const AndroidProject project = AndroidProject::detect(root);
                const AndroidProject::Module *m = project.moduleOf(path);
                *platform = AndroidManifestSchema::platformDir(AndroidSdk::root(root), m ? m->compileSdk.value : QString());
            }
            auto rest = [&w](LspCompletionItem &it, const QString &full) { // the part after what is typed before the word
                it.label = full;
                if (!w.typed.isEmpty())
                    it.filterText = it.insertText = full.mid(w.typed.size());
            };
            switch (w.kind) {
            case AndroidManifestSchema::Where::Element:
                for (const QString &e : AndroidManifestSchema::children(w.element)) {
                    if (!e.startsWith(w.typed))
                        continue;
                    LspCompletionItem it;
                    rest(it, e);
                    it.kind = 14;
                    it.detail = tr("element");
                    out << it;
                }
                break;
            case AndroidManifestSchema::Where::Attribute:
                for (const AndroidManifestSchema::Attribute &a : AndroidManifestSchema::attributes(*platform, w.element, w.parent)) {
                    if (w.present.contains(a.name))
                        continue;
                    LspCompletionItem it;
                    it.label = QStringLiteral("android:") + a.name;
                    it.filterText = a.name;
                    it.insertText = (w.prefixed ? QString() : QStringLiteral("android:")) + a.name + QStringLiteral("=\"$0\"");
                    it.snippet = true;
                    it.kind = 10;
                    it.detail = a.format;
                    it.documentation = a.doc;
                    if (!a.values.isEmpty())
                        it.documentation += QStringLiteral("\n\n") + (a.flags ? tr("Flags: ") : tr("Values: ")) + a.values.join(QStringLiteral(", "));
                    it.resolved = true;
                    out << it;
                }
                break;
            case AndroidManifestSchema::Where::Value:
                for (const AndroidManifestSchema::Value &v : AndroidManifestSchema::values(*platform, w.element, w.parent, w.attribute)) {
                    if (!v.name.startsWith(w.typed))
                        continue;
                    LspCompletionItem it;
                    rest(it, v.name);
                    it.kind = 12;
                    it.detail = v.detail;
                    it.deprecated = v.deprecated;
                    out << it;
                }
                break;
            default:
                break;
            }
            return out;
        });
    }
    if (inAndroidModule(path)) { // the values after R.string.x / @string/x (requestHints)
        ed->setProperty("qodeResourceHints", true);
        ed->setInlayHintsWanted(true);
    }
    if (xml && !m_lsp->isServed(doc)) // Ctrl+click on @string/x without an XML server
        ed->setDefinitionAvailable([this, doc, path] { return m_lsp->isServed(doc) || inAndroidModule(path); });
    if (xml || path.endsWith(QLatin1String(".kt")))
        QTimer::singleShot(0, ed, [this, doc, guard] {
            if (guard)
                requestColors(doc, guard);
        });
}

bool MainWindow::androidResourceDefinition(CodeEditor *editor, const QString &path, int line, int column)
{
    const bool xml = isResXml(path) || isManifest(path);
    if (!xml && !isKotlinOrJava(path))
        return false;
    const QString text = editor->document()->findBlockByNumber(line).text();
    const AndroidResources::Ref ref = AndroidResources::refAt(text, column, xml);
    if (ref.type.isEmpty()) {
        if (!isManifest(path))
            return false;
        // android:name=".MainActivity" (also targetActivity / parentActivityName): the class, resolved against the namespace.
        static const QRegularExpression re(QStringLiteral("android:(?:name|targetActivity|parentActivityName)\\s*=\\s*\"([\\w.$]+)\""));
        for (auto it = re.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            if (column < m.capturedStart(1) || column > m.capturedEnd(1) || !inAndroidModule(path))
                continue;
            const AndroidProject project = AndroidProject::detect(m_projects->root());
            const AndroidProject::Module *module = project.moduleOf(path);
            if (!module)
                return false;
            QString name = m.captured(1);
            if (name.startsWith(QLatin1Char('.')))
                name = module->effectiveNamespace() + name;
            else if (!name.contains(QLatin1Char('.')))
                name = module->effectiveNamespace() + QLatin1Char('.') + name;
            const QString source = classSource(module->dir, name);
            if (source.isEmpty()) {
                statusBar()->showMessage(tr("%1 is not a class of this module (a library's or the platform's classes are not looked up from the manifest)").arg(name), 5000);
                return true;
            }
            QFile f(source);
            int target = 1;
            if (f.open(QIODevice::ReadOnly)) {
                const QRegularExpression decl(QStringLiteral("\\bclass\\s+") + QRegularExpression::escape(name.section(QLatin1Char('.'), -1).section(QLatin1Char('$'), 0, 0)) + QStringLiteral("\\b"));
                for (int n = 1; !f.atEnd(); ++n)
                    if (decl.match(QString::fromUtf8(f.readLine())).hasMatch()) {
                        target = n;
                        break;
                    }
            }
            m_editors->openFileAt(source, target, 1);
            return true;
        }
        return false;
    }
    if (!inAndroidModule(path))
        return false;
    const QList<AndroidResources::Item> hits = AndroidResources::find(AndroidResources::all(AndroidProject::detect(m_projects->root())), ref.type, ref.name);
    if (hits.isEmpty()) {
        if (!xml) // a library's resource: the server may know it
            return false;
        statusBar()->showMessage(tr("@%1/%2 is not declared in this project's resources (libraries' resources are not read)").arg(ref.type, ref.name), 5000);
        return true;
    }
    auto open = [this](const AndroidResources::Item &i) {
        int col = 1;
        QFile f(i.file);
        if (i.line > 1 && f.open(QIODevice::ReadOnly)) { // on the name="…" of the declaration
            QString lineText;
            for (int n = 1; n <= i.line && !f.atEnd(); ++n)
                lineText = QString::fromUtf8(f.readLine());
            const int at = int(lineText.indexOf(QLatin1Char('"') + i.name + QLatin1Char('"')));
            const int id = int(lineText.indexOf(QStringLiteral("@+id/") + i.name));
            col = (at >= 0 ? at + 1 : id >= 0 ? id + 5 : 0) + 1;
        }
        m_editors->openFileAt(i.file, i.line, col);
    };
    if (hits.size() == 1) {
        open(hits.first());
        return true;
    }
    QMenu menu;
    for (const AndroidResources::Item &i : hits) {
        QString label = shortPlace(i) + QStringLiteral(":%1").arg(i.line);
        if (!i.value.isEmpty())
            label += QStringLiteral("  —  ") + i.value;
        connect(menu.addAction(label), &QAction::triggered, this, [open, i] { open(i); });
    }
    menu.exec(QCursor::pos());
    return true;
}

bool MainWindow::androidColors(Document *doc, CodeEditor *editor)
{
    const QString path = doc->filePath();
    const bool kotlin = path.endsWith(QLatin1String(".kt"));
    if ((!kotlin && !isResXml(path)) || !inAndroidModule(path))
        return false;
    QVector<CodeEditor::ColorSwatch> swatches;
    QVector<LspColor> data;
    for (const AndroidResources::ColorSpan &s : AndroidResources::colorSpans(doc->text(), kotlin)) {
        if (!s.color.isValid())
            continue;
        CodeEditor::ColorSwatch sw;
        sw.startLine = sw.endLine = s.line;
        sw.startColumn = s.start;
        sw.endColumn = s.end;
        sw.color = s.color;
        swatches << sw;
        LspColor c;
        c.startLine = c.endLine = s.line;
        c.startColumn = s.start;
        c.endColumn = s.end;
        c.red = s.color.redF();
        c.green = s.color.greenF();
        c.blue = s.color.blueF();
        c.alpha = s.color.alphaF();
        data << c;
    }
    editor->setProperty("qodeAndroidColors", true);
    m_colorData.insert(editor, data);
    editor->setColorSwatches(swatches);
    return true;
}

bool MainWindow::androidPickColor(CodeEditor *editor, int index)
{
    if (!editor->property("qodeAndroidColors").toBool())
        return false;
    const QVector<LspColor> data = m_colorData.value(editor);
    const QTextCursor range = editor->swatchRange(index);
    if (index < 0 || index >= data.size() || range.isNull())
        return true;
    const LspColor &c = data.at(index);
    const QColor initial = QColor::fromRgbF(float(c.red), float(c.green), float(c.blue), float(c.alpha));
    const QColor picked = QColorDialog::getColor(initial, this, tr("Pick a Color"), QColorDialog::ShowAlphaChannel);
    if (picked.isValid())
        editor->replaceSwatch(index, AndroidResources::colorText(range.selectedText(), picked));
    return true;
}

QString MainWindow::androidVectorSvg(const QString &path, const QString &text, QString *error) const
{
    QList<AndroidResources::Item> items;
    if (inAndroidModule(path))
        items = AndroidResources::all(AndroidProject::detect(m_projects->root()));
    return AndroidResources::vectorToSvg(text, [&items](const QString &value) { return AndroidResources::resolveColor(items, value); }, error);
}
