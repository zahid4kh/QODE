#include "RustupInstallDialog.h"

#include "lsp/LspServers.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

RustupInstallDialog::RustupInstallDialog(QWidget *parent)
    : QDialog(parent)
    , m_rustup(LspServers::rustupExecutable())
{
    setWindowTitle(tr("Set Up Rust Language Server"));
    setMinimumWidth(560);
    auto *layout = new QVBoxLayout(this);
    const bool windows = Platform::osTag() == QLatin1String("win");

    QString text;
    if (m_rustup.isEmpty()) {
        text = tr("rust-analyzer, the Rust language server, is installed with <b>rustup</b>, which was not found on this computer."
                  "<ul>"
                  "<li>Install rustup: %1</li>"
                  "<li>Then come back here, or run <b>rustup component add rust-analyzer rust-src</b></li>"
                  "<li>Rust from your distribution's packages works too: install its <b>rust-analyzer</b> and <b>rust-src</b> "
                  "packages, then restart the server</li>"
                  "</ul>")
                   .arg(windows ? tr("<b>winget install Rustlang.Rustup</b> (or https://rustup.rs)")
                                : tr("<b>curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh</b> (see https://rustup.rs)"));
    } else {
        const bool ra = !LspServers::rustAnalyzerExecutable().isEmpty();
        text = tr("rust-analyzer is a <b>rustup component</b>: it is not part of rustc or cargo, and QODE downloads nothing itself."
                  "<ul>"
                  "<li>Runs <b>rustup component add rust-analyzer rust-src</b> for your default toolchain</li>"
                  "<li><b>rust-analyzer</b> is the language server (%1); <b>rust-src</b> is the standard library's source, which it "
                  "needs to understand std (%2)</li>"
                  "<li>rustup keeps both up to date with <b>rustup update</b>; no administrator rights are needed</li>"
                  "</ul>")
                   .arg(ra ? tr("installed") : tr("missing"), LspServers::rustSrcInstalled() && ra ? tr("installed") : tr("missing"));
    }
    auto *info = new QLabel(text, this);
    info->setWordWrap(true);
    info->setTextFormat(Qt::RichText);
    info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(info);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->hide();
    layout->addWidget(m_status);
    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 0);
    m_bar->setTextVisible(false);
    m_bar->hide();
    layout->addWidget(m_bar);
    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setFont(SettingsManager::instance().editorFont());
    m_log->setMinimumHeight(140);
    m_log->setMaximumBlockCount(500);
    m_log->hide();
    layout->addWidget(m_log);

    auto *row = new QHBoxLayout;
    row->addStretch(1);
    m_start = new QPushButton(tr("Set Up"), this);
    m_start->setDefault(true);
    m_start->setVisible(!m_rustup.isEmpty());
    m_cancel = new QPushButton(m_rustup.isEmpty() ? tr("Close") : tr("Cancel"), this);
    row->addWidget(m_start);
    row->addWidget(m_cancel);
    layout->addLayout(row);

    connect(m_start, &QPushButton::clicked, this, &RustupInstallDialog::begin);
    connect(m_cancel, &QPushButton::clicked, this, &RustupInstallDialog::reject);
}

RustupInstallDialog::~RustupInstallDialog()
{
    if (m_proc) {
        m_proc->disconnect(this);
        Platform::killTree(m_proc);
        m_proc->waitForFinished(1000);
    }
}

void RustupInstallDialog::reject()
{
    if (m_proc) { // Cancel while rustup runs: stop it, keep the dialog
        m_proc->disconnect(this);
        Platform::killTree(m_proc);
        m_proc->waitForFinished(1000);
        m_proc->deleteLater();
        m_proc = nullptr;
        finish(false, tr("Cancelled. rustup may have left a partial download; running Set Up again finishes it."));
        return;
    }
    QDialog::reject();
}

void RustupInstallDialog::begin()
{
    m_start->setEnabled(false);
    m_status->setText(tr("Adding the components with rustup… this downloads about 50 MB."));
    m_status->show();
    m_bar->show();
    m_log->clear();
    m_log->show();
    m_output.clear();
    const QStringList args{QStringLiteral("component"), QStringLiteral("add"), QStringLiteral("rust-analyzer"), QStringLiteral("rust-src")};
    m_log->appendPlainText(QStringLiteral("$ rustup ") + args.join(QLatin1Char(' ')));
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    m_proc->setStandardInputFile(QProcess::nullDevice());
    connect(m_proc, &QProcess::readyRead, this, [this] {
        // rustup redraws its progress line with \r: show each finished line once.
        const QString text = Platform::decodeOutput(m_proc->readAll());
        m_output += text;
        for (QString line : text.split(QLatin1Char('\n'))) {
            line = line.section(QLatin1Char('\r'), -1).trimmed();
            if (!line.isEmpty())
                m_log->appendPlainText(line);
        }
    });
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        m_proc->deleteLater();
        m_proc = nullptr;
        finish(false, tr("rustup could not be started (%1).").arg(m_rustup));
    });
    connect(m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_proc->deleteLater();
        m_proc = nullptr;
        if (status != QProcess::NormalExit || code != 0) {
            QString why = tr("rustup failed (exit code %1). See the log above.").arg(code);
            if (m_output.contains(QLatin1String("no default toolchain")))
                why = tr("rustup has no default toolchain yet. Run rustup default stable in a terminal, then try again.");
            else if (m_output.contains(QLatin1String("could not download")) || m_output.contains(QLatin1String("error sending request")))
                why = tr("rustup could not download the components. Check your internet connection and try again.");
            finish(false, why);
            return;
        }
        if (LspServers::rustAnalyzerExecutable().isEmpty()) {
            finish(false, tr("rustup finished, but rust-analyzer still cannot be found (rustup which rust-analyzer fails)."));
            return;
        }
        finish(true, tr("Done. rust-analyzer and rust-src are installed: open a .rs file and the server starts."));
    });
    m_proc->start(m_rustup, args);
}

void RustupInstallDialog::finish(bool ok, const QString &message)
{
    m_status->setText(message);
    m_status->show();
    m_bar->hide();
    if (ok) {
        m_start->hide();
        m_cancel->setText(tr("Close"));
        disconnect(m_cancel, nullptr, this, nullptr);
        connect(m_cancel, &QPushButton::clicked, this, &QDialog::accept);
        m_cancel->setDefault(true);
    } else {
        m_start->setText(tr("Try Again"));
        m_start->setEnabled(true);
        m_cancel->setText(tr("Close"));
    }
    adjustSize();
}
