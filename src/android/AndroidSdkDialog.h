#pragma once

#include <QDialog>
#include <QStringList>

class AndroidSdkInstaller;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTreeWidget;

// Project > Android SDK…: the SDK QODE found (and where from), the packages installed in it, what the project's build
// needs (compileSdk platforms, pinned build-tools / NDK) with Install Missing, Install Package, Accept Licences, and
// Use Another SDK… (for this project or all projects in QODE's settings, or as sdk.dir in local.properties; each on the
// user's click). Without an SDK or without sdkmanager, Download Command-line Tools… sets one up (AndroidSdkInstaller,
// progress shown in the dialog) and then offers the first sdkmanager run.
// Installing runs sdkmanager visibly in the QODE terminal (runCommand), so its licence questions are answered there.
// Not modal: the list is read again whenever the dialog becomes active (back from the terminal) or on Refresh.
class AndroidSdkDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AndroidSdkDialog(const QString &projectRoot, QWidget *parent = nullptr);

signals:
    void runCommand(const QString &shLine); // an sdkmanager command for the terminal
    void sdkChanged();                      // another SDK: local.properties, QODE's setting, or a new download

protected:
    void changeEvent(QEvent *event) override;
    void reject() override; // asks before cancelling a download

private:
    void populate();
    void install(const QStringList &packages);
    void useAnotherSdk();
    void forgetChoice();
    void setUpSdk();
    void setUpFinished(const QString &sdk);
    bool writeLocalProperties(const QString &dir);

    QString m_root, m_sdk, m_sdkmanager;
    QStringList m_missing;
    QLabel *m_where, *m_needs, *m_hint, *m_stage;
    QTreeWidget *m_list;
    QLineEdit *m_package;
    QProgressBar *m_progress;
    QPushButton *m_installMissing, *m_installPackage, *m_licences, *m_setUp, *m_forget, *m_other;
    AndroidSdkInstaller *m_installer = nullptr;
};
