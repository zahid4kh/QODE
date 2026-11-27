#include "android/BuildSizeDialog.h"

#include "android/ResourceDialogStyle.h"
#include "dialogs/FileDialogs.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSet>
#include <QTabWidget>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace {

enum Column { Name, InFile, Unpacked, Change, Detail };
enum Role { SortRole = Qt::UserRole + 1 };

// Sorts the size columns by their numbers, the others by text.
class Item : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const int c = treeWidget() ? treeWidget()->sortColumn() : 0;
        const QVariant a = data(c, SortRole), b = other.data(c, SortRole);
        if (a.isValid() && b.isValid())
            return a.toLongLong() < b.toLongLong();
        return text(c).compare(other.text(c), Qt::CaseInsensitive) < 0;
    }
};

QTreeWidget *makeTree(QWidget *parent, const QString &first)
{
    auto *t = new QTreeWidget(parent);
    t->setRootIsDecorated(false);
    t->setUniformRowHeights(true);
    t->setAlternatingRowColors(true);
    t->setTextElideMode(Qt::ElideMiddle); // a cut library keeps its artifact's end: "com.google…mlkit-barcode-scanning"
    t->setHeaderLabels({first, QObject::tr("In file"), QObject::tr("Unpacked"), QObject::tr("Change"), QObject::tr("Details")});
    t->header()->setStretchLastSection(true);
    t->header()->setSectionResizeMode(Name, QHeaderView::Interactive);
    t->setColumnWidth(Name, 360);
    t->setColumnWidth(InFile, 90);
    t->setColumnWidth(Unpacked, 90);
    t->setColumnWidth(Change, 100);
    t->setSortingEnabled(true);
    t->sortByColumn(InFile, Qt::DescendingOrder);
    return t;
}

QString when(qint64 ms)
{
    return QLocale().toString(QDateTime::fromMSecsSinceEpoch(ms), QLocale::ShortFormat);
}

} // namespace

BuildSizeDialog::BuildSizeDialog(std::function<BuildSize::Inputs(const QString &)> inputsFor, std::function<QString(const BuildSize::Inputs &)> keyFor,
                                 QWidget *parent)
    : QDialog(parent), m_inputsFor(std::move(inputsFor)), m_keyFor(std::move(keyFor))
{
    setWindowTitle(tr("Build Size"));
    resize(980, 680);
    auto *layout = new QVBoxLayout(this);
    m_title = new QLabel(this);
    m_title->setObjectName(QStringLiteral("dialogTitle"));
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_title);
    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::RichText);
    layout->addWidget(m_summary);
    m_changes = new QLabel(this);
    m_changes->setWordWrap(true);
    m_changes->setTextFormat(Qt::RichText);
    m_changes->setObjectName(QStringLiteral("card"));
    m_changes->setMargin(10);
    m_changes->hide();
    layout->addWidget(m_changes);

    m_tabs = new QTabWidget(this);
    m_categories = makeTree(this, tr("Category"));
    m_tabs->addTab(m_categories, tr("Overview"));
    auto *libPage = new QWidget(this);
    auto *libLayout = new QVBoxLayout(libPage);
    libLayout->setContentsMargins(0, 6, 0, 0);
    m_filter = new QLineEdit(libPage);
    m_filter->setPlaceholderText(tr("Filter libraries"));
    m_filter->setClearButtonEnabled(true);
    libLayout->addWidget(m_filter);
    m_libraries = makeTree(libPage, tr("Library (code and native libraries)"));
    libLayout->addWidget(m_libraries);
    m_tabs->addTab(libPage, tr("Libraries"));
    m_resources = makeTree(this, tr("Resources"));
    m_tabs->addTab(m_resources, tr("Resources"));
    m_natives = makeTree(this, tr("Native library"));
    m_tabs->addTab(m_natives, tr("Native Libraries"));
    m_files = makeTree(this, tr("File in the archive"));
    m_tabs->addTab(m_files, tr("Largest Files"));
    layout->addWidget(m_tabs, 1);
    connect(m_filter, &QLineEdit::textChanged, this, &BuildSizeDialog::filterLibraries);

    m_notes = new QLabel(this);
    m_notes->setObjectName(QStringLiteral("mutedLabel"));
    m_notes->setWordWrap(true);
    layout->addWidget(m_notes);

    auto *buttons = new QHBoxLayout;
    m_openBtn = new QPushButton(tr("Open Another File…"), this);
    m_folderBtn = new QPushButton(tr("Show in Folder"), this);
    m_copyBtn = new QPushButton(tr("Copy as Markdown"), this);
    auto *close = new QPushButton(tr("Close"), this);
    buttons->addWidget(m_openBtn);
    buttons->addStretch(1);
    buttons->addWidget(m_folderBtn);
    buttons->addWidget(m_copyBtn);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_folderBtn, &QPushButton::clicked, this, [this] { emit showInFolderRequested(m_report.file); });
    connect(m_copyBtn, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(BuildSize::markdown(m_report, m_previous));
        m_copyBtn->setText(tr("Copied"));
    });
    connect(m_openBtn, &QPushButton::clicked, this, [this] {
        const QString dir = m_report.file.isEmpty() ? QDir::homePath() : QFileInfo(m_report.file).absolutePath();
        const QString file = FileDialogs::getOpenFileName(this, tr("Analyze APK / Bundle Size"), dir, tr("Android packages (*.apk *.aab)"));
        if (!file.isEmpty())
            analyze(file);
    });
    m_folderBtn->setEnabled(false);
    m_copyBtn->setEnabled(false);
    for (QPushButton *b : findChildren<QPushButton *>())
        b->setAutoDefault(false);
    ResourceDialogStyle::apply(this);
}

