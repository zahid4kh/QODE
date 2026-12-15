#include "android/LaunchDialog.h"
#include "android/ResourceDialogStyle.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>

LaunchDialog::LaunchDialog(const Targets &targets, const AppLaunch::Request &last, QWidget *parent)
    : QDialog(parent), m_targets(targets)
{
    setWindowTitle(tr("Launch Activity or Deep Link"));
    auto *layout = new QVBoxLayout(this);
    m_where = new QLabel(this);
    m_where->setWordWrap(true);
    layout->addWidget(m_where);

    auto *form = new QFormLayout;
    m_byActivity = new QRadioButton(tr("Activity"), this);
    m_byLink = new QRadioButton(tr("Deep link"), this);
    auto *group = new QButtonGroup(this);
    group->addButton(m_byActivity);
    group->addButton(m_byLink);
    m_activity = new QComboBox(this);
    m_activity->setMinimumContentsLength(32);
    m_activity->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    form->addRow(m_byActivity, m_activity);
    m_activityNote = new QLabel(this);
    m_activityNote->setWordWrap(true);
    form->addRow(QString(), m_activityNote);
    m_link = new QComboBox(this);
    m_link->setEditable(true);
    m_link->setInsertPolicy(QComboBox::NoInsert);
    m_link->setMinimumContentsLength(32);
    m_link->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_link->lineEdit()->setPlaceholderText(QStringLiteral("myapp://item/42"));
    m_link->setToolTip(tr("Links from the manifest's intent filters and the app's navigation deep links; {name} parts are filled in by you"));
    form->addRow(m_byLink, m_link);
    m_onlyApp = new QCheckBox(tr("Open it in this app only"), this);
    m_onlyApp->setToolTip(tr("Off: Android picks the app as for a tapped link (a browser, or a chooser)"));
    form->addRow(QString(), m_onlyApp);
    layout->addLayout(form);

    layout->addWidget(new QLabel(tr("Extras"), this));
    m_extras = new QTableWidget(0, 3, this);
    m_extras->setHorizontalHeaderLabels({tr("Name"), tr("Type"), tr("Value")});
    m_extras->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_extras->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed); // its combo boxes are not measured
    m_extras->horizontalHeader()->resizeSection(1, fontMetrics().horizontalAdvance(QStringLiteral("boolean")) + 96); // text, the style's padding, arrow
    m_extras->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_extras->verticalHeader()->hide();
    m_extras->setMinimumHeight(110);
    layout->addWidget(m_extras);
    auto *extraButtons = new QHBoxLayout;
    auto *addExtra = new QPushButton(tr("Add Extra"), this);
    auto *removeExtra = new QPushButton(tr("Remove"), this);
    extraButtons->addWidget(addExtra);
    extraButtons->addWidget(removeExtra);
    extraButtons->addStretch();
    layout->addLayout(extraButtons);

    m_stopFirst = new QCheckBox(tr("Stop the app first (a cold start)"), this);
    layout->addWidget(m_stopFirst);
    m_command = new QLineEdit(this);
    m_command->setReadOnly(true);
    QFont mono = SettingsManager::instance().editorFont();
    mono.setPointSizeF(font().pointSizeF());
    m_command->setFont(mono);
    m_command->setToolTip(tr("What QODE runs on the device (adb shell)"));
    layout->addWidget(m_command);
    m_result = new QLabel(this);
    m_result->setWordWrap(true);
    m_result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_result->hide();
    layout->addWidget(m_result);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_launch = buttons->addButton(tr("Launch"), QDialogButtonBox::AcceptRole);
    m_launch->setDefault(true);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_launch, &QPushButton::clicked, this, [this] {
        const AppLaunch::Request r = request();
        const QString why = AppLaunch::validate(r);
        if (!why.isEmpty()) {
            setResult(AppLaunch::Outcome{false, why, {}, -1});
            return;
        }
        emit launchRequested(r);
    });
    connect(addExtra, &QPushButton::clicked, this, [this] {
        addExtraRow(AppLaunch::Extra{QString(), QStringLiteral("string"), QString()});
        m_extras->setCurrentCell(m_extras->rowCount() - 1, 0);
        m_extras->editItem(m_extras->item(m_extras->rowCount() - 1, 0));
    });
    connect(removeExtra, &QPushButton::clicked, this, [this] {
        if (m_extras->currentRow() >= 0)
            m_extras->removeRow(m_extras->currentRow());
        refresh();
    });
    connect(m_extras, &QTableWidget::itemChanged, this, &LaunchDialog::edited);
    connect(group, &QButtonGroup::buttonToggled, this, &LaunchDialog::edited);
    connect(m_activity, &QComboBox::currentIndexChanged, this, [this] {
        m_byActivity->setChecked(true);
        edited();
    });
    connect(m_link, &QComboBox::editTextChanged, this, [this] {
        if (m_link->hasFocus() || m_link->view()->isVisible())
            m_byLink->setChecked(true);
        edited();
    });
    connect(m_link, &QComboBox::activated, this, [this] {
        m_byLink->setChecked(true);
        edited();
    });
    connect(m_onlyApp, &QCheckBox::toggled, this, &LaunchDialog::edited);
    connect(m_stopFirst, &QCheckBox::toggled, this, &LaunchDialog::edited);

    // The last launch, as it was.
    {
        const QSignalBlocker b1(m_activity), b2(m_link);
        fillActivities();
        m_link->addItems(m_targets.links);
        m_link->setEditText(!last.uri.isEmpty() || m_targets.links.isEmpty() ? last.uri : m_targets.links.first());
        const int at = m_activity->findData(last.activity);
        if (at >= 0)
            m_activity->setCurrentIndex(at);
    }
    (!last.uri.isEmpty() && last.activity.isEmpty() ? m_byLink : m_byActivity)->setChecked(true);
    m_onlyApp->setChecked(last.onlyApp);
    m_stopFirst->setChecked(last.stopFirst);
    for (const AppLaunch::Extra &e : last.extras)
        addExtraRow(e);
    setDevice(QString());
    ResourceDialogStyle::apply(this);
    resize(qMax(width(), 620), height());
}

