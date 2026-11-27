#include "android/SignedBuildDialog.h"

#include "android/AndroidProject.h"
#include "android/Keystore.h"
#include "android/KeystoreDialog.h"
#include "android/ReleaseConfig.h"
#include "android/ResourceDialogStyle.h"
#include "android/SignedBuild.h"
#include "dialogs/FileDialogs.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {
QLabel *wrapped(QWidget *parent)
{
    auto *l = new QLabel(parent);
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    return l;
}
} // namespace

SignedBuildDialog::SignedBuildDialog(const QString &root, SignedBuild *build,
                                     std::function<QString(const QString &, const QString &)> apkDir, QWidget *parent)
    : QDialog(parent), m_root(root), m_keytool(Keystore::keytool(root)), m_build(build), m_apkDir(std::move(apkDir)),
      m_aliasTimer(new QTimer(this))
{
    setWindowTitle(tr("Generate Signed Bundle / APK"));
    auto *layout = new QVBoxLayout(this);

    auto *what = new QGroupBox(tr("Build"), this);
    auto *whatForm = new QFormLayout(what);
    m_module = new QComboBox(this);
    whatForm->addRow(tr("Module:"), m_module);
    m_variant = new QComboBox(this);
    whatForm->addRow(tr("Variant:"), m_variant);
    m_aab = new QRadioButton(tr("Android App Bundle (AAB): for Google Play"), this);
    m_apk = new QRadioButton(tr("APK: to install directly or for other stores"), this);
    auto *formats = new QButtonGroup(this);
    formats->addButton(m_aab);
    formats->addButton(m_apk);
    m_aab->setChecked(true);
    auto *formatBox = new QVBoxLayout;
    formatBox->setSpacing(2);
    formatBox->addWidget(m_aab);
    formatBox->addWidget(m_apk);
    whatForm->addRow(tr("Format:"), formatBox);
    m_shrinkLabel = wrapped(this);
    m_shrinkBtn = new QPushButton(tr("Turn On R8"), this);
    m_shrinkBtn->setToolTip(tr("Change the build type in the module's build file so R8 shrinks, optimizes and renames the code and removes unused resources"));
    auto *shrinkRow = new QHBoxLayout;
    shrinkRow->addWidget(m_shrinkLabel, 1);
    shrinkRow->addWidget(m_shrinkBtn, 0, Qt::AlignTop);
    whatForm->addRow(tr("R8:"), shrinkRow);
    layout->addWidget(what);

    auto *key = new QGroupBox(tr("Signing key"), this);
    auto *keyForm = new QFormLayout(key);
    m_store = new QLineEdit(this);
    m_store->setPlaceholderText(tr("The keystore file (.jks, .keystore, .p12)"));
    auto *browse = new QPushButton(tr("Browse…"), this);
    auto *newKey = new QPushButton(tr("New…"), this);
    newKey->setToolTip(tr("Create a new keystore"));
    auto *storeRow = new QHBoxLayout;
    storeRow->addWidget(m_store, 1);
    storeRow->addWidget(browse);
    storeRow->addWidget(newKey);
    keyForm->addRow(tr("Keystore:"), storeRow);
    m_storePass = new QLineEdit(this);
    m_storePass->setEchoMode(QLineEdit::Password);
    keyForm->addRow(tr("Keystore password:"), m_storePass);
    m_alias = new QComboBox(this);
    m_alias->setEditable(true);
    m_alias->setToolTip(tr("The key in the keystore (filled in once the keystore password is right)"));
    keyForm->addRow(tr("Key alias:"), m_alias);
    m_samePass = new QCheckBox(tr("Same as the keystore password"), this);
    m_samePass->setChecked(true);
    m_keyPass = new QLineEdit(this);
    m_keyPass->setEchoMode(QLineEdit::Password);
    m_keyPass->setEnabled(false);
    keyForm->addRow(tr("Key password:"), m_samePass);
    keyForm->addRow(QString(), m_keyPass);
    m_remember = new QCheckBox(tr("Remember passwords"), this);
    m_remember->setToolTip(tr("Keep the passwords in QODE's config folder (%1, readable only by you) for the next build")
                               .arg(QDir::toNativeSeparators(Keystore::rememberedFile())));
    keyForm->addRow(QString(), m_remember);
    layout->addWidget(key);

    m_status = wrapped(this);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);

    m_resultBox = new QWidget(this);
    auto *resultLayout = new QVBoxLayout(m_resultBox);
    resultLayout->setContentsMargins(0, 0, 0, 0);
    m_result = wrapped(m_resultBox);
    m_result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    resultLayout->addWidget(m_result);
    auto *resultButtons = new QHBoxLayout;
    m_folderBtn = new QPushButton(tr("Show in Folder"), m_resultBox);
    m_copyBtn = new QPushButton(tr("Copy Path"), m_resultBox);
    m_usageBtn = new QPushButton(tr("Open R8 Report"), m_resultBox);
    m_usageBtn->setToolTip(tr("usage.txt: every class and member R8 removed"));
    m_openBtn = new QPushButton(tr("Open Mapping File"), m_resultBox);
    m_openBtn->setToolTip(tr("mapping.txt: the renamed names; keep it with the release to read its crash reports"));
    m_saveSigningBtn = new QPushButton(tr("Save Signing in Build…"), m_resultBox);
    m_saveSigningBtn->setToolTip(tr("Let every build of this build type sign with this key (the terminal, CI): keystore.properties "
                                    "(git-ignored) and a signingConfigs block reading it"));
    m_rulesBtn = new QPushButton(m_resultBox);
    m_rulesBtn->setObjectName(QStringLiteral("primaryBtn"));
    m_sizeBtn = new QPushButton(tr("Size Report"), m_resultBox);
    m_sizeBtn->setToolTip(tr("What the file is made of (code by library, resources, native libraries) and what changed since the previous build"));
    // Two rows: the file, then R8's files and the fixes (one row does not fit the dialog's width).
    for (QPushButton *b : {m_folderBtn, m_copyBtn, m_saveSigningBtn})
        resultButtons->addWidget(b);
    resultButtons->addStretch();
    resultLayout->addLayout(resultButtons);
    auto *r8Buttons = new QHBoxLayout;
    for (QPushButton *b : {m_sizeBtn, m_usageBtn, m_openBtn, m_rulesBtn})
        r8Buttons->addWidget(b);
    r8Buttons->addStretch();
    resultLayout->addLayout(r8Buttons);
    m_resultBox->hide();
    layout->addWidget(m_resultBox);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(5000);
    m_log->setFont(QFont(SettingsManager::instance().editorFont().family(), m_log->font().pointSize()));
    m_log->setMinimumHeight(160);
    m_log->hide();
    layout->addWidget(m_log, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_logBtn = buttons->addButton(tr("Show Output"), QDialogButtonBox::ActionRole);
    m_stopBtn = buttons->addButton(tr("Stop"), QDialogButtonBox::ActionRole);
    m_stopBtn->setEnabled(false);
    m_buildBtn = buttons->addButton(tr("Build"), QDialogButtonBox::AcceptRole);
    m_buildBtn->setDefault(true);
    layout->addWidget(buttons);

    // Choices of the last build.
    const QJsonObject saved = SettingsManager::instance().androidSigning();
    const AndroidProject p = AndroidProject::detect(root);
    for (const AndroidProject::Module &m : p.modules())
        if (m.isApp())
            m_module->addItem(m.path, m.path);
    const int mi = m_module->findData(saved.value(QStringLiteral("module")).toString());
    if (mi >= 0)
        m_module->setCurrentIndex(mi);
    m_module->setEnabled(m_module->count() > 1);
    fillVariants();
    const int vi = m_variant->findText(saved.value(QStringLiteral("variant")).toString());
    if (vi >= 0)
        m_variant->setCurrentIndex(vi);
    if (saved.value(QStringLiteral("format")).toString() == QLatin1String("apk"))
        m_apk->setChecked(true);
    m_store->setText(QDir::toNativeSeparators(saved.value(QStringLiteral("keystore")).toString()));
    m_alias->setEditText(saved.value(QStringLiteral("alias")).toString());
    keystoreChanged();
    updateShrinking();

    connect(m_module, &QComboBox::currentIndexChanged, this, [this] {
        fillVariants();
        updateShrinking();
    });
    connect(m_variant, &QComboBox::currentIndexChanged, this, &SignedBuildDialog::updateShrinking);
    connect(m_shrinkBtn, &QPushButton::clicked, this, [this] {
        emit enableShrinkingRequested(m_module->currentData().toString(), buildTypeOf(m_variant->currentText()));
    });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString start = m_store->text().isEmpty() ? QDir::homePath() + QStringLiteral("/keystores") : m_store->text();
        const QString f = FileDialogs::getOpenFileName(this, tr("Keystore"), start, tr("Keystores (*.jks *.keystore *.p12 *.pfx);;All Files (*)"));
        if (!f.isEmpty()) {
            m_store->setText(QDir::toNativeSeparators(f));
            keystoreChanged();
        }
    });
    connect(newKey, &QPushButton::clicked, this, [this] {
        auto *dlg = new KeystoreDialog(m_root, QFileInfo(m_root).fileName(), this);
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        connect(dlg, &KeystoreDialog::created, this, [this, dlg](const QString &path, const QString &alias) {
            m_store->setText(QDir::toNativeSeparators(path));
            m_storePass->setText(dlg->password());
            m_samePass->setChecked(true);
            m_alias->clear();
            m_alias->addItem(alias);
            m_aliasLoadedFor = path;
            setStatus(tr("New keystore ready: build with it now."), 2);
        });
        dlg->open();
    });
    connect(m_store, &QLineEdit::editingFinished, this, &SignedBuildDialog::keystoreChanged);
    m_aliasTimer->setSingleShot(true);
    m_aliasTimer->setInterval(500);
    connect(m_aliasTimer, &QTimer::timeout, this, &SignedBuildDialog::loadAliases);
    connect(m_storePass, &QLineEdit::textEdited, this, [this] { m_aliasTimer->start(); });
    connect(m_samePass, &QCheckBox::toggled, this, [this](bool same) {
        m_keyPass->setEnabled(!same);
        if (!same)
            m_keyPass->setFocus();
    });
    connect(m_logBtn, &QPushButton::clicked, this, [this] {
        m_log->setVisible(!m_log->isVisible());
        m_logBtn->setText(m_log->isVisible() ? tr("Hide Output") : tr("Show Output"));
        adjustSize();
    });
    connect(m_stopBtn, &QPushButton::clicked, m_build, &SignedBuild::stop);
    connect(m_buildBtn, &QPushButton::clicked, this, &SignedBuildDialog::start);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_folderBtn, &QPushButton::clicked, this, [this] {
        if (!m_outputs.isEmpty())
            emit showInFolderRequested(m_outputs.first());
    });
    connect(m_copyBtn, &QPushButton::clicked, this, [this] {
        if (!m_outputs.isEmpty())
            QApplication::clipboard()->setText(QDir::toNativeSeparators(m_outputs.first()));
    });
    connect(m_sizeBtn, &QPushButton::clicked, this, [this] {
        if (!m_outputs.isEmpty())
            emit sizeReportRequested(m_outputs.first());
    });
    connect(m_usageBtn, &QPushButton::clicked, this, [this] {
        if (!m_usage.isEmpty())
            emit openFileRequested(m_usage);
    });
    connect(m_openBtn, &QPushButton::clicked, this, [this] {
        const QString mapping = QFileInfo(m_usage).absolutePath() + QStringLiteral("/mapping.txt");
        emit openFileRequested(mapping);
    });
    connect(m_saveSigningBtn, &QPushButton::clicked, this, [this] {
        const SignedBuild::Options &o = m_build->options();
        emit saveSigningRequested(o.module, o.buildType, o.storeFile, o.storePassword, o.keyAlias, o.keyPassword);
    });
    connect(m_rulesBtn, &QPushButton::clicked, this, [this] {
        emit addRulesRequested(m_module->currentData().toString(), m_missingRules,
                               tr("Classes the libraries refer to but the app does not have (R8's missing_rules.txt)"));
        m_rulesBtn->hide();
        setStatus(tr("Added the missing rules: build again."), 2);
    });
    connect(m_build, &SignedBuild::line, this, [this](const QString &l) {
        m_log->appendPlainText(l);
        if (l.startsWith(QLatin1String("> Task ")))
            setStatus(tr("Building… %1").arg(l.mid(7).section(QLatin1Char(' '), 0, 0)), 0);
    });
    connect(m_build, &SignedBuild::finished, this, &SignedBuildDialog::onFinished);

    if (m_module->count() == 0) {
        setStatus(tr("This project has no Android application module."), 1);
        m_buildBtn->setEnabled(false);
    } else if (m_keytool.isEmpty()) {
        setStatus(tr("No JDK with keytool found: the key aliases cannot be listed (type the alias)."), 0);
    }
    if (m_build->isRunning()) {
        m_buildBtn->setEnabled(false);
        m_stopBtn->setEnabled(true);
        setStatus(tr("A signed build is running…"), 0);
    }
    setMinimumWidth(600);
    ResourceDialogStyle::apply(this);
}

