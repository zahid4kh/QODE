// MainWindow's native debugging: C, C++ and Rust programs through a debug adapter (GDB 14+ or lldb-dap, see
// debug/DebugAdapters). Debug finds the program (Cargo's binary, the one remembered for the project, or asks with the
// Debug Program dialog) and starts it with DebugSession::startDap; the panel, gutter and chat tools are the JVM
// debugger's. See dev-docs/debug.md.
#include "MainWindow.h"

#include "android/AndroidAppDebug.h"
#include "debug/DebugAdapters.h"
#include "debug/DebugPanel.h"
#include "debug/DebugSession.h"
#include "dialogs/FileDialogs.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "jvm/JvmTools.h"
#include "platform/Platform.h"
#include "project/CargoProject.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QVBoxLayout>

#include <utility>

namespace {
// Arguments as one line for the dialog (and back with QProcess::splitCommand).
QString joinArgs(const QStringList &args)
{
    QStringList out;
    for (const QString &a : args) {
        if (!a.isEmpty() && !a.contains(QLatin1Char(' ')) && !a.contains(QLatin1Char('"')) && !a.contains(QLatin1Char('\t')))
            out << a;
        else
            out << QLatin1Char('"') + QString(a).replace(QLatin1Char('"'), QStringLiteral("\"\"\"")) + QLatin1Char('"');
    }
    return out.join(QLatin1Char(' '));
}

QString tail(const QString &text, int lines)
{
    const QStringList all = text.split(QLatin1Char('\n'));
    return all.mid(qMax(0, int(all.size()) - lines)).join(QLatin1Char('\n')).trimmed();
}
} // namespace

bool MainWindow::nativeDebugContext(const QString &path) const
{
    if (DebugAdapters::languageOf(path) == QLatin1String("native"))
        return true;
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    return DebugAdapters::isNativeProject(root) && !JvmTools::isJvmBuild(root);
}

