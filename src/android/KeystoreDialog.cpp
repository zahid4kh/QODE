#include "android/KeystoreDialog.h"

#include "android/Keystore.h"
#include "android/ResourceDialogStyle.h"
#include "dialogs/FileDialogs.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QVBoxLayout>

KeystoreDialog::KeystoreDialog(const QString &projectRoot, const QString &appName, QWidget *parent)
    : QDialog(parent), m_root(projectRoot), m_keytool(Keystore::keytool(projectRoot))
{
    setWindowTitle(tr("New Keystore"));
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(ResourceDialogStyle::spaced(
                                 tr("A keystore holds the key that signs the app's release builds. Google Play recognises updates by "
                                    "this key.\nKeep it outside the project and never commit it.")),
                             this);
    intro->setObjectName(QStringLiteral("mutedLabel"));
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    m_path = new QLineEdit(this);
    QString base = appName.toLower();
    base.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    base.remove(QRegularExpression(QStringLiteral("^-+|-+$")));
    if (base.isEmpty())
        base = QStringLiteral("app");
    m_path->setText(QDir::toNativeSeparators(QDir::homePath() + QStringLiteral("/keystores/") + base + QStringLiteral("-upload.jks")));
    auto *browseBtn = new QPushButton(tr("Browse…"), this);
    connect(browseBtn, &QPushButton::clicked, this, &KeystoreDialog::browse);
    auto *pathRow = new QHBoxLayout;
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(browseBtn);
    form->addRow(tr("Keystore file:"), pathRow);
    m_password = new QLineEdit(this);
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setPlaceholderText(tr("At least 6 characters"));
    m_confirm = new QLineEdit(this);
    m_confirm->setEchoMode(QLineEdit::Password);
    form->addRow(tr("Password:"), m_password);
    form->addRow(tr("Confirm:"), m_confirm);
    m_alias = new QLineEdit(QStringLiteral("upload"), this);
    form->addRow(tr("Key alias:"), m_alias);
    m_years = new QSpinBox(this);
    m_years->setRange(1, 100);
    m_years->setValue(25);
    m_years->setSuffix(tr(" years"));
    m_years->setToolTip(tr("Google Play needs a key valid until at least 22 October 2033"));
    form->addRow(tr("Valid for:"), m_years);
    layout->addLayout(form);

    auto *cert = new QGroupBox(tr("Certificate (at least one field)"), this);
    auto *certForm = new QFormLayout(cert);
    m_name = new QLineEdit(this);
    m_unit = new QLineEdit(this);
    m_org = new QLineEdit(this);
    m_city = new QLineEdit(this);
    m_state = new QLineEdit(this);
    m_country = new QLineEdit(this);
    m_country->setMaxLength(2);
    m_country->setPlaceholderText(tr("Two letters, e.g. DE"));
    certForm->addRow(tr("First and last name:"), m_name);
    certForm->addRow(tr("Organizational unit:"), m_unit);
    certForm->addRow(tr("Organization:"), m_org);
    certForm->addRow(tr("City or locality:"), m_city);
    certForm->addRow(tr("State or province:"), m_state);
    certForm->addRow(tr("Country code:"), m_country);
    layout->addWidget(cert);

    auto *same = new QLabel(tr("The key uses the keystore's password (PKCS12 keystores have one password)."), this);
    same->setObjectName(QStringLiteral("mutedLabel"));
    same->setWordWrap(true);
    layout->addWidget(same);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    m_create->setDefault(true);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_create, &QPushButton::clicked, this, &KeystoreDialog::create);
    layout->addWidget(buttons);

    if (m_keytool.isEmpty()) {
        setStatus(tr("No JDK with keytool found: install a JDK in Project > JDK…"), true);
        m_create->setEnabled(false);
    }
    setMinimumWidth(520);
    ResourceDialogStyle::apply(this);
    m_password->setFocus();
}

QString KeystoreDialog::path() const
{
    return QDir::fromNativeSeparators(m_path->text().trimmed());
}

QString KeystoreDialog::alias() const
{
    return m_alias->text().trimmed();
}

QString KeystoreDialog::password() const
{
    return m_password->text();
}

void KeystoreDialog::browse()
{
    const QString file = FileDialogs::getSaveFileName(this, tr("New Keystore"), m_path->text(),
                                                      tr("Keystores (*.jks *.keystore *.p12);;All Files (*)"));
    if (!file.isEmpty())
        m_path->setText(QDir::toNativeSeparators(file));
}

void KeystoreDialog::setStatus(const QString &text, bool error)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_status->setStyleSheet(error ? QStringLiteral("color: %1;").arg(t.danger.name()) : QString());
    m_status->setText(text);
}

void KeystoreDialog::create()
{
    Keystore::NewKey key;
    key.path = path();
    key.password = m_password->text();
    key.alias = alias();
    key.years = m_years->value();
    key.subject = {m_name->text(), m_unit->text(), m_org->text(), m_city->text(), m_state->text(), m_country->text().toUpper()};
    QString problem;
    if (key.path.isEmpty())
        problem = tr("Choose the keystore file.");
    else if (QFileInfo::exists(key.path))
        problem = tr("%1 already exists: choose another file.").arg(QDir::toNativeSeparators(key.path));
    else if (!m_root.isEmpty() && Platform::isUnder(key.path, m_root))
        problem = tr("Put the keystore outside the project, so it is never committed with the code.");
    else if (key.password.size() < 6)
        problem = tr("The password needs at least 6 characters.");
    else if (key.password != m_confirm->text())
        problem = tr("The passwords do not match.");
    else if (key.alias.isEmpty())
        problem = tr("Enter a key alias.");
    else if (key.subject.isEmpty())
        problem = tr("Fill in at least one certificate field.");
    else if (!key.subject.country.isEmpty() && !QRegularExpression(QStringLiteral("^[A-Z]{2}$")).match(key.subject.country).hasMatch())
        problem = tr("The country code has two letters.");
    if (!problem.isEmpty()) {
        setStatus(problem, true);
        return;
    }
    const QString dir = QFileInfo(key.path).absolutePath();
    if (!QDir().mkpath(dir)) {
        setStatus(tr("Could not create %1.").arg(QDir::toNativeSeparators(dir)), true);
        return;
    }
    m_create->setEnabled(false);
    setStatus(tr("Creating the key…"), false);
    Keystore::create(this, m_keytool, key, [this, key](const QString &error) {
        m_create->setEnabled(true);
        if (!error.isEmpty()) {
            setStatus(error, true);
            return;
        }
        setStatus(QString(), false);
        QMessageBox::information(
            this, tr("Keystore Created"),
            // The path on a line of its own: inside the sentence, Qt's line breaking split a Windows path after "C:".
            tr("<p>Created the key <b>%2</b> in<br><b>%1</b></p>"
               "<p><b>Back up this file and its password now</b> (a password manager, a second drive). Without them you can "
               "never publish an update of the app, unless it uses Play App Signing, where this is only the upload key and "
               "Google can reset it.</p>")
                .arg(QDir::toNativeSeparators(key.path).toHtmlEscaped(), key.alias.toHtmlEscaped()));
        emit created(key.path, key.alias);
        accept();
    });
}