QString SignedBuildDialog::moduleDir() const
{
    const AndroidProject p = AndroidProject::detect(m_root);
    for (const AndroidProject::Module &m : p.modules())
        if (m.path == m_module->currentData().toString())
            return m.dir;
    return QString();
}

QString SignedBuildDialog::buildTypeOf(const QString &variant) const
{
    const AndroidProject p = AndroidProject::detect(m_root);
    for (const AndroidProject::Module &m : p.modules())
        if (m.path == m_module->currentData().toString())
            if (const AndroidProject::BuildType *bt = m.buildTypeOf(variant))
                return bt->name;
    return variant;
}

void SignedBuildDialog::fillVariants()
{
    const QString before = m_variant->currentText();
    m_variant->clear();
    const AndroidProject p = AndroidProject::detect(m_root);
    for (const AndroidProject::Module &m : p.modules()) {
        if (m.path != m_module->currentData().toString())
            continue;
        // Release-like variants first: a debuggable build cannot go to Google Play.
        QStringList release, debug;
        for (const QString &v : m.variants()) {
            const AndroidProject::BuildType *bt = m.buildTypeOf(v);
            (bt && bt->debuggable ? debug : release) << v;
        }
        m_variant->addItems(release);
        m_variant->addItems(debug);
    }
    const int i = m_variant->findText(before);
    if (i >= 0)
        m_variant->setCurrentIndex(i);
}

