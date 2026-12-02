#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

// New Keystore… (Project menu, the signed build dialog): creates the key that signs an Android app's release builds,
// with the JDK's keytool (android/Keystore). The suggested file lives outside the project (~/keystores), since a key
// committed with the code is a leaked key. After it is created the dialog says to back it up: without the key (and
// without Play App Signing) no update of the app can ever be published.
class KeystoreDialog : public QDialog
{
    Q_OBJECT
public:
    // `appName`: for the suggested file name ("counter-upload.jks").
    KeystoreDialog(const QString &projectRoot, const QString &appName, QWidget *parent = nullptr);

    QString path() const;
    QString alias() const;
    QString password() const;

signals:
    void created(const QString &path, const QString &alias);

private:
    void browse();
    void create();
    void setStatus(const QString &text, bool error);

    QString m_root;
    QString m_keytool;
    QLineEdit *m_path, *m_password, *m_confirm, *m_alias;
    QLineEdit *m_name, *m_unit, *m_org, *m_city, *m_state, *m_country;
    QSpinBox *m_years;
    QLabel *m_status;
    QPushButton *m_create;
};
