#pragma once

#include <QDialog>
#include <QStringList>

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

// Project > Android SDK…: the SDK QODE found (and where from), the packages installed in it, what the project's build
// needs (compileSdk platforms, pinned build-tools / NDK) with Install Missing, Install Package, Accept Licences, and
// Use Another SDK… (writes sdk.dir to the project's local.properties, on the user's click).
// Installing runs sdkmanager visibly in the QODE terminal (runCommand), so its licence questions are answered there.
// Not modal: the list is read again whenever the dialog becomes active (back from the terminal) or on Refresh.
class AndroidSdkDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AndroidSdkDialog(const QString &projectRoot, QWidget *parent = nullptr);

signals:
    void runCommand(const QString &shLine); // an sdkmanager command for the terminal
    void sdkChanged();                      // local.properties got another sdk.dir

protected:
    void changeEvent(QEvent *event) override;

private:
    void populate();
    void install(const QStringList &packages);
    void useAnotherSdk();

    QString m_root, m_sdk, m_sdkmanager;
    QStringList m_missing;
    QLabel *m_where, *m_needs, *m_hint;
    QTreeWidget *m_list;
    QLineEdit *m_package;
    QPushButton *m_installMissing, *m_installPackage, *m_licences;
};