void MainWindow::debugNative(const QString &file, NativeDebugRequest &req)
{
    const DebugAdapters::Found adapter = DebugAdapters::native();
    if (!adapter.ok()) {
        const QString why = !adapter.problem.isEmpty() ? adapter.problem
                                                       : tr("No debugger for native programs was found: QODE uses GDB 14 or newer, or lldb-dap.");
        if (req.interactive) {
            QMessageBox box(QMessageBox::Warning, tr("Debug"), why, QMessageBox::Ok, this);
            box.setInformativeText(tr("To get one: %1").arg(adapter.install));
            box.setTextInteractionFlags(Qt::TextSelectableByMouse);
            box.exec();
        }
        req.error = QStringLiteral("%1 To get one: %2").arg(why, adapter.install);
        return;
    }
    if (m_debug->isActive() || m_debugBuild) {
        if (req.interactive) {
            const auto answer = QMessageBox::question(this, tr("Debug"), tr("A debug session is running. Stop it and start a new one?"));
            if (answer != QMessageBox::Yes)
                return;
        }
        if (m_debugBuild) {
            Platform::killTree(m_debugBuild);
            m_debugBuild->deleteLater();
            m_debugBuild = nullptr;
        }
        if (m_debug->isActive())
            m_debug->stop(true);
    }

    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    const bool cargo = !root.isEmpty() && QFileInfo::exists(root + QStringLiteral("/Cargo.toml"));
    const QDir base(root.isEmpty() ? QFileInfo(file).absolutePath() : root);
    QJsonObject saved = SettingsManager::instance().debugProgram();
    QString program = req.program;
    QStringList args = req.args;
    QString cwd;
    if (!program.isEmpty()) {
        program = base.absoluteFilePath(program);
        saved = QJsonObject{{"program", Platform::isUnder(program, root) ? base.relativeFilePath(program) : program}, {"args", joinArgs(args)}};
        SettingsManager::instance().setDebugProgram(saved);
    } else if (!req.choose) {
        const QString p = saved.value("program").toString();
        if (!p.isEmpty() && QFileInfo(base.absoluteFilePath(p)).isFile())
            program = base.absoluteFilePath(p);
        if (args.isEmpty() && (!program.isEmpty() || cargo))
            args = QProcess::splitCommand(saved.value("args").toString());
        if (!saved.value("cwd").toString().isEmpty())
            cwd = base.absoluteFilePath(saved.value("cwd").toString());
    }
    if (req.choose || (program.isEmpty() && !cargo)) {
        if (!req.interactive) {
            const QStringList found = DebugAdapters::programCandidates(root, file);
            QStringList shown;
            for (const QString &f : found)
                shown << (Platform::isUnder(f, root) ? base.relativeFilePath(f) : f);
            req.error = found.isEmpty()
                            ? QStringLiteral("no program to debug was found: build it with debug information (-g) and pass program")
                            : QStringLiteral("pass program: the executable to debug (built with -g). Found: %1").arg(shown.join(QStringLiteral(", ")));
            return;
        }
        QJsonObject choice;
        if (!askDebugProgram(file, cargo, &choice))
            return;
        SettingsManager::instance().setDebugProgram(choice);
        const QString p = choice.value("program").toString();
        program = p.isEmpty() ? QString() : base.absoluteFilePath(p);
        args = QProcess::splitCommand(choice.value("args").toString());
        cwd = choice.value("cwd").toString().isEmpty() ? QString() : base.absoluteFilePath(choice.value("cwd").toString());
    }
    if (cwd.isEmpty())
        cwd = root.isEmpty() ? QFileInfo(program.isEmpty() ? file : program).absolutePath() : root;
    if (!m_editors->saveAll())
        return;
    if (program.isEmpty()) { // Cargo builds the binary first
        buildCargoForDebug(root, args, cwd, req.interactive);
        return;
    }
    if (!QFileInfo(program).isFile()) {
        req.error = QStringLiteral("%1 does not exist: build it first").arg(program);
        if (req.interactive)
            QMessageBox::warning(this, tr("Debug"), tr("%1 does not exist: build the program first.").arg(program));
        return;
    }
    if (req.interactive) {
        // A program older than the sources it is debugged in: its lines may not match what the editor shows.
        const QDateTime built = QFileInfo(program).lastModified();
        QStringList sources{file};
        for (auto it = m_breakpoints.constBegin(); it != m_breakpoints.constEnd(); ++it)
            sources << it.key();
        for (Document *d : m_editors->documents())
            sources << d->filePath();
        QString newer;
        for (const QString &s : std::as_const(sources))
            if (DebugAdapters::languageOf(s) == QLatin1String("native") && QFileInfo(s).lastModified() > built
                && (root.isEmpty() || Platform::isUnder(s, root))) {
                newer = s;
                break;
            }
        if (!newer.isEmpty()) {
            QMessageBox box(QMessageBox::Question, tr("Debug"),
                            tr("%1 changed after %2 was built: the program's lines may not match the editor. Build it first?")
                                .arg(QFileInfo(newer).fileName(), QFileInfo(program).fileName()),
                            QMessageBox::NoButton, this);
            QPushButton *anyway = box.addButton(tr("Debug Anyway"), QMessageBox::AcceptRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(anyway);
            box.exec();
            if (box.clickedButton() != anyway)
                return;
        }
    }
    startNativeDap(program, args, cwd);
}

bool MainWindow::askDebugProgram(const QString &file, bool cargo, QJsonObject *choice)
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    const QDir base(root.isEmpty() ? QFileInfo(file).absolutePath() : root);
    const QJsonObject saved = SettingsManager::instance().debugProgram();
    const Theme t = Theme::byName(SettingsManager::instance().theme());

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Debug Program"));
    auto *layout = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout;
    auto *program = new QComboBox(&dlg);
    program->setEditable(true);
    program->setInsertPolicy(QComboBox::NoInsert);
    program->setMinimumWidth(420);
    const auto shown = [&](const QString &abs) { return Platform::isUnder(abs, root) ? base.relativeFilePath(abs) : abs; };
    const QString savedProgram = saved.value("program").toString();
    if (cargo)
        program->addItem(QString());
    if (!savedProgram.isEmpty())
        program->addItem(savedProgram);
    for (const QString &c : DebugAdapters::programCandidates(root, file))
        if (program->findText(shown(c)) < 0)
            program->addItem(shown(c));
    program->setCurrentIndex(cargo && savedProgram.isEmpty() ? 0 : qMin(cargo ? 1 : 0, program->count() - 1));
    if (program->lineEdit())
        program->lineEdit()->setPlaceholderText(cargo ? tr("empty: build with cargo and debug its binary") : tr("the executable to debug"));
    auto *browse = new QPushButton(tr("Browse…"), &dlg);
    connect(browse, &QPushButton::clicked, &dlg, [&, program] {
        const QString start = program->currentText().isEmpty() ? base.path() : QFileInfo(base.absoluteFilePath(program->currentText())).absolutePath();
        const QString picked = FileDialogs::getOpenFileName(&dlg, tr("Program to Debug"), start);
        if (!picked.isEmpty())
            program->setEditText(shown(picked));
    });
    auto *programRow = new QHBoxLayout;
    programRow->addWidget(program, 1);
    programRow->addWidget(browse);
    form->addRow(tr("Program:"), programRow);
    auto *args = new QLineEdit(saved.value("args").toString(), &dlg);
    args->setPlaceholderText(tr("arguments (quote ones with spaces)"));
    form->addRow(tr("Arguments:"), args);
    auto *cwd = new QLineEdit(saved.value("cwd").toString(), &dlg);
    cwd->setPlaceholderText(root.isEmpty() ? tr("the program's folder") : tr("the project folder"));
    auto *cwdBrowse = new QPushButton(tr("Browse…"), &dlg);
    connect(cwdBrowse, &QPushButton::clicked, &dlg, [&, cwd] {
        const QString picked = FileDialogs::getExistingDirectory(&dlg, tr("Working Folder"), cwd->text().isEmpty() ? base.path() : base.absoluteFilePath(cwd->text()));
        if (!picked.isEmpty())
            cwd->setText(shown(picked));
    });
    auto *cwdRow = new QHBoxLayout;
    cwdRow->addWidget(cwd, 1);
    cwdRow->addWidget(cwdBrowse);
    form->addRow(tr("Working folder:"), cwdRow);
    layout->addLayout(form);

    auto *hint = new QLabel(cargo ? tr("Leave Program empty to build with cargo (the dev profile has debug information) and debug its binary.")
                                  : tr("Build the program with debug information first (gcc / clang -g, CMake's Debug build type, qmake "
                                       "CONFIG+=debug): breakpoints in a program without it are not hit."),
                            &dlg);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
    layout->addWidget(hint);
    auto *adapter = new QLabel(tr("Debugger: %1").arg(DebugAdapters::native().name), &dlg);
    adapter->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
    layout->addWidget(adapter);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Debug"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [&, program] {
        const QString p = program->currentText().trimmed();
        if ((p.isEmpty() && !cargo) || (!p.isEmpty() && !QFileInfo(base.absoluteFilePath(p)).isFile())) {
            QMessageBox::warning(&dlg, tr("Debug Program"), p.isEmpty() ? tr("Choose the program to debug.") : tr("%1 does not exist: build it first.").arg(p));
            return;
        }
        dlg.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    const QString p = program->currentText().trimmed();
    const QString c = cwd->text().trimmed();
    *choice = QJsonObject{{"program", p.isEmpty() ? QString() : shown(base.absoluteFilePath(p))},
                          {"args", args->text().trimmed()},
                          {"cwd", c.isEmpty() ? QString() : shown(base.absoluteFilePath(c))}};
    return true;
}