void SignedBuildDialog::refresh()
{
    updateShrinking();
}

void SignedBuildDialog::updateShrinking()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    const AndroidProject p = AndroidProject::detect(m_root);
    const QString variant = m_variant->currentText();
    const AndroidProject::BuildType *bt = nullptr;
    for (const AndroidProject::Module &m : p.modules())
        if (m.path == m_module->currentData().toString())
            bt = m.buildTypeOf(variant);
    m_shrinkBtn->hide();
    if (!bt) {
        m_shrinkLabel->clear();
        return;
    }
    QString text;
    if (bt->minify && bt->packageScope.isEmpty()) {
        text = tr("On for <b>%1</b>: R8 removes unused code and resources and renames the rest.").arg(bt->name.toHtmlEscaped());
    } else if (bt->minify) {
        text = tr("On for <b>%1</b>, but only for <code>%2</code> (packageScope): the app's own code keeps its names. "
                  "Remove packageScope once the app works with R8.")
                   .arg(bt->name.toHtmlEscaped(), bt->packageScope.join(QStringLiteral(", ")).toHtmlEscaped());
    } else {
        text = QStringLiteral("<span style=\"color:%1\">%2</span>")
                   .arg(t.warning.name(), tr("Off for <b>%1</b>: the build is not shrunk; unused code and resources ship with the app.")
                                             .arg(bt->name.toHtmlEscaped()));
        m_shrinkBtn->show();
    }
    if (bt->debuggable)
        text += QStringLiteral("<br><span style=\"color:%1\">%2</span>")
                    .arg(t.warning.name(), tr("%1 is debuggable: Google Play does not accept debuggable builds.").arg(bt->name.toHtmlEscaped()));
    m_shrinkLabel->setText(text);
}

