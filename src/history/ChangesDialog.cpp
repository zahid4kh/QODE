#include "ChangesDialog.h"

#include "git/DiffPane.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>

ChangesDialog::ChangesDialog(const QString &title, const QString &oldTitle, const QString &newTitle, const QVector<File> &files,
                             QWidget *parent)
    : QDialog(parent, Qt::Window)
    , m_files(files)
    , m_oldTitle(oldTitle)
    , m_newTitle(newTitle)
{
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1280, 760);
    setWindowTitle(title);

    auto *heading = new QLabel(tr("%n file(s) changed", nullptr, int(files.size())), this);
    heading->setObjectName(QStringLiteral("panelTitle"));
    m_stats = new QLabel(this);
    m_stats->setObjectName(QStringLiteral("emptyText"));
    m_prev = new QPushButton(tr("▲ Previous"), this);
    m_next = new QPushButton(tr("▼ Next"), this);
    m_prev->setAutoDefault(false); // Return does not step through the changes
    m_next->setAutoDefault(false);

    m_bar = new QHBoxLayout;
    m_bar->setContentsMargins(8, 6, 8, 6);
    m_bar->addWidget(m_stats, 1);
    m_bar->addWidget(m_prev);
    m_bar->addWidget(m_next);

    m_list = new QListWidget(this);
    for (const File &f : files) {
        QString text = f.display;
        if (f.added)
            text += tr("  (new)");
        else if (f.removed)
            text += tr("  (deleted)");
        auto *item = new QListWidgetItem(text, m_list);
        item->setToolTip(f.path);
    }
    m_pane = new DiffPane(this);

    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);
    rightLayout->addLayout(m_bar);
    rightLayout->addWidget(m_pane, 1);

    auto *split = new QSplitter(Qt::Horizontal, this);
    split->setChildrenCollapsible(false);
    split->addWidget(m_list);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    split->setSizes({300, 980});

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(heading);
    root->addWidget(split, 1);

    connect(m_list, &QListWidget::currentRowChanged, this, &ChangesDialog::showFile);
    connect(m_prev, &QPushButton::clicked, this, [this] { m_pane->gotoChange(false); });
    connect(m_next, &QPushButton::clicked, this, [this] { m_pane->gotoChange(true); });
    if (!files.isEmpty())
        m_list->setCurrentRow(0);
    else
        m_pane->setMessage(tr("No changes."));
}

QPushButton *ChangesDialog::addButton(const QString &text, const QString &toolTip)
{
    auto *b = new QPushButton(text, this);
    b->setToolTip(toolTip);
    b->setAutoDefault(false);
    m_bar->addWidget(b);
    return b;
}

void ChangesDialog::showFile(int row)
{
    if (row < 0 || row >= m_files.size())
        return;
    const File &f = m_files.at(row);
    if (f.missing) {
        m_pane->setMessage(tr("One side of this file is no longer in the local history (it keeps 100 versions a file, for 30 days)."));
        m_stats->clear();
        m_prev->setEnabled(false);
        m_next->setEnabled(false);
        return;
    }
    m_pane->setTitles(f.added ? tr("(not there yet)") : m_oldTitle, f.removed ? tr("(deleted)") : m_newTitle);
    const DiffPane::Stats st = m_pane->setTexts(f.before, f.after);
    m_pane->firstChange();
    m_stats->setText(st.hunks == 0 ? tr("No differences in the text.")
                                   : tr("%n change(s):  +%1  −%2", nullptr, st.hunks).arg(st.added).arg(st.removed));
    m_prev->setEnabled(st.hunks > 0);
    m_next->setEnabled(st.hunks > 0);
}