void LaunchDialog::fillActivities()
{
    const QString keep = m_activity->currentData().toString();
    m_activity->clear();
    for (const AndroidProject::Activity &a : m_targets.activities) {
        QStringList notes;
        if (a.launcher)
            notes << tr("launcher");
        if (a.alias)
            notes << tr("alias");
        if (!a.isExported())
            notes << tr("not exported");
        if (!a.enabled)
            notes << tr("disabled");
        const QString name = AppLaunch::shortName(a.name, m_targets.ns);
        m_activity->addItem(notes.isEmpty() ? name : QStringLiteral("%1  (%2)").arg(name, notes.join(QStringLiteral(", "))), a.name);
    }
    int at = m_activity->findData(keep);
    if (at < 0)
        for (int i = 0; i < m_targets.activities.size(); ++i)
            if (m_targets.activities.at(i).launcher)
                at = i;
    if (at >= 0)
        m_activity->setCurrentIndex(at);
    if (m_targets.activities.isEmpty()) {
        m_activity->addItem(tr("No activities in the manifest"));
        m_activity->setEnabled(false);
    } else {
        m_activity->setEnabled(true);
    }
}

void LaunchDialog::setTargets(const Targets &targets)
{
    m_targets = targets;
    const QSignalBlocker b1(m_activity), b2(m_link);
    fillActivities();
    const QString text = m_link->currentText();
    m_link->clear();
    m_link->addItems(targets.links);
    m_link->setEditText(text);
    refresh();
}

void LaunchDialog::addExtraRow(const AppLaunch::Extra &extra)
{
    const QSignalBlocker block(m_extras);
    const int row = m_extras->rowCount();
    m_extras->insertRow(row);
    m_extras->setItem(row, 0, new QTableWidgetItem(extra.key));
    auto *type = new QComboBox(m_extras);
    type->addItems(AppLaunch::extraTypes());
    type->setCurrentText(extra.type.isEmpty() ? QStringLiteral("string") : extra.type);
    connect(type, &QComboBox::currentIndexChanged, this, &LaunchDialog::edited);
    m_extras->setCellWidget(row, 1, type);
    m_extras->setItem(row, 2, new QTableWidgetItem(extra.value));
    refresh();
}

AppLaunch::Request LaunchDialog::request() const
{
    AppLaunch::Request r;
    r.appId = m_targets.appId;
    if (m_byActivity->isChecked())
        r.activity = m_activity->currentData().toString();
    else
        r.uri = m_link->currentText().trimmed();
    r.onlyApp = m_onlyApp->isChecked();
    r.stopFirst = m_stopFirst->isChecked();
    for (int row = 0; row < m_extras->rowCount(); ++row) {
        const QString key = m_extras->item(row, 0) ? m_extras->item(row, 0)->text().trimmed() : QString();
        const QString value = m_extras->item(row, 2) ? m_extras->item(row, 2)->text() : QString();
        auto *type = qobject_cast<QComboBox *>(m_extras->cellWidget(row, 1));
        if (key.isEmpty() && value.isEmpty())
            continue; // an empty row just added
        r.extras << AppLaunch::Extra{key, type ? type->currentText() : QStringLiteral("string"), value};
    }
    return r;
}

void LaunchDialog::setDevice(const QString &label)
{
    m_device = label;
    refresh();
}

void LaunchDialog::setBusy(bool busy)
{
    m_busy = busy;
    if (busy) {
        m_result->setStyleSheet(QString());
        m_result->setText(tr("Launching on %1…").arg(m_device));
        m_result->show();
    }
    refresh();
}

void LaunchDialog::setResult(const AppLaunch::Outcome &outcome)
{
    m_busy = false;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_result->setStyleSheet(outcome.ok ? QString() : QStringLiteral("color: %1;").arg(t.danger.name()));
    m_result->setText(outcome.message);
    m_result->show();
    refresh();
}

void LaunchDialog::edited()
{
    if (!m_busy)
        m_result->hide(); // it was about the form before this change
    refresh();
}

void LaunchDialog::refresh()
{
    const AppLaunch::Request r = request();
    m_where->setText(m_device.isEmpty() ? tr("No device is online: connect one or start an emulator from the Android bar's device menu.")
                                        : tr("Starts %1 on %2.").arg(m_targets.appId.isEmpty() ? tr("the app") : m_targets.appId, m_device));
    m_onlyApp->setEnabled(m_byLink->isChecked());
    QString note;
    if (m_byActivity->isChecked()) {
        const int i = m_activity->currentIndex();
        if (i >= 0 && i < m_targets.activities.size()) {
            const AndroidProject::Activity &a = m_targets.activities.at(i);
            if (!a.isExported())
                note = tr("Not exported: Android lets only the app itself start it, so am start is refused (except as root: adb root on an emulator "
                          "without Google Play).");
            else if (!a.enabled)
                note = tr("Disabled in the manifest (android:enabled=\"false\"): it cannot start until the app enables it.");
        }
    }
    m_activityNote->setText(note);
    m_activityNote->setVisible(!note.isEmpty());
    m_command->setText(QStringLiteral("adb shell ") + AppLaunch::shellCommand(r));
    m_command->setCursorPosition(0); // the start of the line, not its end
    m_launch->setEnabled(!m_device.isEmpty() && !m_busy);
}