void BuildSizeDialog::analyze(const QString &file)
{
    const int generation = ++m_generation;
    m_title->setText(QFileInfo(file).fileName());
    m_summary->setText(tr("Reading %1…").arg(QDir::toNativeSeparators(file).toHtmlEscaped()));
    m_changes->hide();
    m_folderBtn->setEnabled(false);
    m_copyBtn->setEnabled(false);
    const BuildSize::Inputs inputs = m_inputsFor(file);
    const QString key = m_keyFor(inputs);
    struct Result {
        BuildSize::Report report, previous;
    };
    auto result = std::make_shared<Result>();
    QThread *thread = QThread::create([result, inputs, key] {
        result->report = BuildSize::analyze(inputs);
        if (result->report.isValid() && !key.isEmpty())
            result->previous = BuildSize::rememberAndPrevious(key, result->report);
    });
    connect(thread, &QThread::finished, this, [this, thread, result, generation] {
        thread->deleteLater();
        if (generation == m_generation)
            showReport(result->report, result->previous);
    });
    thread->start();
}

void BuildSizeDialog::showReport(const BuildSize::Report &r, const BuildSize::Report &prev)
{
    m_report = r;
    m_previous = prev;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_title->setText(QFileInfo(r.file).fileName());
    m_title->setToolTip(QDir::toNativeSeparators(r.file));
    if (!r.isValid()) {
        m_summary->setText(QStringLiteral("<span style='color:%1'>%2</span>").arg(t.danger.name(), r.error.toHtmlEscaped()));
        for (QTreeWidget *tree : {m_categories, m_libraries, m_resources, m_natives, m_files})
            tree->clear();
        m_notes->clear();
        return;
    }
    m_folderBtn->setEnabled(true);
    m_copyBtn->setEnabled(true);
    m_copyBtn->setText(tr("Copy as Markdown"));
    const bool diff = prev.fileSize > 0;
    auto deltaHtml = [&t](qint64 d) {
        if (d == 0)
            return tr("no change");
        return QStringLiteral("<span style='color:%1'>%2</span>").arg((d > 0 ? t.danger : t.success).name(), BuildSize::deltaText(d));
    };
    QString summary = tr("<b>%1</b> in the file · built %2").arg(BuildSize::sizeText(r.fileSize), when(r.builtAt));
    if (diff)
        summary += QStringLiteral(" · ") + tr("%1 since the build of %2").arg(deltaHtml(r.fileSize - prev.fileSize), when(prev.builtAt));
    else
        summary += QStringLiteral(" · ") + tr("the first build QODE saw of this variant: the next one is compared with it");
    const QString dexFiles = r.dexFiles == 1 ? tr("1 dex file") : tr("%1 dex files").arg(r.dexFiles);
    summary += QStringLiteral("<br>") + tr("%1 classes and %2 methods in %3").arg(QLocale().toString(r.classes), QLocale().toString(r.methods), dexFiles);
    if (r.bundle)
        summary += QStringLiteral("<br>") + tr("A bundle: Google Play makes an APK per device from it (one ABI, one screen density, one "
                                               "language set), so what a phone downloads is smaller than this file.");
    m_summary->setText(summary);

    // The biggest changes: libraries (code + native) and the other categories, by how much they moved.
    if (diff) {
        struct Change {
            QString label, note;
            qint64 delta;
        };
        QList<Change> changes;
        QHash<QString, BuildSize::Row> before;
        for (const BuildSize::Row &x : prev.libraries)
            before.insert(x.key, x);
        QSet<QString> seen;
        for (const BuildSize::Row &x : r.libraries) {
            seen.insert(x.key);
            const auto it = before.constFind(x.key);
            if (it == before.constEnd())
                changes << Change{x.label, tr("new%1").arg(x.version.isEmpty() ? QString() : QLatin1Char(' ') + x.version), x.size};
            else if (x.size != it->size)
                changes << Change{x.label,
                                  it->version != x.version && !x.version.isEmpty() && !it->version.isEmpty()
                                      ? QStringLiteral("%1 → %2").arg(it->version, x.version)
                                      : QString(),
                                  x.size - it->size};
        }
        for (const BuildSize::Row &x : prev.libraries)
            if (!seen.contains(x.key))
                changes << Change{x.label, tr("removed"), -x.size};
        QHash<QString, qint64> catBefore;
        for (const BuildSize::Row &x : prev.categories)
            catBefore.insert(x.key, x.size);
        for (const BuildSize::Row &x : r.categories)
            if (x.key != QLatin1String("code") && x.key != QLatin1String("native") && x.key != QLatin1String("metadata")
                && x.size != catBefore.value(x.key))
                changes << Change{x.label, QString(), x.size - catBefore.value(x.key)};
        std::sort(changes.begin(), changes.end(), [](const Change &a, const Change &b) { return qAbs(a.delta) > qAbs(b.delta); });
        // A library that only moved a few KB did not change: the shared parts of the dex (strings, ids) are split
        // between the classes again in every build. New and removed libraries always show.
        QString html = QStringLiteral("<b>%1</b><table cellspacing='0' cellpadding='2'>").arg(tr("What changed since the previous build"));
        int shown = 0;
        for (const Change &c : std::as_const(changes)) {
            if (shown >= 8)
                break;
            if (qAbs(c.delta) < 10 * 1024 && c.note != tr("removed") && !c.note.startsWith(tr("new")))
                continue;
            html += QStringLiteral("<tr><td align='right' style='padding-right:12px'>%1</td><td>%2</td><td style='color:%3; padding-left:8px'>%4</td></tr>")
                        .arg(deltaHtml(c.delta), c.label.toHtmlEscaped(), t.textMuted.name(), c.note.toHtmlEscaped());
            ++shown;
        }
        html += QStringLiteral("</table>");
        if (shown == 0)
            html = tr("No library or part of the app changed by more than 10 KB since the previous build.");
        m_changes->setText(html);
        m_changes->show();
    } else {
        m_changes->hide();
    }

    fill(m_categories, r.categories, prev.categories, diff, false);
    fill(m_libraries, r.libraries, prev.libraries, diff, true);
    fill(m_resources, r.resources, prev.resources, diff, true);
    fill(m_natives, r.natives, prev.natives, diff, true);
    fill(m_files, r.largest, prev.largest, diff, false);
    filterLibraries(m_filter->text());
    QStringList notes{r.mappingNote, r.librariesNote};
    notes.removeAll(QString());
    m_notes->setText(notes.join(QStringLiteral(" · ")) + QStringLiteral(" · ")
                     + tr("Library sizes are estimates: shared parts of the dex files (strings, type lists) are split between the classes."));
}

