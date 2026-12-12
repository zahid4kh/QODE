#include "ProjectRulesDialog.h"

#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>

namespace agent {

QString ProjectRulesDialog::read(const QString &file)
{
    QFile f(file);
    if (file.isEmpty() || !f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

ProjectRulesDialog::ProjectRulesDialog(const QString &file, const QString &project, QWidget *parent)
    : QDialog(parent), m_file(file)
{
    setWindowTitle(tr("Project Rules"));
    resize(640, 480);
    auto *layout = new QVBoxLayout(this);
    auto *info = new QLabel(tr("Instructions the QODE chat follows in <b>%1</b>, on top of the project's AGENTS.md: how you want "
                               "things done here (\"run the tests with make check\", \"answer in German\", \"never touch the "
                               "generated/ folder\"). They are kept in QODE's settings, not in the project, and apply from the "
                               "next message.").arg(project.toHtmlEscaped()),
                            this);
    info->setWordWrap(true);
    layout->addWidget(info);
    m_text = new QPlainTextEdit(this);
    m_text->setPlainText(read(file));
    m_text->setPlaceholderText(tr("One rule per line, in plain words."));
    layout->addWidget(m_text, 1);
    m_count = new QLabel(this);
    layout->addWidget(m_count);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &ProjectRulesDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(m_text, &QPlainTextEdit::textChanged, this, &ProjectRulesDialog::updateCount);
    updateCount();
}

void ProjectRulesDialog::updateCount()
{
    const int n = int(m_text->toPlainText().trimmed().size());
    const bool over = n > kMaxChars;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_count->setText(over ? tr("%1 / %2 characters: QODE reads only the first %2.").arg(n).arg(kMaxChars)
                          : tr("%1 / %2 characters").arg(n).arg(kMaxChars));
    m_count->setStyleSheet(QStringLiteral("color: %1;").arg((over ? t.warning : t.textMuted).name()));
}

void ProjectRulesDialog::save()
{
    const QString text = m_text->toPlainText().trimmed();
    if (text.isEmpty()) {
        QFile::remove(m_file);
        accept();
        return;
    }
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile f(m_file);
    if (!f.open(QIODevice::WriteOnly) || f.write((text + QLatin1Char('\n')).toUtf8()) < 0 || !f.commit()) {
        QMessageBox::warning(this, tr("Project Rules"), tr("Could not save %1.").arg(QDir::toNativeSeparators(m_file)));
        return;
    }
    accept();
}

} // namespace agent