void MainWindow::buildCargoForDebug(const QString &root, const QStringList &args, const QString &workDir, bool interactive)
{
    const QString cargo = CargoProject::cargoExecutable();
    if (cargo.isEmpty()) {
        m_debugEndReason = tr("cargo was not found");
        if (interactive)
            QMessageBox::warning(this, tr("Debug"), tr("cargo was not found: install Rust with rustup (https://rustup.rs)."));
        return;
    }
    QStringList cargoArgs{QStringLiteral("build"), QStringLiteral("--message-format=json-render-diagnostics")};
    static const QRegularExpression bin(QStringLiteral(R"(--bin\s+(\S+))"));
    const CargoProject project = CargoProject::detect(root);
    const QString wanted = bin.match(project.runCommand()).captured(1);
    if (!wanted.isEmpty())
        cargoArgs << QStringLiteral("--bin") << wanted;

    auto *p = new QProcess(this);
    m_debugBuild = p;
    p->setWorkingDirectory(root);
    Platform::setCommand(p, cargo, cargoArgs);
    m_debugEndReason.clear();
    debugPanel()->setTarget(wanted.isEmpty() ? project.name() : wanted);
    m_debugPanel->setStatus(tr("Building with cargo…"));
    showDebugPanel();
    statusBar()->showMessage(tr("Building with cargo for debugging…"));
    connect(p, &QProcess::finished, this, [this, p, args, workDir, wanted, interactive, name = project.name()](int code, QProcess::ExitStatus status) {
        p->deleteLater();
        if (m_debugBuild != p)
            return; // replaced or cancelled
        m_debugBuild = nullptr;
        statusBar()->clearMessage();
        QString executable, fallback;
        const QList<QByteArray> lines = p->readAllStandardOutput().split('\n');
        for (const QByteArray &line : lines) {
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            if (o.value("reason").toString() != QLatin1String("compiler-artifact") || o.value("executable").toString().isEmpty())
                continue;
            const QJsonObject target = o.value("target").toObject();
            if (!target.value("kind").toArray().contains(QStringLiteral("bin")))
                continue;
            fallback = o.value("executable").toString();
            if (target.value("name").toString() == (wanted.isEmpty() ? name : wanted))
                executable = fallback;
        }
        if (executable.isEmpty())
            executable = fallback;
        if (status != QProcess::NormalExit || code != 0 || executable.isEmpty()) {
            const QString errors = tail(Platform::decodeOutput(p->readAllStandardError()), 30);
            m_debugEndReason = code != 0 ? tr("cargo build failed") + (errors.isEmpty() ? QString() : QStringLiteral(":\n") + errors)
                                         : tr("cargo built no binary to debug");
            if (m_debugPanel)
                m_debugPanel->setStatus(code != 0 ? tr("cargo build failed") : tr("cargo built no binary to debug"));
            if (interactive) {
                QMessageBox box(QMessageBox::Warning, tr("Debug"), code != 0 ? tr("cargo build failed.") : tr("cargo built no binary to debug."),
                                QMessageBox::Ok, this);
                if (!errors.isEmpty())
                    box.setDetailedText(errors);
                box.exec();
            }
            return;
        }
        startNativeDap(executable, args, workDir);
    });
    p->start();
}

