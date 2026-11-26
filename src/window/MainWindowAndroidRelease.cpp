#include "window/MainWindow.h"

#include "android/KeystoreDialog.h"
#include "project/ProjectManager.h"

#include <QDir>
#include <QFileInfo>
#include <QStatusBar>

// Release builds of Android apps: the signing key (KeystoreDialog).

void MainWindow::newAndroidKeystore()
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    QString appName = root.isEmpty() ? QString() : QFileInfo(root).fileName();
    auto *dlg = new KeystoreDialog(root, appName, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &KeystoreDialog::created, this, [this](const QString &path, const QString &alias) {
        statusBar()->showMessage(tr("Created %1 (key %2): back it up").arg(QDir::toNativeSeparators(path), alias), 10000);
    });
    dlg->open();
}
