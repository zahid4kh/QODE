// Project > Gradle Build Doctor… (gradle/BuildDoctor, gradle/BuildDoctorDialog) and the chat's gradle_doctor: what
// slows the project's Gradle build, with the gradle.properties fixes applied as one undoable edit. See dev-docs/jvm.md.

#include "MainWindow.h"
#include "android/ResourceXml.h"
#include "editor/EditorManager.h"
#include "gradle/BuildDoctor.h"
#include "gradle/BuildDoctorDialog.h"
#include "project/ProjectManager.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QStatusBar>

namespace {

bool isGradleBuild(const QString &root)
{
    for (const char *name : {"settings.gradle.kts", "settings.gradle", "build.gradle.kts", "build.gradle"})
        if (QFileInfo::exists(root + QLatin1Char('/') + QLatin1String(name)))
            return true;
    return false;
}

} // namespace

QList<BuildDoctor::Finding> MainWindow::gradleDoctorFindings(int *builds) const
{
    const BuildDoctor::Inputs in = BuildDoctor::gather(m_projects->root(), qEnvironmentVariable("GRADLE_USER_HOME"));
    if (builds)
        *builds = int(in.history.size());
    return BuildDoctor::examine(in);
}

void MainWindow::showGradleDoctor()
{
    if (!m_projects->hasProject() || !isGradleBuild(m_projects->root())) {
        statusBar()->showMessage(tr("The Gradle Build Doctor needs a Gradle project (settings.gradle or build.gradle at its root)"), 8000);
        return;
    }
    auto *dlg = qobject_cast<BuildDoctorDialog *>(m_gradleDoctorDialog.data());
    if (!dlg) {
        dlg = new BuildDoctorDialog(this);
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        m_gradleDoctorDialog = dlg;
        auto refresh = [this, dlg] {
            int builds = 0;
            const QList<BuildDoctor::Finding> findings = gradleDoctorFindings(&builds);
            dlg->setFindings(findings, builds);
        };
        connect(dlg, &BuildDoctorDialog::refreshRequested, this, [dlg, refresh] {
            dlg->setNote(QString());
            refresh();
        });
        connect(dlg, &BuildDoctorDialog::openRequested, this, [this](const QString &path, int line) {
            m_editorHiddenByUser = false;
            if (m_editors->openFileAt(path, qMax(1, line), 1))
                setEditorColumnVisible(true);
        });
        connect(dlg, &BuildDoctorDialog::fixRequested, this, [this, dlg](const BuildDoctor::Finding &f) {
            startFixChat(f.title, f.prompt, f.detail, tr("Gradle Build Doctor"), {{f.file, f.line}});
            dlg->setNote(tr("Sent to the QODE chat: %1").arg(f.title));
        });
        connect(dlg, &BuildDoctorDialog::applyRequested, this, [this, dlg, refresh](const BuildDoctor::Finding &f) {
            QString error;
            if (applyGradleProperty(f.property, f.value, &error)) {
                dlg->setNote(tr("Set %1=%2 in gradle.properties: the next build uses it (Undo in its editor tab takes it back).").arg(f.property, f.value));
                refresh();
            } else {
                dlg->setNote(error, true);
            }
        });
        refresh();
    } else {
        dlg->setNote(QString());
        int builds = 0;
        dlg->setFindings(gradleDoctorFindings(&builds), builds);
    }
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

bool MainWindow::applyGradleProperty(const QString &key, const QString &value, QString *error)
{
    const QString path = m_projects->root() + QStringLiteral("/gradle.properties");
    // In the editor, so Undo there takes it back; a file without unsaved changes is saved at once (Gradle reads the disk).
    if (QFileInfo::exists(path)) {
        m_editorHiddenByUser = false;
        if (m_editors->openFileAt(path, 1, 1))
            setEditorColumnVisible(true);
    }
    const BuildDoctor::Edit e = BuildDoctor::setProperty(resourceText(path), key, value);
    ResourceXml::Edit splice;
    splice.start = e.start;
    splice.length = e.length;
    splice.text = e.text;
    return applyResourceEdits(path, {splice}, error);
}

QJsonObject MainWindow::ideGradleDoctor(const QJsonObject &args)
{
    if (!m_projects->hasProject() || !isGradleBuild(m_projects->root()))
        return QJsonObject{{"error", QStringLiteral("this project has no Gradle build")}};
    int builds = 0;
    const QList<BuildDoctor::Finding> findings = gradleDoctorFindings(&builds);
    const QString fix = args.value("fix").toString();
    if (fix.isEmpty()) {
        int warnings = 0, tips = 0;
        for (const BuildDoctor::Finding &f : findings) {
            warnings += f.level == BuildDoctor::Finding::Warning;
            tips += f.level == BuildDoctor::Finding::Tip;
        }
        return QJsonObject{{"report", BuildDoctor::report(findings, builds)},
                           {"summary", QStringLiteral("%1 warnings, %2 tips").arg(warnings).arg(tips)}};
    }
    // The line edit for a gradle.properties fix: the chat applies it like its other edits (journal, undo, diff).
    for (const BuildDoctor::Finding &f : findings) {
        if (f.id != fix)
            continue;
        if (f.property.isEmpty())
            return QJsonObject{{"error", f.prompt.isEmpty() ? QStringLiteral("%1 has no fix").arg(fix)
                                                            : QStringLiteral("%1 needs a change in the build scripts: %2").arg(fix, f.prompt)}};
        const QString path = m_projects->root() + QStringLiteral("/gradle.properties");
        const QString text = resourceText(path);
        bool found = false;
        int line = 0;
        BuildDoctor::property(text, f.property, &found, &line);
        QJsonObject edit{{"path", ideRelative(path)}}; // the chat's edits take project-relative paths
        const QString newLine = f.property + QLatin1Char('=') + f.value;
        if (!QFileInfo::exists(path)) {
            edit.insert("op", QStringLiteral("create"));
            edit.insert("code", newLine + QLatin1Char('\n'));
        } else if (found) {
            // The whole logical line (a value continued with backslashes spans several).
            const BuildDoctor::Edit e = BuildDoctor::setProperty(text, f.property, f.value);
            const int endLine = int(QStringView(text).left(e.start + e.length).count(QLatin1Char('\n'))) + 1;
            edit.insert("op", QStringLiteral("replace"));
            edit.insert("start_line", line);
            edit.insert("end_line", endLine);
            edit.insert("code", newLine);
        } else {
            QStringList lines = text.split(QLatin1Char('\n'));
            if (!lines.isEmpty() && lines.last().isEmpty())
                lines.removeLast();
            const int last = qMax(1, int(lines.size()));
            edit.insert("op", QStringLiteral("replace"));
            edit.insert("start_line", last);
            edit.insert("end_line", last);
            edit.insert("code", (lines.isEmpty() ? QString() : lines.last() + QLatin1Char('\n')) + newLine);
        }
        return QJsonObject{{"edit", edit}, {"summary", QStringLiteral("Set %1 in gradle.properties").arg(newLine)}};
    }
    return QJsonObject{{"error", QStringLiteral("no finding %1 (gradle_doctor without fix lists them)").arg(fix)}};
}
