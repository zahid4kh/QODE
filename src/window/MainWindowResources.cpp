// Android resources as things to look at and change: the writer every resource editor goes through (values files edited
// in place, the open document's undo kept) and the Resources section of the left panel.
#include "MainWindow.h"

#include "SideSections.h"
#include "android/AndroidProject.h"
#include "android/AndroidResources.h"
#include "android/DrawableGallery.h"
#include "android/DrawableImport.h"
#include "android/LauncherIconDialog.h"
#include "android/NewResourceDialog.h"
#include "android/ResourceBrowser.h"
#include "android/ResourceXml.h"
#include "android/ValuesTable.h"
#include "ai/AiEnv.h"
#include "ai/AiModels.h"
#include "ai/InlineClient.h"
#include "dialogs/FileDialogs.h"
#include "explorer/ProjectExplorer.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "filesystem/FileManager.h"
#include "history/LocalHistory.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTextCursor>
#include <QTextDocument>

#include <memory>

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
    connect(m_resBrowser, &ResourceBrowser::addRequested, this, [this](const QString &kind, const QString &module) {
        if (kind == QLatin1String("svg") || kind == QLatin1String("picture") || kind == QLatin1String("launcher"))
            importAndroidDrawable(kind, module);
        else
            addAndroidResource(kind, module);
    });
    connect(m_resBrowser, &ResourceBrowser::galleryRequested, this, &MainWindow::showDrawableGallery);
    connect(m_resBrowser, &ResourceBrowser::deleteRequested, this, &MainWindow::deleteAndroidResources);
    connect(m_resBrowser, &ResourceBrowser::tableRequested, this, [this](const QString &type, const QString &module) {
        openValuesTable(type == QLatin1String("plurals") ? QStringLiteral("string") : type, module);
    });
    connect(m_resBrowser, &ResourceBrowser::usagesRequested, this, &MainWindow::findAndroidResourceUsages);
    connect(m_resBrowser, &ResourceBrowser::renameRequested, this, &MainWindow::renameAndroidResource);
    m_renameResource = [this](const QString &type, const QString &name) { renameAndroidResource(type, name); };
    setupValuesTables();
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

// ---- Values files as tables ----

