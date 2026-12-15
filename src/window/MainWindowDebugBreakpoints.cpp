// MainWindow's breakpoint extras: a breakpoint's condition, hit count and log message (the gutter's right-click menu),
// the JVM's exception breakpoints (their dialog), and keeping both with the project (SettingsManager::breakpointExtras,
// beside the plain "breakpoints" line list so older project files still load).
#include "MainWindow.h"

#include "debug/DebugAdapters.h"
#include "debug/DebugSession.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QStatusBar>
#include <QVBoxLayout>

namespace {
QString exceptionLabel(const DebugExceptionBreakpoint &e)
{
    QStringList when;
    if (e.caught)
        when << QObject::tr("caught");
    if (e.uncaught)
        when << QObject::tr("uncaught");
    return QStringLiteral("%1  (%2)").arg(e.className, when.join(QStringLiteral(", ")));
}
} // namespace

void MainWindow::loadBreakpointExtras()
{
    m_breakpointOptions.clear();
    const QJsonObject extras = SettingsManager::instance().breakpointExtras();
    const QJsonObject options = extras.value(QStringLiteral("options")).toObject();
    for (auto file = options.begin(); file != options.end(); ++file) {
        QHash<int, QVariantMap> lines;
        const QJsonObject o = file.value().toObject();
        for (auto l = o.begin(); l != o.end(); ++l)
            if (m_breakpoints.value(file.key()).contains(l.key().toInt()))
                lines.insert(l.key().toInt(), l.value().toObject().toVariantMap());
        if (!lines.isEmpty())
            m_breakpointOptions.insert(file.key(), lines);
    }
    QList<DebugExceptionBreakpoint> exceptions;
    for (const QJsonValue &v : extras.value(QStringLiteral("exceptions")).toArray()) {
        const QJsonObject o = v.toObject();
        DebugExceptionBreakpoint e;
        e.className = o.value(QStringLiteral("class")).toString();
        e.caught = o.value(QStringLiteral("caught")).toBool(true);
        e.uncaught = o.value(QStringLiteral("uncaught")).toBool(true);
        if (!e.className.isEmpty())
            exceptions << e;
    }
    m_exceptionBreakpoints = exceptions;
    m_debug->setExceptionBreakpoints(exceptions);
}

void MainWindow::saveBreakpointExtras()
{
    if (!m_projects->hasProject())
        return;
    QJsonObject options;
    for (auto file = m_breakpointOptions.begin(); file != m_breakpointOptions.end();) {
        QJsonObject lines;
        const QList<int> &bps = m_breakpoints.value(file.key());
        for (auto l = file.value().constBegin(); l != file.value().constEnd(); ++l)
            if (bps.contains(l.key()) && !l.value().isEmpty())
                lines.insert(QString::number(l.key()), QJsonObject::fromVariantMap(l.value()));
        if (lines.isEmpty()) {
            file = m_breakpointOptions.erase(file);
            continue;
        }
        options.insert(file.key(), lines);
        ++file;
    }
    QJsonArray exceptions;
    for (const DebugExceptionBreakpoint &e : std::as_const(m_exceptionBreakpoints))
        exceptions.append(QJsonObject{{"class", e.className}, {"caught", e.caught}, {"uncaught", e.uncaught}});
    SettingsManager::instance().setBreakpointExtras(QJsonObject{{"options", options}, {"exceptions", exceptions}});
}

void MainWindow::setBreakpointOptions(const QString &path, int line, const QVariantMap &options)
{
    QList<int> lines = m_breakpoints.value(path);
    if (!lines.contains(line)) {
        lines.append(line);
        std::sort(lines.begin(), lines.end());
        m_breakpoints.insert(path, lines);
    }
    QVariantMap clean;
    for (auto it = options.constBegin(); it != options.constEnd(); ++it)
        if (it.key() == QLatin1String("hitCount") ? it.value().toInt() > 0 : !it.value().toString().trimmed().isEmpty())
            clean.insert(it.key(), it.key() == QLatin1String("hitCount") ? QVariant(it.value().toInt()) : QVariant(it.value().toString().trimmed()));
    if (clean.isEmpty())
        m_breakpointOptions[path].remove(line);
    else
        m_breakpointOptions[path].insert(line, clean);
    if (Document *d = m_editors->documentForPath(path))
        if (CodeEditor *ed = m_editors->editorFor(d)) {
            ed->setBreakpoints(lines);
            ed->setBreakpointOptions(m_breakpointOptions.value(path));
        }
    breakpointsEdited(nullptr, nullptr); // saved, the panel's list, a running session
}

void MainWindow::editBreakpointOption(const QString &path, int line, const QString &key)
{
    QVariantMap options = m_breakpointOptions.value(path).value(line);
    const bool jvm = DebugAdapters::languageOf(path) == QLatin1String("jvm");
    bool ok = false;
    if (key == QLatin1String("hitCount")) {
        const int n = QInputDialog::getInt(this, tr("Hit Count"),
                                           tr("Stop only at this hit of line %1 (0 = every hit):").arg(line + 1),
                                           options.value(key).toInt(), 0, 1000000, 1, &ok);
        if (!ok)
            return;
        options.insert(key, n);
    } else {
        const bool condition = key == QLatin1String("condition");
        const QString hint = condition
            ? (jvm ? tr("Stop at line %1 only when this is true.\nNames, fields (a.b), elements (a[0]) and calls without arguments, "
                        "compared with == != < <= > >=, joined with && || and !.\nEach hit is a round trip to the program: in a hot "
                        "loop, a hit count is faster.").arg(line + 1)
                   : tr("Stop at line %1 only when this expression (in the program's language) is true.").arg(line + 1))
            : tr("Print this at line %1 instead of stopping; {expression} is replaced by its value.\nExample: i = {i}, total = {total}").arg(line + 1);
        const QString text = QInputDialog::getText(this, condition ? tr("Breakpoint Condition") : tr("Log Message"), hint, QLineEdit::Normal,
                                                   options.value(key).toString(), &ok);
        if (!ok)
            return;
        options.insert(key, text.trimmed());
    }
    setBreakpointOptions(path, line, options);
    if (m_debug->isActive() && DebugAdapters::languageOf(path) != m_debugLanguage)
        statusBar()->showMessage(tr("Applies when this file's program is debugged"), 4000);
}

