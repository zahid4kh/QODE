#pragma once

#include <QDialog>

class QLabel;
class QPlainTextEdit;
class QProcess;
class QProgressBar;
class QPushButton;

// "Download and Set Up" for Rust: rust-analyzer and the standard library's source are rustup components, so QODE runs
// `rustup component add rust-analyzer rust-src` (rustup downloads them into the default toolchain) with its output shown
// live. Nothing goes into QODE's own folders. Without rustup the dialog only says how to install it. exec() returns
// Accepted once rust-analyzer is there.
class RustupInstallDialog : public QDialog
{
    Q_OBJECT
public:
    explicit RustupInstallDialog(QWidget *parent = nullptr);
    ~RustupInstallDialog() override;

protected:
    void reject() override;

private:
    void begin();
    void finish(bool ok, const QString &message);

    QString m_rustup;
    QProcess *m_proc = nullptr;
    QString m_output;
    QLabel *m_status;
    QPlainTextEdit *m_log;
    QProgressBar *m_bar;
    QPushButton *m_start, *m_cancel;
};