void SignedBuildDialog::keystoreChanged()
{
    const QString path = QDir::fromNativeSeparators(m_store->text().trimmed());
    if (path.isEmpty())
        return;
    const Keystore::Remembered r = Keystore::remembered(path, m_alias->currentText());
    if (!r.isEmpty()) {
        m_storePass->setText(r.storePassword);
        m_remember->setChecked(true);
        if (!r.keyPassword.isEmpty() && r.keyPassword != r.storePassword) {
            m_samePass->setChecked(false);
            m_keyPass->setText(r.keyPassword);
        }
    }
    if (!m_storePass->text().isEmpty())
        loadAliases();
}

void SignedBuildDialog::loadAliases()
{
    const QString path = QDir::fromNativeSeparators(m_store->text().trimmed());
    if (m_keytool.isEmpty() || path.isEmpty() || !QFileInfo(path).isFile() || m_storePass->text().size() < 6)
        return;
    const QString password = m_storePass->text();
    Keystore::aliases(this, m_keytool, path, password, [this, path, password](const QStringList &aliases, const QString &error) {
        if (password != m_storePass->text() || path != QDir::fromNativeSeparators(m_store->text().trimmed()))
            return; // typed on meanwhile
        if (!error.isEmpty()) {
            setStatus(error.contains(QLatin1String("password")) ? tr("The keystore password is not right.") : error, 1);
            return;
        }
        setStatus(QString(), 0);
        const QString current = m_alias->currentText();
        m_alias->clear();
        m_alias->addItems(aliases);
        m_aliasLoadedFor = path;
        if (aliases.contains(current))
            m_alias->setCurrentText(current);
    });
}