namespace {

// <res>/values*/<file>.xml: the res folder, else "".
QString valuesResDir(const QString &path)
{
    if (!path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        return {};
    const QFileInfo fi(path);
    const QString folder = fi.absoluteDir().dirName();
    if (folder != QLatin1String("values") && !folder.startsWith(QLatin1String("values-")))
        return {};
    QDir res = fi.absoluteDir();
    res.cdUp();
    return res.dirName() == QLatin1String("res") ? res.absolutePath() : QString();
}

} // namespace

bool MainWindow::valuesTableMode(const Document *doc, int *mode)
{
    if (!doc || doc->isUntitled() || valuesResDir(doc->filePath()).isEmpty() || !inAndroidModule(doc->filePath()))
        return false;
    // Parsed once per revision of the text (the editor asks on every caret move).
    const int revision = CodeEditor::textRevision(doc->textDocument());
    auto it = m_valuesModes.find(doc);
    if (it == m_valuesModes.end() || it->revision != revision) {
        ValuesTable::Mode m = ValuesTable::Mode::Strings;
        bool ok = ValuesTable::modeOf(doc->text(), &m);
        if (!ok && QFileInfo(doc->filePath()).fileName() == QLatin1String("strings.xml") && ResourceXml::parse(doc->text()).valid)
            ok = true; // an empty strings file (a language just added)
        if (it == m_valuesModes.end()) {
            it = m_valuesModes.insert(doc, {});
            connect(doc, &QObject::destroyed, this, [this, doc] { m_valuesModes.remove(doc); });
        }
        it->revision = revision;
        it->mode = ok ? int(m) : -1;
    }
    if (mode)
        *mode = it->mode;
    return it->mode >= 0;
}

void MainWindow::setupValuesTables()
{
    m_editors->setTableProvider([this](const Document *doc) { return valuesTableMode(doc, nullptr); },
                                [this](Document *doc, QWidget *parent) -> QWidget * {
                                    int mode = -1;
                                    if (!valuesTableMode(doc, &mode))
                                        return nullptr;
                                    const QString resDir = valuesResDir(doc->filePath());
                                    QDir moduleDir(resDir);
                                    moduleDir.cdUp(); // src/<set>
                                    moduleDir.cdUp(); // src
                                    moduleDir.cdUp(); // the module
                                    const QString module = moduleDir.absolutePath();
                                    ValuesTable::Hooks hooks;
                                    hooks.text = [this](const QString &path) { return resourceText(path); };
                                    hooks.apply = [this](const QString &path, const QList<ResourceXml::Edit> &edits, QString *error) {
                                        const bool ok = applyResourceEdits(path, edits, error);
                                        if (m_resBrowser)
                                            m_resBrowser->refresh();
                                        return ok;
                                    };
                                    hooks.open = [this](const QString &file, int line, const QString &name) { openResourceDeclaration(file, line, name); };
                                    hooks.color = [this](const QString &value) {
                                        return AndroidResources::resolveColor(AndroidResources::all(AndroidProject::detect(m_projects->root())), value);
                                    };
                                    hooks.add = [this, module](const QString &type) { addAndroidResource(type, module); };
                                    if (m_renameResource)
                                        hooks.rename = m_renameResource;
                                    // Translate Missing: the inline edit's model, one request without tools.
                                    hooks.translator = [this]() -> QString {
                                        const QString model = SettingsManager::instance().inlineModel();
                                        if (AiEnv::apiKey(AiEnv::providerForModel(model), m_projects->root()).isEmpty())
                                            return {};
                                        return AiModels::label(model);
                                    };
                                    hooks.translate = [this](const QString &system, const QString &prompt,
                                                             std::function<void(const QString &, const QString &)> done) {
                                        translateStrings(system, prompt, std::move(done));
                                    };
                                    const QString resKey = QDir(m_projects->root()).relativeFilePath(resDir);
                                    hooks.review = [resKey](const QString &folder) {
                                        QStringList names;
                                        const QJsonArray a = SettingsManager::instance().stringsReview().value(resKey).toObject().value(folder).toArray();
                                        for (const QJsonValue &v : a)
                                            names << v.toString();
                                        return names;
                                    };
                                    hooks.setReview = [resKey](const QString &folder, const QStringList &names) {
                                        QJsonObject all = SettingsManager::instance().stringsReview();
                                        QJsonObject dir = all.value(resKey).toObject();
                                        if (names.isEmpty())
                                            dir.remove(folder);
                                        else
                                            dir.insert(folder, QJsonArray::fromStringList(names));
                                        if (dir.isEmpty())
                                            all.remove(resKey);
                                        else
                                            all.insert(resKey, dir);
                                        if (all != SettingsManager::instance().stringsReview())
                                            SettingsManager::instance().setStringsReview(all);
                                    };
                                    return new ValuesTable(ValuesTable::Mode(mode), resDir, hooks, parent);
                                });
}

void MainWindow::openValuesTable(const QString &type, const QString &moduleDir, const QString &select)
{
    const QString resDir = androidResDir(moduleDir);
    if (resDir.isEmpty())
        return;
    // The type's usual file in the default folder, else any default file that holds the type.
    const QString usual = resDir + QStringLiteral("/values/") + NewResourceDialog::defaultFile(type);
    QString file = QFileInfo::exists(usual) ? usual : QString();
    if (file.isEmpty())
        for (const QFileInfo &fi : QDir(resDir + QStringLiteral("/values")).entryInfoList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name)) {
            const ResourceXml::File f = ResourceXml::parse(resourceText(fi.absoluteFilePath()));
            for (const ResourceXml::Entry &e : f.entries)
                if (e.type == type || (type == QLatin1String("string") && e.type == QLatin1String("plurals"))) {
                    file = fi.absoluteFilePath();
                    break;
                }
            if (!file.isEmpty())
                break;
        }
    if (file.isEmpty()) {
        if (type != QLatin1String("string")) {
            statusBar()->showMessage(tr("This module has no %1 resources yet: add one with + in Resources").arg(type == QLatin1String("color") ? tr("colour") : tr("dimension")), 6000);
            return;
        }
        QString error;
        if (!applyResourceEdits(usual, {{0, 0, ResourceXml::newFile({})}}, &error)) {
            QMessageBox::warning(this, tr("Strings and Translations"), error);
            return;
        }
        file = usual;
    }
    if (!m_editors->openFile(file))
        return;
    if (auto *table = qobject_cast<ValuesTable *>(m_editors->showTableView(m_editors->documentForPath(file))); table && !select.isEmpty())
        table->select(select);
}

