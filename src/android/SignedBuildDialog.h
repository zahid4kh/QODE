#pragma once

#include <QDialog>
#include <QStringList>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QTimer;
class QWidget;
class SignedBuild;

// Generate Signed Bundle / APK… (Project menu): the release build of an app module, signed with the user's key, the way
// Android Studio's wizard does it (SignedBuild: AGP's injected signing properties, so the project's files stay as they
// are). Before the build it says whether R8 shrinks the chosen build type and offers to turn it on; afterwards it lists
// the signed file with its size and R8's report (classes and members removed, the mapping file, missing_rules.txt's
// rules to add in one click). The last module, variant, format, keystore and alias are kept per project; passwords
// only when "Remember passwords" is ticked (Keystore::remember).
class SignedBuildDialog : public QDialog
{
    Q_OBJECT
public:
    SignedBuildDialog(const QString &root, SignedBuild *build, std::function<QString(const QString &moduleDir, const QString &variant)> apkDir,
                      QWidget *parent = nullptr);

    // The build files changed (R8 turned on): read the setup again.
    void refresh();
    // The size of the signed `file` against the previous build (BuildSize), added to the result when it is shown.
    void setSizeSummary(const QString &file, const QString &html);

signals:
    void enableShrinkingRequested(const QString &module, const QString &buildType);
    void addRulesRequested(const QString &module, const QStringList &rules, const QString &comment);
    void saveSigningRequested(const QString &module, const QString &buildType, const QString &storeFile, const QString &storePassword,
                              const QString &keyAlias, const QString &keyPassword);
    void openFileRequested(const QString &path);
    void showInFolderRequested(const QString &path);
    void sizeReportRequested(const QString &path);

private:
    void fillVariants();
    void updateShrinking();
    void loadAliases();
    void start();
    void onFinished(bool ok);
    void setStatus(const QString &text, int kind); // 0 plain, 1 error, 2 success
    void keystoreChanged();
    QString moduleDir() const;
    QString buildTypeOf(const QString &variant) const;
    void saveChoices() const;

    QString m_root, m_keytool;
    SignedBuild *m_build;
    std::function<QString(const QString &, const QString &)> m_apkDir;
    QComboBox *m_module, *m_variant, *m_alias;
    QRadioButton *m_aab, *m_apk;
    QLineEdit *m_store, *m_storePass, *m_keyPass;
    QCheckBox *m_samePass, *m_remember;
    QLabel *m_shrinkLabel, *m_status, *m_result;
    QPushButton *m_shrinkBtn, *m_buildBtn, *m_stopBtn, *m_logBtn;
    QWidget *m_resultBox;
    QPushButton *m_openBtn, *m_folderBtn, *m_copyBtn, *m_rulesBtn, *m_usageBtn, *m_saveSigningBtn, *m_sizeBtn;
    QString m_resultHtml;
    QPlainTextEdit *m_log;
    QTimer *m_aliasTimer;
    QStringList m_outputs, m_missingRules;
    QString m_usage, m_aliasLoadedFor;
};