void SignedBuildDialog::saveChoices() const
{
    QJsonObject o;
    o.insert(QStringLiteral("module"), m_module->currentData().toString());
    o.insert(QStringLiteral("variant"), m_variant->currentText());
    o.insert(QStringLiteral("format"), m_aab->isChecked() ? QStringLiteral("aab") : QStringLiteral("apk"));
    o.insert(QStringLiteral("keystore"), QDir::fromNativeSeparators(m_store->text().trimmed()));
    o.insert(QStringLiteral("alias"), m_alias->currentText().trimmed());
    SettingsManager::instance().setAndroidSigning(o);
}

void SignedBuildDialog::setStatus(const QString &text, int kind)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_status->setStyleSheet(kind == 1   ? QStringLiteral("color: %1;").arg(t.danger.name())
                            : kind == 2 ? QStringLiteral("color: %1;").arg(t.success.name())
                                        : QString());
    m_status->setText(text);
}

void SignedBuildDialog::start()
{
    if (m_build->isRunning())
        return;
    SignedBuild::Options o;
    o.root = m_root;
    o.module = m_module->currentData().toString();
    o.variant = m_variant->currentText();
    o.buildType = buildTypeOf(o.variant);
    o.bundle = m_aab->isChecked();
    o.storeFile = QDir::fromNativeSeparators(m_store->text().trimmed());
    o.storePassword = m_storePass->text();
    o.keyAlias = m_alias->currentText().trimmed();
    o.keyPassword = m_samePass->isChecked() ? o.storePassword : m_keyPass->text();
    QString problem;
    if (o.module.isEmpty() || o.variant.isEmpty())
        problem = tr("Choose the module and the variant.");
    else if (o.storeFile.isEmpty())
        problem = tr("Choose a keystore, or create one with New….");
    else if (!QFileInfo(o.storeFile).isFile())
        problem = tr("%1 does not exist.").arg(QDir::toNativeSeparators(o.storeFile));
    else if (o.storePassword.isEmpty())
        problem = tr("Enter the keystore password.");
    else if (o.keyAlias.isEmpty())
        problem = tr("Enter the key alias.");
    else if (m_aliasLoadedFor == o.storeFile && m_alias->findText(o.keyAlias) < 0)
        problem = tr("The keystore has no key named %1.").arg(o.keyAlias);
    else if (o.keyPassword.isEmpty())
        problem = tr("Enter the key password.");
    if (!problem.isEmpty()) {
        setStatus(problem, 1);
        return;
    }
    saveChoices();
    if (m_remember->isChecked())
        Keystore::remember(o.storeFile, o.keyAlias, o.storePassword, o.keyPassword);
    else
        Keystore::forget(o.storeFile);
    m_log->clear();
    m_resultBox->hide();
    m_resultHtml.clear();
    m_outputs.clear();
    m_missingRules.clear();
    m_buildBtn->setEnabled(false);
    m_stopBtn->setEnabled(true);
    setStatus(tr("Building…"), 0);
    m_build->start(o);
}