void BuildSizeDialog::fill(QTreeWidget *tree, const QList<BuildSize::Row> &rows, const QList<BuildSize::Row> &before, bool diff, bool withRemoved)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    tree->setSortingEnabled(false);
    tree->clear();
    tree->setColumnHidden(Change, !diff);
    QHash<QString, BuildSize::Row> old;
    for (const BuildSize::Row &x : before)
        old.insert(x.key, x);
    QSet<QString> seen;
    auto add = [&](const BuildSize::Row &x, qint64 delta, const QString &change, bool removed) {
        auto *item = new Item(tree);
        item->setText(Name, x.label);
        item->setToolTip(Name, x.key);
        item->setText(InFile, removed ? QStringLiteral("—") : BuildSize::sizeText(x.size));
        item->setData(InFile, SortRole, removed ? qint64(0) : x.size);
        item->setText(Unpacked, removed ? QStringLiteral("—") : BuildSize::sizeText(x.raw));
        item->setData(Unpacked, SortRole, removed ? qint64(0) : x.raw);
        item->setText(Change, change);
        item->setData(Change, SortRole, delta);
        if (delta != 0)
            item->setForeground(Change, delta > 0 ? t.danger : t.success);
        item->setText(Detail, x.detail);
        for (int c : {InFile, Unpacked, Change})
            item->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
        if (removed)
            item->setForeground(Name, t.textMuted);
    };
    for (const BuildSize::Row &x : rows) {
        seen.insert(x.key);
        const auto it = old.constFind(x.key);
        if (!diff)
            add(x, 0, QString(), false);
        else if (it == old.constEnd())
            add(x, x.size, tr("new"), false);
        else
            add(x, x.size - it->size, x.size == it->size ? QString() : BuildSize::deltaText(x.size - it->size), false);
    }
    if (diff && withRemoved)
        for (const BuildSize::Row &x : before)
            if (!seen.contains(x.key)) {
                BuildSize::Row gone = x;
                gone.label = tr("%1 (removed)").arg(x.label);
                add(gone, -x.size, BuildSize::deltaText(-x.size), true);
            }
    tree->setSortingEnabled(true);
    // The names as wide as they need (360 px at least), leaving the details 240 px.
    const int others = tree->columnWidth(InFile) + tree->columnWidth(Unpacked) + (diff ? tree->columnWidth(Change) : 0);
    const int room = tree->viewport()->width() - others - 240;
    tree->setColumnWidth(Name, qMax(360, qMin(static_cast<QAbstractItemView *>(tree)->sizeHintForColumn(Name) + 16, room)));
}

void BuildSizeDialog::filterLibraries(const QString &text)
{
    for (int i = 0; i < m_libraries->topLevelItemCount(); ++i) {
        QTreeWidgetItem *it = m_libraries->topLevelItem(i);
        it->setHidden(!text.isEmpty() && !it->text(Name).contains(text, Qt::CaseInsensitive) && !it->text(Detail).contains(text, Qt::CaseInsensitive));
    }
}