void MainWindow::showBreakpointMenu(const QString &path, int line, const QPoint &globalPos)
{
    const bool has = m_breakpoints.value(path).contains(line);
    const QVariantMap options = m_breakpointOptions.value(path).value(line);
    QMenu menu(this);
    if (!has)
        menu.addAction(tr("Add Breakpoint"), this, [this, path, line] { setBreakpointOptions(path, line, {}); });
    menu.addAction(has ? tr("Condition…") : tr("Add Conditional Breakpoint…"), this, [this, path, line] { editBreakpointOption(path, line, QStringLiteral("condition")); });
    menu.addAction(has ? tr("Hit Count…") : tr("Add Breakpoint with Hit Count…"), this, [this, path, line] { editBreakpointOption(path, line, QStringLiteral("hitCount")); });
    menu.addAction(has ? tr("Log Message…") : tr("Add Logpoint…"), this, [this, path, line] { editBreakpointOption(path, line, QStringLiteral("log")); });
    if (!options.isEmpty())
        menu.addAction(tr("Make Plain Breakpoint"), this, [this, path, line] { setBreakpointOptions(path, line, {}); });
    if (has)
        menu.addAction(tr("Remove Breakpoint"), this, [this, path, line] {
            m_breakpointOptions[path].remove(line);
            setBreakpointLines(path, [&] {
                QList<int> l = m_breakpoints.value(path);
                l.removeAll(line);
                return l;
            }());
        });
    if (DebugAdapters::languageOf(path) == QLatin1String("jvm")) {
        menu.addSeparator();
        menu.addAction(tr("Exception Breakpoints…"), this, &MainWindow::editExceptionBreakpoints);
    }
    menu.exec(globalPos);
}

void MainWindow::setExceptionBreakpoints(const QList<DebugExceptionBreakpoint> &list)
{
    m_exceptionBreakpoints = list;
    m_debug->setExceptionBreakpoints(list); // a running JVM session gets them now, the next one at its start
    saveBreakpointExtras();
}

void MainWindow::editExceptionBreakpoints()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Exception Breakpoints"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *intro = new QLabel(tr("The JVM debugger stops when one of these exceptions (or a subclass) is thrown."), &dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto *list = new QListWidget(&dialog);
    QList<DebugExceptionBreakpoint> items = m_exceptionBreakpoints;
    auto refill = [&] {
        list->clear();
        for (const DebugExceptionBreakpoint &e : std::as_const(items))
            list->addItem(exceptionLabel(e));
    };
    refill();
    layout->addWidget(list, 1);
    auto *row = new QHBoxLayout;
    auto *name = new QLineEdit(&dialog);
    name->setPlaceholderText(tr("java.lang.IllegalStateException"));
    auto *caught = new QCheckBox(tr("Caught"), &dialog);
    auto *uncaught = new QCheckBox(tr("Uncaught"), &dialog);
    caught->setChecked(true);
    uncaught->setChecked(true);
    auto *add = new QPushButton(tr("Add"), &dialog);
    auto *remove = new QPushButton(tr("Remove"), &dialog);
    add->setAutoDefault(false);
    remove->setAutoDefault(false);
    row->addWidget(name, 1);
    row->addWidget(caught);
    row->addWidget(uncaught);
    row->addWidget(add);
    row->addWidget(remove);
    layout->addLayout(row);
    auto addOne = [&] {
        QString cls = name->text().trimmed();
        if (cls.isEmpty() || (!caught->isChecked() && !uncaught->isChecked()))
            return;
        if (!cls.contains(QLatin1Char('.')))
            cls.prepend(QStringLiteral("java.lang.")); // IllegalStateException, Kotlin's names for java.lang's classes
        items.erase(std::remove_if(items.begin(), items.end(), [&](const DebugExceptionBreakpoint &e) { return e.className == cls; }), items.end());
        DebugExceptionBreakpoint e;
        e.className = cls;
        e.caught = caught->isChecked();
        e.uncaught = uncaught->isChecked();
        items << e;
        name->clear();
        refill();
    };
    connect(add, &QPushButton::clicked, &dialog, addOne);
    connect(name, &QLineEdit::returnPressed, &dialog, addOne);
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        const int r = list->currentRow();
        if (r >= 0 && r < items.size()) {
            items.removeAt(r);
            refill();
        }
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    // Enter in the class field adds it; it must not close the dialog.
    buttons->button(QDialogButtonBox::Ok)->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Ok)->setDefault(false);
    dialog.resize(560, 320);
    if (dialog.exec() == QDialog::Accepted)
        setExceptionBreakpoints(items);
}