void SignedBuildDialog::onFinished(bool ok)
{
    m_buildBtn->setEnabled(true);
    m_stopBtn->setEnabled(false);
    const SignedBuild::Options &o = m_build->options();
    QString dir;
    const AndroidProject p = AndroidProject::detect(m_root);
    for (const AndroidProject::Module &m : p.modules())
        if (m.path == o.module)
            dir = m.dir;
    const ReleaseConfig::R8Report r8 = ReleaseConfig::r8Report(dir, o.variant, m_build->startedAt());
    m_missingRules = r8.missingRules;
    m_usage = r8.usage;
    m_rulesBtn->setText(tr("Add %n Missing Rule(s)", nullptr, int(m_missingRules.size())));
    m_rulesBtn->setVisible(!m_missingRules.isEmpty());
    m_rulesBtn->setToolTip(m_missingRules.join(QLatin1Char('\n')));
    if (!ok) {
        const bool missing = !m_missingRules.isEmpty();
        setStatus(missing ? tr("R8 stopped: libraries refer to classes the app does not have. Add the rules R8 suggests "
                               "(-dontwarn) and build again.")
                          : tr("The build failed: the output below and Tasks > Problems show why."),
                  1);
        if (!m_log->isVisible())
            m_logBtn->click();
        m_result->clear();
        m_folderBtn->hide();
        m_copyBtn->hide();
        m_usageBtn->hide();
        m_openBtn->hide();
        m_saveSigningBtn->hide();
        m_sizeBtn->hide();
        m_resultBox->setVisible(missing);
        return;
    }
    // Also an up-to-date file older than the build: the signing config is an input of the packaging task, so a file
    // signed with another key would have been written again.
    const QStringList files = ReleaseConfig::outputs(dir, o.variant, m_apkDir(dir, o.variant), o.bundle);
    m_outputs = files;
    QString html;
    if (files.isEmpty()) {
        html = tr("Built, but no %1 file was found.").arg(o.bundle ? QStringLiteral(".aab") : QStringLiteral(".apk"));
    } else {
        for (const QString &f : files)
            html += tr("<b>%1</b> · %2").arg(QFileInfo(f).fileName().toHtmlEscaped(), ReleaseConfig::sizeText(QFileInfo(f).size())) + QStringLiteral("<br>");
        html += QStringLiteral("<span style=\"font-size:small\">%1</span>").arg(QDir::toNativeSeparators(QFileInfo(files.first()).absolutePath()).toHtmlEscaped());
    }
    if (!r8.usage.isEmpty())
        html += QStringLiteral("<br>") + tr("R8 removed %1 unused classes and %2 fields and methods; keep mapping.txt with this release to read its crash reports.")
                                             .arg(QLocale().toString(r8.removedClasses), QLocale().toString(r8.removedMembers));
    m_resultHtml = html;
    m_result->setText(html);
    m_sizeBtn->setVisible(!files.isEmpty());
    m_folderBtn->setVisible(!files.isEmpty());
    m_copyBtn->setVisible(!files.isEmpty());
    m_usageBtn->setVisible(!r8.usage.isEmpty());
    m_openBtn->setVisible(!r8.mapping.isEmpty());
    m_saveSigningBtn->setVisible(!files.isEmpty());
    m_resultBox->show();
    adjustSize();
    setStatus(tr("Signed with the key %1.").arg(o.keyAlias.toHtmlEscaped()), 2);
}

void SignedBuildDialog::setSizeSummary(const QString &file, const QString &html)
{
    if (m_outputs.isEmpty() || m_outputs.first() != file || m_resultHtml.isEmpty())
        return;
    m_result->setText(m_resultHtml + QStringLiteral("<br>") + html);
}
