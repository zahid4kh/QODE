#include "gradle/BuildDoctorDialog.h"
#include "android/ResourceDialogStyle.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

BuildDoctorDialog::BuildDoctorDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Gradle Build Doctor"));
    auto *layout = new QVBoxLayout(this);
    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    m_note->hide();
    layout->addWidget(m_note);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    m_cards = new QWidget(scroll);
    m_cardLayout = new QVBoxLayout(m_cards);
    m_cardLayout->setContentsMargins(0, 0, 6, 0);
    m_cardLayout->setSpacing(10);
    scroll->setWidget(m_cards);
    layout->addWidget(scroll, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton *again = buttons->addButton(tr("Analyze Again"), QDialogButtonBox::ActionRole);
    again->setToolTip(tr("Read gradle.properties, the build scripts and the recorded builds again"));
    connect(again, &QPushButton::clicked, this, &BuildDoctorDialog::refreshRequested);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    ResourceDialogStyle::apply(this);
    resize(760, 620);
}

void BuildDoctorDialog::setNote(const QString &text, bool error)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_note->setStyleSheet(error ? QStringLiteral("color: %1;").arg(t.danger.name()) : QString());
    m_note->setText(text);
    m_note->setVisible(!text.isEmpty());
}

void BuildDoctorDialog::setFindings(const QList<BuildDoctor::Finding> &findings, int builds)
{
    while (QLayoutItem *item = m_cardLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    int warnings = 0, tips = 0;
    for (const BuildDoctor::Finding &f : findings) {
        warnings += f.level == BuildDoctor::Finding::Warning;
        tips += f.level == BuildDoctor::Finding::Tip;
    }
    const QString read = builds == 0 ? tr("read from gradle.properties and the build scripts (no Gradle build of QODE's recorded yet).")
                         : builds == 1 ? tr("read from gradle.properties, the build scripts and the last Gradle build QODE ran.")
                                       : tr("read from gradle.properties, the build scripts and the last %1 Gradle builds QODE ran.").arg(builds);
    m_summary->setText(ResourceDialogStyle::spaced(QStringLiteral("%1 · %2 · %3").arg(warnings == 1 ? tr("1 warning") : tr("%1 warnings").arg(warnings),
                                                                                     tips == 1 ? tr("1 tip") : tr("%1 tips").arg(tips), read)));

    const Theme t = Theme::byName(SettingsManager::instance().theme());
    for (const BuildDoctor::Finding &f : findings) {
        auto *card = new QFrame(m_cards);
        card->setFrameShape(QFrame::StyledPanel);
        auto *v = new QVBoxLayout(card);
        v->setContentsMargins(12, 10, 12, 10);
        v->setSpacing(6);
        const QColor color = f.level == BuildDoctor::Finding::Warning ? t.warning : f.level == BuildDoctor::Finding::Tip ? t.accent : t.textMuted;
        const QString level = f.level == BuildDoctor::Finding::Warning ? tr("Warning") : f.level == BuildDoctor::Finding::Tip ? tr("Tip") : tr("Info");
        auto *title = new QLabel(QStringLiteral("<span style=\"color:%1\">%2</span> &nbsp;<b>%3</b>").arg(color.name(), level, f.title.toHtmlEscaped()), card);
        title->setWordWrap(true);
        v->addWidget(title);
        auto *detail = new QLabel(card);
        detail->setWordWrap(true);
        detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
        detail->setText(f.detail);
        v->addWidget(detail);
        if (!f.property.isEmpty()) {
            auto *change = new QLabel(tr("gradle.properties: %1=%2").arg(f.property, f.value), card);
            change->setWordWrap(true);
            change->setTextInteractionFlags(Qt::TextSelectableByMouse);
            QFont mono = SettingsManager::instance().editorFont();
            mono.setPointSizeF(font().pointSizeF());
            change->setFont(mono);
            v->addWidget(change);
        }
        auto *row = new QHBoxLayout;
        row->addStretch();
        if (!f.file.isEmpty()) {
            auto *open = new QPushButton(tr("Open"), card);
            open->setToolTip(QDir::toNativeSeparators(f.file) + (f.line > 0 ? QStringLiteral(":%1").arg(f.line) : QString()));
            connect(open, &QPushButton::clicked, this, [this, f] { emit openRequested(f.file, f.line); });
            row->addWidget(open);
        }
        if (!f.prompt.isEmpty()) {
            auto *fix = new QPushButton(tr("Fix with QODE"), card);
            fix->setToolTip(tr("Start a QODE chat that makes this change in the build scripts"));
            connect(fix, &QPushButton::clicked, this, [this, f] { emit fixRequested(f); });
            row->addWidget(fix);
        }
        if (!f.property.isEmpty()) {
            auto *apply = new QPushButton(tr("Apply"), card);
            apply->setToolTip(tr("Set %1=%2 in the project's gradle.properties (undo in its editor tab)").arg(f.property, f.value));
            connect(apply, &QPushButton::clicked, this, [this, f] { emit applyRequested(f); });
            row->addWidget(apply);
        }
        if (row->count() > 1)
            v->addLayout(row);
        else
            delete row;
        m_cardLayout->addWidget(card);
    }
    m_cardLayout->addStretch(1);
}