void MainWindow::startNativeDap(const QString &program, const QStringList &args, const QString &workDir)
{
    const DebugAdapters::Found adapter = DebugAdapters::native();
    if (std::exchange(m_androidSession, false))
        m_androidDebug->cancel();
    m_debugLanguage = QStringLiteral("native");
    m_debugOutput.clear();
    m_debugFile.clear();
    m_debugEndReason.clear();
    // A Rust program (Cargo's target folder or a Cargo project): its panics stop like uncaught exceptions.
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    const bool rust = QDir::fromNativeSeparators(program).contains(QLatin1String("/target/"))
                      || (!root.isEmpty() && QFileInfo::exists(root + QStringLiteral("/Cargo.toml")));
    DapLaunch launch = DebugAdapters::nativeLaunch(adapter, program, args, workDir);
    if (rust)
        launch.panicFunctions = QStringList{QStringLiteral("rust_panic"), QStringLiteral("__rustc::rust_panic")}; // the latter since Rust ~1.90
    debugPanel()->setTarget(QFileInfo(program).fileName());
    m_debugPanel->setExceptionOptionVisible(rust);
    breakpointsEdited(nullptr, nullptr); // the panel's list is current
    m_debug->startDap(launch, breakpointSpecs(), m_debugPanel->breakOnUncaught());
    showDebugPanel();
}