// ---- Drawables: the gallery and imports ----

void MainWindow::showDrawableGallery(const QString &moduleDir)
{
    if (!m_gallery) {
        m_gallery = new DrawableGallery(this);
        m_gallery->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_gallery, &DrawableGallery::openRequested, this, [this](const QString &file) { m_editors->openFile(file); });
        connect(m_gallery, &DrawableGallery::revealRequested, this, [this](const QString &file) {
            m_explorerAct->setChecked(true);
            m_side->setExpanded(0, true);
            m_explorer->revealPaths({file});
        });
        connect(m_gallery, &DrawableGallery::importRequested, this, [this, moduleDir](const QString &kind) { importAndroidDrawable(kind, moduleDir); });
    }
    m_gallery->setItems(AndroidResources::all(AndroidProject::detect(m_projects->root())));
    m_gallery->show();
    m_gallery->raise();
    m_gallery->activateWindow();
}

void MainWindow::importAndroidDrawable(const QString &kind, const QString &moduleDir)
{
    const QString resDir = androidResDir(moduleDir);
    if (resDir.isEmpty())
        return;
    QWidget *owner = m_gallery && m_gallery->isVisible() ? static_cast<QWidget *>(m_gallery) : this;
    const QList<AndroidResources::Item> items = AndroidResources::all(AndroidProject::detect(m_projects->root()));
    QStringList failed;
    auto writeBytes = [&failed](const QString &path, const QByteArray &bytes) {
        QString error;
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !FileManager::writeFile(path, bytes, &error))
            failed << (error.isEmpty() ? QDir::toNativeSeparators(path) : error);
    };
    auto writeText = [this, &failed](const QString &path, const QString &text) { // whole file, through the writer (undo / history)
        QString error;
        if (!applyResourceEdits(path, {{0, int(resourceText(path).size()), text}}, &error))
            failed << (error.isEmpty() ? QDir::toNativeSeparators(path) : error);
    };
    QString done;
    QString selectType = QStringLiteral("drawable"), selectName;
    // The file first (cancelling it cancels the import), then the dialog with it loaded.
    QString source;
    if (kind == QLatin1String("svg"))
        source = FileDialogs::getOpenFileName(owner, tr("Choose an SVG File"), QDir::homePath(), tr("SVG files (*.svg)"));
    else if (kind == QLatin1String("picture"))
        source = FileDialogs::getOpenFileName(owner, tr("Choose a Picture"), QDir::homePath(), tr("Pictures (*.png *.jpg *.jpeg *.webp *.gif *.bmp)"));
    else if (kind == QLatin1String("launcher"))
        source = FileDialogs::getOpenFileName(owner, tr("Choose a Picture for the Launcher Icon"), QDir::homePath(), tr("Pictures (*.png *.jpg *.jpeg *.webp *.svg)"));
    if (source.isEmpty())
        return;
    if (kind == QLatin1String("svg")) {
        VectorImportDialog dlg(resDir, items, owner);
        dlg.setSource(source);
        if (dlg.exec() != QDialog::Accepted)
            return;
        writeText(dlg.file(), dlg.xml());
        selectName = dlg.name();
        done = tr("Added R.drawable.%1").arg(dlg.name());
    } else if (kind == QLatin1String("picture")) {
        PictureImportDialog dlg(resDir, items, owner);
        dlg.setSource(source);
        if (dlg.exec() != QDialog::Accepted)
            return;
        const auto outputs = dlg.outputs();
        for (const auto &o : outputs)
            writeBytes(o.first, o.second);
        selectName = dlg.name();
        done = tr("Added R.drawable.%1 (%n file(s))", nullptr, int(outputs.size())).arg(dlg.name());
    } else if (kind == QLatin1String("launcher")) {
        // The icon the manifest names (android:icon="@mipmap/ic_launcher").
        QString name = QStringLiteral("ic_launcher");
        const QString manifest = QFileInfo(resDir).absolutePath() + QStringLiteral("/AndroidManifest.xml");
        static const QRegularExpression iconRe(QStringLiteral("android:icon\\s*=\\s*\"@mipmap/(\\w+)\""));
        if (const QRegularExpressionMatch m = iconRe.match(resourceText(manifest)); m.hasMatch())
            name = m.captured(1);
        LauncherIconDialog dlg(resDir, name, owner);
        dlg.setSource(source);
        if (dlg.exec() != QDialog::Accepted)
            return;
        const LauncherIconDialog::Output o = dlg.output();
        for (const QString &old : o.remove) {
            m_editors->closeDocumentsUnder(old);
            QString error;
            if (!FileManager::removePath(old, &error))
                failed << error;
        }
        for (const auto &p : o.pictures)
            writeBytes(p.first, p.second);
        for (const auto &x : o.xml)
            writeText(x.first, x.second);
        if (!o.colorName.isEmpty()) { // the background colour: changed where it is declared, else values/<name>.xml
            const QString value = o.color.name(QColor::HexRgb).toUpper();
            const QList<AndroidResources::Item> existing = AndroidResources::find(items, QStringLiteral("color"), o.colorName);
            QString file;
            for (const AndroidResources::Item &i : existing)
                if (i.folder == QLatin1String("values"))
                    file = i.file;
            if (file.isEmpty())
                file = resDir + QStringLiteral("/values/") + o.colorName + QStringLiteral(".xml");
            const QString text = resourceText(file);
            const ResourceXml::File f = ResourceXml::parse(text);
            QList<ResourceXml::Edit> edits;
            if (const ResourceXml::Entry *e = f.find(QStringLiteral("color"), o.colorName))
                edits = ResourceXml::setInner(text, *e, value);
            else if (f.valid)
                edits = ResourceXml::add(text, f, QStringLiteral("color"), ResourceXml::element(QStringLiteral("color"), o.colorName, value));
            else if (text.trimmed().isEmpty())
                edits = {{0, int(text.size()), ResourceXml::newFile({ResourceXml::element(QStringLiteral("color"), o.colorName, value)})}};
            QString error;
            if (!edits.isEmpty() && !applyResourceEdits(file, edits, &error))
                failed << error;
        }
        selectType = QStringLiteral("mipmap");
        selectName = name;
        done = tr("Wrote the launcher icon %1 (%n file(s))", nullptr, int(o.pictures.size() + o.xml.size())).arg(name);
    } else {
        return;
    }
    AndroidResources::invalidate(m_projects->root());
    if (m_resBrowser)
        m_resBrowser->refresh();
    if (m_gallery) {
        m_gallery->setItems(AndroidResources::all(AndroidProject::detect(m_projects->root())));
        m_gallery->select(selectType, selectName);
    }
    if (!failed.isEmpty())
        QMessageBox::warning(owner, tr("Resources"), tr("Not everything was written:\n%1").arg(failed.join(QLatin1Char('\n'))));
    else
        statusBar()->showMessage(done, 6000);
}

