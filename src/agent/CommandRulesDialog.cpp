#include "CommandRulesDialog.h"
#include "agent/CommandRules.h"
#include "settings/SettingsManager.h"

#include <QDialogButtonBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

namespace agent {

namespace {

void addItem(QListWidget *list, const QString &text)
{
    for (int i = 0; i < list->count(); ++i)
        if (list->item(i)->text() == text)
            return;
    auto *item = new QListWidgetItem(text, list);
    item->setFlags(item->flags() | Qt::ItemIsEditable);
}

QStringList itemsOf(const QListWidget *list)
{
    QStringList out;
    for (int i = 0; i < list->count(); ++i) {
        const QString p = list->item(i)->text().simplified();
        if (!p.isEmpty() && !out.contains(p))
            out << p;
    }
    return out;
}

} // namespace

CommandRulesDialog::CommandRulesDialog(bool hasProject, const QStringList &chatGrants, QWidget *parent)
    : QDialog(parent), m_hasProject(hasProject)
{
    setWindowTitle(tr("Command Permissions"));
    resize(620, 560);
    auto *layout = new QVBoxLayout(this);
    auto *info = new QLabel(tr("Commands QODE runs without asking you, and commands it always asks about. An entry is the start of a "
                               "command: <b>npm test</b> also covers <b>npm test -- --watch=false</b>. A command line made of several "
                               "parts (<b>&amp;&amp;</b>, <b>|</b>, <b>;</b>) runs without asking only when every part is allowed. "
                               "Lines with <b>$( )</b>, backticks, redirection into a file, <b>eval</b> or a secret file always ask."),
                            this);
    info->setWordWrap(true);
    layout->addWidget(info);

    auto *tabs = new QTabWidget(this);
    if (hasProject)
        tabs->addTab(page(true), tr("This Project"));
    tabs->addTab(page(false), tr("All Projects"));
    layout->addWidget(tabs, 1);

    if (!chatGrants.isEmpty()) {
        auto *chat = new QLabel(tr("The open chat also allows: %1 (until a new chat).").arg(chatGrants.join(QStringLiteral(", ")).toHtmlEscaped()), this);
        chat->setWordWrap(true);
        layout->addWidget(chat);
    }
    auto *blocked = new QLabel(tr("Always blocked, whatever the lists say: sudo and other privileged commands, disk formatting, power "
                                  "commands, recursive deletes of a drive, the home folder or the project root, piping downloads into a "
                                  "shell, credential folders, git push and QODE's own keys."),
                               this);
    blocked->setWordWrap(true);
    blocked->setEnabled(false); // read-only, shown muted
    layout->addWidget(blocked);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

QWidget *CommandRulesDialog::page(bool project)
{
    auto *w = new QWidget(this);
    auto *l = new QVBoxLayout(w);
    for (bool allow : {true, false}) {
        auto *box = new QGroupBox(allow ? tr("Run without asking") : tr("Always ask (wins over the list above)"), w);
        auto *row = new QHBoxLayout(box);
        auto *list = new QListWidget(box);
        list->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        for (const QString &p : SettingsManager::instance().commandRules(project, allow))
            addItem(list, p);
        m_lists[project][allow] = list;
        row->addWidget(list, 1);
        auto *side = new QVBoxLayout;
        auto *add = new QPushButton(tr("Add"), box);
        add->setToolTip(tr("Adds an entry to type a command into, e.g. npm test or ./gradlew test"));
        auto *remove = new QPushButton(tr("Remove"), box);
        side->addWidget(add);
        side->addWidget(remove);
        if (allow) {
            auto *suggested = new QPushButton(tr("Add Read-Only Ones"), box);
            suggested->setToolTip(CommandRules::suggested().join(QStringLiteral(", ")));
            connect(suggested, &QPushButton::clicked, list, [list] {
                for (const QString &p : CommandRules::suggested())
                    addItem(list, p);
            });
            side->addWidget(suggested);
        }
        side->addStretch(1);
        row->addLayout(side);
        connect(add, &QPushButton::clicked, list, [list] {
            auto *item = new QListWidgetItem(QString(), list);
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            list->setCurrentItem(item);
            list->editItem(item);
        });
        connect(remove, &QPushButton::clicked, list, [list] { qDeleteAll(list->selectedItems()); });
        l->addWidget(box, 1);
    }
    return w;
}

void CommandRulesDialog::save() const
{
    for (bool project : {true, false}) {
        if (project && !m_hasProject)
            continue;
        for (bool allow : {true, false})
            SettingsManager::instance().setCommandRules(project, allow, itemsOf(m_lists[project][allow]));
    }
}

} // namespace agent