// One request to the inline edit's model (Gemini or Claude, no tools) for the strings table's Translate Missing; the
// whole reply goes to `done`.
void MainWindow::translateStrings(const QString &system, const QString &prompt, std::function<void(const QString &, const QString &)> done)
{
    const QString model = SettingsManager::instance().inlineModel();
    const AiEnv::Provider provider = AiEnv::providerForModel(model);
    const QString key = AiEnv::apiKey(provider, m_projects->root());
    if (key.isEmpty()) {
        done(QString(), tr("no %1 API key (add one in the QODE chat, or set %2)").arg(AiEnv::providerName(provider), AiEnv::keyVariable(provider)));
        return;
    }
    auto *client = new InlineClient(this);
    auto text = std::make_shared<QString>();
    connect(client, &InlineClient::textDelta, client, [text](const QString &delta) { *text += delta; });
    connect(client, &InlineClient::retrying, this, [this](const QString &reason, int seconds) {
        statusBar()->showMessage(tr("Translate Missing: %1, trying again in %2 s").arg(reason).arg(seconds), seconds * 1000);
    });
    connect(client, &InlineClient::finished, this, [client, text, done = std::move(done)](bool ok, const QString &error, const QString &note) {
        client->deleteLater();
        done(*text, ok ? note : error);
    });
    client->start(key, model, system, QJsonArray{QJsonObject{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text", prompt}}}}}});
}
