#include "android/ValuesTable.h"

#include "android/AndroidResources.h"
#include "android/NewResourceDialog.h"
#include "android/ResourcePreview.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

enum Role { RoleRaw = Qt::UserRole + 1 };

const QStringList &quantities()
{
    static const QStringList q{QStringLiteral("zero"), QStringLiteral("one"), QStringLiteral("two"),
                               QStringLiteral("few"), QStringLiteral("many"), QStringLiteral("other")};
    return q;
}

// "de", "pt-rBR", "b+sr+Latn" as the first qualifiers: a language folder.
bool isLocaleFolder(const QString &folder)
{
    static const QRegularExpression re(QStringLiteral("^values-(?:[a-z]{2,3}(?:-r[A-Z]{2})?|b\\+[a-z]{2,3}(?:\\+\\w+)*)(?:-|$)"));
    return re.match(folder).hasMatch();
}

// The QLocale name of a language folder: "pt-rBR" → "pt_BR", "b+sr+Latn" → "sr_Latn".
QString localeName(const QString &folder)
{
    const QString q = folder.section(QLatin1Char('-'), 1);
    if (q.startsWith(QLatin1String("b+")))
        return q.mid(2).section(QLatin1Char('-'), 0, 0).replace(QLatin1Char('+'), QLatin1Char('_'));
    const QStringList parts = q.split(QLatin1Char('-'));
    QString name = parts.value(0);
    if (parts.size() > 1 && parts[1].startsWith(QLatin1Char('r')) && parts[1].size() == 3)
        name += QLatin1Char('_') + parts[1].mid(1);
    return name;
}

// Lets the table edit the raw value (RoleRaw) while it shows something else, and hands the result to `commit` instead of
// writing it into the model: the files are the model.
class Delegate : public QStyledItemDelegate
{
public:
    Delegate(std::function<void(int, int, const QString &)> commit, QObject *parent)
        : QStyledItemDelegate(parent)
        , m_commit(std::move(commit))
    {
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (auto *le = qobject_cast<QLineEdit *>(editor))
            le->setText(index.data(RoleRaw).toString());
        else
            QStyledItemDelegate::setEditorData(editor, index);
    }
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override
    {
        if (auto *le = qobject_cast<QLineEdit *>(editor)) {
            const QString text = le->text();
            if (text != index.data(RoleRaw).toString()) {
                const int row = index.row(), column = index.column();
                QTimer::singleShot(0, editor->parent(), [commit = m_commit, row, column, text] { commit(row, column, text); });
            }
        }
    }

private:
    std::function<void(int, int, const QString &)> m_commit;
};

} // namespace

bool ValuesTable::modeOf(const QString &text, Mode *mode)
{
    const ResourceXml::File f = ResourceXml::parse(text);
    if (!f.valid)
        return false;
    int strings = 0, colors = 0, dimens = 0;
    for (const ResourceXml::Entry &e : f.entries) {
        if (e.type == QLatin1String("string") || e.type == QLatin1String("plurals"))
            ++strings;
        else if (e.type == QLatin1String("color"))
            ++colors;
        else if (e.type == QLatin1String("dimen"))
            ++dimens;
    }
    // An empty values file in a language folder (just added) is a strings file.
    if (!strings && !colors && !dimens)
        return false;
    if (strings >= colors && strings >= dimens)
        *mode = Mode::Strings;
    else if (colors >= dimens)
        *mode = Mode::Colors;
    else
        *mode = Mode::Dimens;
    return true;
}

ValuesTable::ValuesTable(Mode mode, const QString &resDir, Hooks hooks, QWidget *parent)
    : QWidget(parent)
    , m_mode(mode)
    , m_resDir(resDir)
    , m_hooks(std::move(hooks))
{
    auto button = [this](const QString &icon, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setObjectName(QStringLiteral("findBtn"));
        Icons::bind(b, icon);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setAutoRaise(true);
        b->setFixedSize(26, 26);
        return b;
    };
    m_filter = new QLineEdit(this);
    m_filter->setClearButtonEnabled(true);
    m_filter->setPlaceholderText(mode == Mode::Strings ? tr("Filter keys and text") : tr("Filter names and values"));
    m_filter->setMaximumWidth(320);
    m_addRow = button(QStringLiteral(":/new-icons/plus.svg"), mode == Mode::Strings ? tr("Add a String") : mode == Mode::Colors ? tr("Add a Color") : tr("Add a Dimension"));
    m_removeRow = button(QStringLiteral(":/new-icons/trash-2.svg"), tr("Remove the Selected Rows from Every Folder"));
    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("mutedLabel"));
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(8, 4, 8, 4);
    bar->setSpacing(4);
    bar->addWidget(m_filter, 1);
    if (mode == Mode::Strings) {
        m_missingOnly = new QCheckBox(tr("Missing translations only"), this);
        bar->addWidget(m_missingOnly);
        m_reviewOnly = new QCheckBox(tr("Needs review only"), this);
        m_reviewOnly->setToolTip(tr("Translations QODE filled in that nobody has checked yet"));
        m_reviewOnly->hide();
        bar->addWidget(m_reviewOnly);
        m_addLanguage = button(QStringLiteral(":/new-icons/globe.svg"), tr("Add a Language…"));
        m_translate = button(QStringLiteral(":/new-icons/sparkles.svg"), tr("Translate Missing…"));
        connect(m_missingOnly, &QCheckBox::toggled, this, &ValuesTable::applyFilter);
        connect(m_reviewOnly, &QCheckBox::toggled, this, &ValuesTable::applyFilter);
        connect(m_addLanguage, &QToolButton::clicked, this, &ValuesTable::addLanguage);
        connect(m_translate, &QToolButton::clicked, this, &ValuesTable::translateMissing);
    }
    bar->addWidget(m_summary);
    bar->addStretch();
    if (m_translate)
        bar->addWidget(m_translate);
    if (m_addLanguage)
        bar->addWidget(m_addLanguage);
    bar->addWidget(m_addRow);
    bar->addWidget(m_removeRow);

    m_table = new QTableWidget(this);
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->setSelectionBehavior(QAbstractItemView::SelectItems);
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    m_table->setWordWrap(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(SettingsManager::instance().scaled(26));
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setHighlightSections(false);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->setItemDelegate(new Delegate([this](int row, int column, const QString &text) { writeCell(row, column, text); }, m_table));

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addLayout(bar);
    if (mode == Mode::Strings) {
        m_status = new QLabel(this);
        m_status->setWordWrap(true);
        m_status->setContentsMargins(10, 0, 10, 4);
        m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_status->hide();
        lay->addWidget(m_status);
    }
    lay->addWidget(m_table, 1);

    m_poll = new QTimer(this);
    m_poll->setInterval(1500);
    connect(m_poll, &QTimer::timeout, this, &ValuesTable::reload);
    connect(m_filter, &QLineEdit::textChanged, this, &ValuesTable::applyFilter);
    connect(m_table, &QTableWidget::itemChanged, this, &ValuesTable::cellEdited);
    connect(m_table, &QTableWidget::customContextMenuRequested, this, &ValuesTable::showMenu);
    if (mode == Mode::Colors) // double-click picks a colour; typing (or F2) edits the text
        m_table->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
        if (m_mode == Mode::Colors && column > 0) {
            pickColor(row, column);
            return;
        }
        if (column != 0 || row < 0 || row >= m_rows.size())
            return;
        const Where w = find(QStringLiteral("values"), m_rows[row]);
        const Row &r = m_rows[row];
        Where any = w;
        for (int n = 0; any.file < 0 && n < m_folders.size(); ++n)
            any = find(m_folders[n], r);
        if (any.file >= 0 && m_hooks.open) {
            const FileData &fd = m_files[any.file];
            const int line = int(fd.text.left(fd.parsed.entries[any.entry].start).count(QLatin1Char('\n'))) + 1;
            m_hooks.open(fd.path, line, r.name);
        }
    });
    connect(m_addRow, &QToolButton::clicked, this, [this] {
        if (m_hooks.add)
            m_hooks.add(m_mode == Mode::Strings ? QStringLiteral("string") : m_mode == Mode::Colors ? QStringLiteral("color") : QStringLiteral("dimen"));
        reload();
    });
    connect(m_removeRow, &QToolButton::clicked, this, &ValuesTable::removeRows);
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] {
        m_signature = 0;
        reload();
    });
    reload();
}

void ValuesTable::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    reload();
    m_poll->start();
}

void ValuesTable::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    m_poll->stop();
}

bool ValuesTable::isTypeOfMode(const QString &type) const
{
    switch (m_mode) {
    case Mode::Strings: return type == QLatin1String("string") || type == QLatin1String("plurals");
    case Mode::Colors: return type == QLatin1String("color");
    case Mode::Dimens: return type == QLatin1String("dimen");
    }
    return false;
}

QString ValuesTable::folderTitle(const QString &folder) const
{
    if (folder == QLatin1String("values"))
        return tr("Default");
    const QString q = folder.section(QLatin1Char('-'), 1);
    if (q == QLatin1String("night"))
        return tr("Dark theme (night)");
    if (isLocaleFolder(folder)) {
        const QLocale loc(localeName(folder));
        if (loc.language() != QLocale::C) {
            return QStringLiteral("%1 (%2)").arg(QLocale::languageToString(loc.language()), q);
        }
    }
    return q;
}

void ValuesTable::reload()
{
    QList<FileData> files;
    const QDir res(m_resDir);
    for (const QString &folder : res.entryList({QStringLiteral("values"), QStringLiteral("values-*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        for (const QString &name : QDir(res.filePath(folder)).entryList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name)) {
            FileData fd;
            fd.path = QDir(res.filePath(folder)).filePath(name);
            fd.folder = folder;
            fd.text = m_hooks.text ? m_hooks.text(fd.path) : QString();
            fd.parsed = ResourceXml::parse(fd.text);
            if (fd.parsed.valid)
                files << fd;
        }
    }
    size_t sig = qHash(files.size());
    for (const FileData &fd : std::as_const(files))
        sig = sig * 31 + qHash(fd.path) + 7 * qHash(fd.text);
    if (sig == m_signature)
        return;
    m_signature = sig;
    m_files = files;
    rebuild();
}

ValuesTable::Where ValuesTable::find(const QString &folder, const Row &row) const
{
    Where w;
    for (int f = 0; f < m_files.size(); ++f) {
        if (m_files[f].folder != folder)
            continue;
        const QList<ResourceXml::Entry> &entries = m_files[f].parsed.entries;
        for (int e = 0; e < entries.size(); ++e) {
            if (entries[e].type != row.type || entries[e].name != row.name)
                continue;
            w.file = f;
            w.entry = e;
            if (!row.quantity.isEmpty())
                for (int i = 0; i < entries[e].items.size(); ++i)
                    if (entries[e].items[i].quantity == row.quantity)
                        w.item = i;
            return w;
        }
    }
    return w;
}

QString ValuesTable::fileFor(const QString &folder) const
{
    const QString usual = NewResourceDialog::defaultFile(m_mode == Mode::Strings ? QStringLiteral("string") : m_mode == Mode::Colors ? QStringLiteral("color") : QStringLiteral("dimen"));
    QString holder;
    for (const FileData &fd : m_files) {
        if (fd.folder != folder)
            continue;
        if (QFileInfo(fd.path).fileName() == usual)
            return fd.path;
        for (const ResourceXml::Entry &e : fd.parsed.entries)
            if (holder.isEmpty() && isTypeOfMode(e.type))
                holder = fd.path;
    }
    return holder.isEmpty() ? m_resDir + QLatin1Char('/') + folder + QLatin1Char('/') + usual : holder;
}

QString ValuesTable::cellText(const Where &w, bool *markup) const
{
    *markup = false;
    if (w.file < 0)
        return {};
    const FileData &fd = m_files[w.file];
    const ResourceXml::Entry &e = fd.parsed.entries[w.entry];
    int from = e.innerStart, to = e.innerEnd;
    if (w.item >= 0) {
        from = e.items[w.item].innerStart;
        to = e.items[w.item].innerEnd;
    } else if (e.type == QLatin1String("plurals")) {
        return {};
    }
    const QString raw = fd.text.mid(from, to - from);
    if (m_mode == Mode::Strings)
        return ResourceXml::unescape(raw, markup);
    return ResourceXml::plainValue(raw);
}

void ValuesTable::rebuild()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    // Keep the current cell and the scroll position.
    QString currentKey, currentFolder;
    if (QTableWidgetItem *cur = m_table->currentItem(); cur && cur->row() < m_rows.size()) {
        const Row &r = m_rows[cur->row()];
        currentKey = r.type + QLatin1Char('/') + r.name + QLatin1Char('/') + r.quantity;
        const int fc = m_mode == Mode::Strings ? 2 : 1;
        currentFolder = cur->column() >= fc ? m_folders.value(cur->column() - fc) : QString::number(cur->column());
    }
    const int scroll = m_table->verticalScrollBar()->value();

    // Columns: the default folder, then the folders that hold values of this kind (and language folders with a strings
    // file, so a language just added shows).
    m_folders = {QStringLiteral("values")};
    for (const FileData &fd : std::as_const(m_files)) {
        if (m_folders.contains(fd.folder))
            continue;
        bool has = m_mode == Mode::Strings && isLocaleFolder(fd.folder) && QFileInfo(fd.path).fileName() == QLatin1String("strings.xml");
        for (const ResourceXml::Entry &e : fd.parsed.entries)
            has = has || isTypeOfMode(e.type);
        if (has)
            m_folders << fd.folder;
    }
    std::sort(m_folders.begin() + 1, m_folders.end());

    // Rows: the default folder's order first, then names only other folders have.
    m_rows.clear();
    QSet<QString> seen;
    auto addRows = [&](const ResourceXml::Entry &e, const QString &folder) {
        const QString key = e.type + QLatin1Char('/') + e.name;
        if (seen.contains(key))
            return;
        seen.insert(key);
        if (e.type == QLatin1String("plurals")) {
            QSet<QString> qs;
            for (const FileData &fd : std::as_const(m_files))
                if (const ResourceXml::Entry *p = fd.parsed.find(e.type, e.name))
                    for (const ResourceXml::Item &i : p->items)
                        qs.insert(i.quantity);
            if (qs.isEmpty())
                qs.insert(QStringLiteral("other"));
            for (const QString &q : quantities())
                if (qs.contains(q))
                    m_rows.append({e.type, e.name, q, e.translatable()});
        } else {
            m_rows.append({e.type, e.name, QString(), e.translatable()});
        }
        Q_UNUSED(folder)
    };
    for (const QString &folder : std::as_const(m_folders))
        for (const FileData &fd : std::as_const(m_files))
            if (fd.folder == folder)
                for (const ResourceXml::Entry &e : fd.parsed.entries)
                    if (isTypeOfMode(e.type) && !e.name.isEmpty())
                        addRows(e, folder);
    // An untranslatable mark lives on the default declaration.
    for (Row &r : m_rows) {
        const Where w = find(QStringLiteral("values"), r);
        if (w.file >= 0)
            r.translatable = m_files[w.file].parsed.entries[w.entry].translatable();
    }

    // "Needs review" marks of names that still have a text in their folder (the others are dropped for good).
    m_review.clear();
    int toReview = 0;
    if (m_mode == Mode::Strings && m_hooks.review) {
        for (int c = 1; c < m_folders.size(); ++c) {
            const QStringList marked = m_hooks.review(m_folders[c]);
            if (marked.isEmpty())
                continue;
            QStringList kept;
            for (const QString &name : marked)
                for (const FileData &fd : std::as_const(m_files))
                    if (fd.folder == m_folders[c] && (fd.parsed.find(QStringLiteral("string"), name) || fd.parsed.find(QStringLiteral("plurals"), name))) {
                        kept << name;
                        break;
                    }
            if (kept.size() != marked.size() && m_hooks.setReview)
                m_hooks.setReview(m_folders[c], kept);
            m_review.insert(m_folders[c], QSet<QString>(kept.begin(), kept.end()));
        }
    }
    QColor reviewBg = t.accent;
    reviewBg.setAlpha(t.dark ? 48 : 36);
    const QIcon reviewIcon = Icons::tinted(QStringLiteral(":/new-icons/eye.svg"), t.accent);

    m_filling = true;
    const int fc = m_mode == Mode::Strings ? 2 : 1;
    m_table->clear();
    m_table->setColumnCount(fc + int(m_folders.size()));
    m_table->setRowCount(int(m_rows.size()));
    QStringList headers{m_mode == Mode::Strings ? tr("Key") : tr("Name")};
    if (m_mode == Mode::Strings)
        headers << tr("Fixed");
    QList<int> missing(m_folders.size(), 0);
    QColor missBg = t.warning;
    missBg.setAlpha(t.dark ? 46 : 40);
    QColor errBg = t.danger;
    errBg.setAlpha(t.dark ? 46 : 40);
    const qreal dpr = devicePixelRatioF();
    QTableWidgetItem *restore = nullptr;
    for (int r = 0; r < m_rows.size(); ++r) {
        const Row &row = m_rows[r];
        auto *key = new QTableWidgetItem(row.quantity.isEmpty() ? row.name : QStringLiteral("%1 · %2").arg(row.name, row.quantity));
        key->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        key->setToolTip(tr("R.%1.%2 — double-click to open its declaration").arg(row.type, AndroidResources::field(row.name)));
        if (!row.quantity.isEmpty())
            key->setForeground(t.editorFg);
        m_table->setItem(r, 0, key);
        if (m_mode == Mode::Strings) {
            auto *fixed = new QTableWidgetItem;
            fixed->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            fixed->setCheckState(row.translatable ? Qt::Unchecked : Qt::Checked);
            fixed->setToolTip(tr("Not translated (translatable=\"false\"): names and text that stay the same in every language"));
            m_table->setItem(r, 1, fixed);
        }
        QString defaultValue;
        for (int c = 0; c < m_folders.size(); ++c) {
            const QString &folder = m_folders[c];
            const Where w = find(folder, row);
            bool markup = false;
            const bool present = w.file >= 0 && (row.quantity.isEmpty() || w.item >= 0);
            const QString value = present ? cellText(w, &markup) : QString();
            if (c == 0)
                defaultValue = value;
            auto *cell = new QTableWidgetItem;
            Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable;
            QString shown = value;
            shown.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
            cell->setData(RoleRaw, shown);
            if (present) {
                cell->setText(shown);
                cell->setToolTip(QStringLiteral("%1/%2").arg(folder, QFileInfo(m_files[w.file].path).fileName()));
            }
            if (markup) {
                flags &= ~Qt::ItemIsEditable;
                QFont f = cell->font();
                f.setItalic(true);
                cell->setFont(f);
                cell->setToolTip(tr("Has markup (<b>, <xliff:g> …): edit it in the XML"));
            }
            if (m_mode == Mode::Strings && present && c > 0 && needsReview(folder, row.name)) {
                cell->setBackground(reviewBg);
                cell->setIcon(reviewIcon);
                cell->setToolTip(tr("Filled in by QODE: needs review (right-click > Mark Reviewed; editing it also counts)"));
                ++toReview;
            }
            if (m_mode == Mode::Strings && !present) {
                if (c == 0 && !row.quantity.isEmpty() && row.quantity != QLatin1String("other")) {
                    // A plural form another language needs (Polish "few"): the default language uses "other" there.
                    cell->setText(QStringLiteral("—"));
                    cell->setForeground(t.textMuted);
                    cell->setToolTip(tr("The default language has no \"%1\" form (\"other\" applies)").arg(row.quantity));
                } else if (c == 0) {
                    cell->setBackground(errBg);
                    cell->setToolTip(tr("No default text: the app fails for languages without this key"));
                } else if (row.translatable) {
                    cell->setBackground(missBg);
                    cell->setToolTip(tr("Missing translation: the default text is shown"));
                    ++missing[c];
                } else {
                    flags &= ~Qt::ItemIsEditable;
                    cell->setText(QStringLiteral("—"));
                    cell->setForeground(t.textMuted);
                    cell->setToolTip(tr("Not translated"));
                }
            }
            if (m_mode != Mode::Strings && !present && c > 0 && !defaultValue.isEmpty()) {
                cell->setText(defaultValue); // what the default folder gives here
                cell->setForeground(t.textMuted);
                cell->setToolTip(tr("Not set in %1: the default value applies").arg(folder));
            }
            if (m_mode == Mode::Colors) {
                cell->setToolTip(cell->toolTip() + (cell->toolTip().isEmpty() ? QString() : QStringLiteral("\n")) +
                                 tr("Double-click to pick a colour, type to edit the value"));
                const QString v = present ? value : defaultValue;
                const QColor color = m_hooks.color ? m_hooks.color(v) : AndroidResources::parseHex(v);
                if (color.isValid() && !v.isEmpty()) {
                    QImage img = ResourcePreview::swatch(color, QSize(qRound(16 * dpr), qRound(16 * dpr)));
                    img.setDevicePixelRatio(dpr);
                    cell->setIcon(QIcon(QPixmap::fromImage(img)));
                }
            }
            cell->setFlags(flags);
            m_table->setItem(r, fc + c, cell);
            if (row.type + QLatin1Char('/') + row.name + QLatin1Char('/') + row.quantity == currentKey && folder == currentFolder)
                restore = cell;
        }
        if (row.type + QLatin1Char('/') + row.name + QLatin1Char('/') + row.quantity == currentKey && !restore)
            restore = m_table->item(r, qBound(0, currentFolder.toInt(), m_table->columnCount() - 1));
    }
    QStringList parts{m_mode == Mode::Strings ? tr("%n key(s)", nullptr, int(m_rows.size())) : tr("%n value(s)", nullptr, int(m_rows.size()))};
    for (int c = 0; c < m_folders.size(); ++c) {
        QString h = folderTitle(m_folders[c]);
        headers << h;
        if (missing[c] > 0)
            parts << tr("%1: %n missing", nullptr, missing[c]).arg(h);
    }
    if (toReview > 0)
        parts << tr("%n to review", nullptr, toReview);
    if (m_reviewOnly) {
        m_reviewOnly->setVisible(toReview > 0 || m_reviewOnly->isChecked());
        if (toReview == 0)
            m_reviewOnly->setChecked(false);
    }
    m_table->setHorizontalHeaderLabels(headers);
    for (int c = 0; c < m_folders.size(); ++c)
        if (QTableWidgetItem *h = m_table->horizontalHeaderItem(fc + c))
            h->setToolTip(m_folders[c] + (missing[c] ? QStringLiteral(" — ") + tr("%n missing", nullptr, missing[c]) : QString()));
    m_summary->setText(parts.join(QStringLiteral("  ·  ")));
    m_table->resizeColumnsToContents();
    const int maxW = SettingsManager::instance().scaled(320);
    for (int c = 0; c < m_table->columnCount(); ++c)
        m_table->setColumnWidth(c, qMin(maxW, m_table->columnWidth(c) + 16));
    m_filling = false;
    if (restore)
        m_table->setCurrentItem(restore);
    m_table->verticalScrollBar()->setValue(scroll);
    applyFilter();
}

void ValuesTable::applyFilter()
{
    const QString f = m_filter->text().trimmed();
    const bool missingOnly = m_missingOnly && m_missingOnly->isChecked();
    const bool reviewOnly = m_reviewOnly && m_reviewOnly->isChecked();
    const int fc = m_mode == Mode::Strings ? 2 : 1;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        bool match = f.isEmpty();
        bool missing = false;
        bool review = false;
        for (int c = 1; reviewOnly && c < m_folders.size(); ++c)
            review = review || needsReview(m_folders[c], m_rows.value(r).name);
        for (int c = 0; c < m_table->columnCount(); ++c) {
            QTableWidgetItem *it = m_table->item(r, c);
            if (!it)
                continue;
            if (!match && it->text().contains(f, Qt::CaseInsensitive))
                match = true;
            if (c >= fc && it->text().isEmpty())
                missing = true;
        }
        m_table->setRowHidden(r, !match || (missingOnly && (!missing || !m_rows.value(r).translatable)) || (reviewOnly && !review));
    }
}

void ValuesTable::select(const QString &name, const QString &folder)
{
    const int fc = m_mode == Mode::Strings ? 2 : 1;
    for (int r = 0; r < m_rows.size(); ++r)
        if (m_rows[r].name == name) {
            const int c = folder.isEmpty() ? fc : fc + int(m_folders.indexOf(folder));
            m_table->setCurrentCell(r, qMax(fc, c));
            m_table->scrollToItem(m_table->currentItem(), QAbstractItemView::PositionAtCenter);
            return;
        }
}

void ValuesTable::cellEdited(QTableWidgetItem *item)
{
    if (m_filling || !item || m_mode != Mode::Strings || item->column() != 1)
        return;
    const int row = item->row();
    const bool on = item->checkState() != Qt::Checked;
    QTimer::singleShot(0, this, [this, row, on] { setTranslatable(row, on); }); // the rebuild deletes the item
}

bool ValuesTable::applyEdits(const QString &path, const QList<ResourceXml::Edit> &edits)
{
    if (edits.isEmpty() || !m_hooks.apply)
        return false;
    QString error;
    if (!m_hooks.apply(path, edits, &error)) {
        QMessageBox::warning(this, tr("Resources"), error.isEmpty() ? tr("%1 could not be changed.").arg(QDir::toNativeSeparators(path)) : error);
        return false;
    }
    return true;
}

void ValuesTable::setTranslatable(int row, bool on)
{
    if (row < 0 || row >= m_rows.size())
        return;
    const Where w = find(QStringLiteral("values"), m_rows[row]);
    if (w.file < 0) {
        reload();
        return;
    }
    const FileData &fd = m_files[w.file];
    applyEdits(fd.path, ResourceXml::setAttr(fd.text, fd.parsed.entries[w.entry], QStringLiteral("translatable"), on ? QString() : QStringLiteral("false")));
    m_signature = 0;
    reload();
}

void ValuesTable::writeCell(int row, int column, const QString &typed)
{
    const int fc = m_mode == Mode::Strings ? 2 : 1;
    if (row < 0 || row >= m_rows.size() || column < fc || column - fc >= m_folders.size())
        return;
    const Row r = m_rows[row];
    const QString folder = m_folders[column - fc];
    QString value = typed;
    if (m_mode == Mode::Strings)
        value.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    else
        value = value.trimmed();
    if (m_mode != Mode::Strings && !value.isEmpty()) {
        const QString problem = NewResourceDialog::valueProblem(m_mode == Mode::Colors ? QStringLiteral("color") : QStringLiteral("dimen"), value);
        if (!problem.isEmpty()) {
            QMessageBox::warning(this, tr("Resources"), problem);
            return;
        }
    }
    if (m_mode == Mode::Strings && needsReview(folder, r.name))
        setReviewed(folder, {r.name}, false); // written by hand: reviewed
    QString inner = m_mode == Mode::Strings ? ResourceXml::escape(value) : value;
    if (m_mode != Mode::Strings)
        inner.replace(QLatin1Char('&'), QStringLiteral("&amp;")).replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    const Where w = find(folder, r);
    if (value.isEmpty()) {
        if (w.file < 0)
            return;
        const FileData &fd = m_files[w.file];
        const ResourceXml::Entry &e = fd.parsed.entries[w.entry];
        if (!r.quantity.isEmpty()) {
            if (w.item < 0)
                return;
            applyEdits(fd.path, e.items.size() > 1 ? ResourceXml::removeItem(fd.text, e.items[w.item]) : ResourceXml::remove(fd.text, e));
        } else if (folder == QLatin1String("values") && m_mode == Mode::Strings) {
            applyEdits(fd.path, ResourceXml::setInner(fd.text, e, QString())); // an empty default text is a value
        } else {
            applyEdits(fd.path, ResourceXml::remove(fd.text, e));
        }
    } else if (w.file >= 0) {
        const FileData &fd = m_files[w.file];
        const ResourceXml::Entry &e = fd.parsed.entries[w.entry];
        if (!r.quantity.isEmpty())
            applyEdits(fd.path, w.item >= 0 ? ResourceXml::setItem(e.items[w.item], inner)
                                            : ResourceXml::addItem(fd.text, fd.parsed, e, r.quantity, inner));
        else
            applyEdits(fd.path, ResourceXml::setInner(fd.text, e, inner));
    } else {
        const QString path = fileFor(folder);
        const QString text = m_hooks.text ? m_hooks.text(path) : QString();
        const ResourceXml::File f = ResourceXml::parse(text);
        const QString element = r.quantity.isEmpty() ? ResourceXml::element(ResourceXml::tagOf(r.type), r.name, inner)
                                                     : ResourceXml::pluralsElement(f.valid ? f : ResourceXml::File(), r.name, {{r.quantity, inner}});
        if (f.valid)
            applyEdits(path, ResourceXml::add(text, f, ResourceXml::tagOf(r.type), element));
        else if (text.trimmed().isEmpty())
            applyEdits(path, {{0, int(text.size()), ResourceXml::newFile({element})}});
        else
            QMessageBox::warning(this, tr("Resources"), tr("%1 has no <resources> element.").arg(QDir::toNativeSeparators(path)));
    }
    m_signature = 0;
    reload();
}

void ValuesTable::pickColor(int row, int column)
{
    const int fc = 1;
    if (row < 0 || row >= m_rows.size() || column < fc)
        return;
    QTableWidgetItem *cell = m_table->item(row, column);
    const QString current = cell ? cell->text() : QString();
    QColor initial = m_hooks.color ? m_hooks.color(current) : AndroidResources::parseHex(current);
    const QColor c = QColorDialog::getColor(initial.isValid() ? initial : QColor(Qt::white), this, tr("Pick a Color"), QColorDialog::ShowAlphaChannel);
    if (!c.isValid())
        return;
    const QString original = AndroidResources::parseHex(current).isValid() ? current : QStringLiteral("#FFFFFFFF");
    writeCell(row, column, AndroidResources::colorText(original, c));
}

void ValuesTable::removeRows()
{
    QList<int> rows;
    for (const QModelIndex &i : m_table->selectionModel()->selectedIndexes())
        if (!rows.contains(i.row()))
            rows << i.row();
    if (rows.isEmpty())
        return;
    QStringList names;
    for (int r : std::as_const(rows))
        if (!names.contains(m_rows.value(r).name))
            names << m_rows.value(r).name;
    if (QMessageBox::question(this, tr("Remove"), tr("Remove %1 from every folder?").arg(names.join(QStringLiteral(", "))),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    // Per file, every element of the chosen names (one change per file).
    QSet<QString> keys;
    for (int r : std::as_const(rows))
        keys.insert(m_rows.value(r).type + QLatin1Char('/') + m_rows.value(r).name);
    for (const FileData &fd : std::as_const(m_files)) {
        QList<ResourceXml::Edit> edits;
        for (const ResourceXml::Entry &e : fd.parsed.entries)
            if (keys.contains(e.type + QLatin1Char('/') + e.name))
                edits += ResourceXml::remove(fd.text, e);
        if (!edits.isEmpty())
            applyEdits(fd.path, edits);
    }
    m_signature = 0;
    reload();
}

void ValuesTable::addLanguage()
{
    // Common app languages by their names in English; any code (or code-rREGION) may be typed instead.
    static const char *codes[] = {"ar", "bn", "cs", "da", "de", "el", "es", "fa", "fi", "fr", "he", "hi", "hu", "id", "it", "ja", "ko",
                                  "ms", "nb", "nl", "pl", "pt", "pt-rBR", "ro", "ru", "sk", "sv", "sw", "th", "tr", "uk", "ur", "vi",
                                  "zh-rCN", "zh-rTW"};
    QStringList items;
    for (const char *c : codes) {
        const QString code = QLatin1String(c);
        if (m_folders.contains(QStringLiteral("values-") + code))
            continue;
        items << QStringLiteral("%1 (%2)").arg(folderTitle(QStringLiteral("values-") + code).section(QStringLiteral(" ("), 0, 0), code);
    }
    bool ok = false;
    const QString picked = QInputDialog::getItem(this, tr("Add a Language"), tr("Language (or a code such as de, pt-rBR, b+sr+Latn):"), items, 0, true, &ok);
    if (!ok || picked.trimmed().isEmpty())
        return;
    QString code = picked.trimmed();
    static const QRegularExpression inParens(QStringLiteral("\\(([^)]+)\\)\\s*$"));
    if (const QRegularExpressionMatch m = inParens.match(code); m.hasMatch())
        code = m.captured(1);
    const QString folder = QStringLiteral("values-") + code;
    if (!isLocaleFolder(folder)) {
        QMessageBox::warning(this, tr("Add a Language"), tr("\"%1\" is not a language code (de, pt-rBR, b+sr+Latn).").arg(code));
        return;
    }
    const QString path = m_resDir + QLatin1Char('/') + folder + QStringLiteral("/strings.xml");
    if (QFileInfo::exists(path)) {
        m_signature = 0;
        reload();
        return;
    }
    if (applyEdits(path, {{0, 0, ResourceXml::newFile({})}})) {
        m_signature = 0;
        reload();
        select(m_rows.isEmpty() ? QString() : m_rows.first().name, folder);
    }
}

void ValuesTable::showMenu(const QPoint &pos)
{
    QTableWidgetItem *it = m_table->itemAt(pos);
    const int fc = m_mode == Mode::Strings ? 2 : 1;
    QMenu menu(this);
    if (it && it->row() < m_rows.size()) {
        const int row = it->row(), column = it->column();
        const Row r = m_rows[row];
        const QString folder = column >= fc ? m_folders.value(column - fc) : QStringLiteral("values");
        const Where w = find(folder, r);
        if (w.file >= 0 && m_hooks.open)
            connect(menu.addAction(tr("Open in XML")), &QAction::triggered, this, [this, w, r] {
                const FileData &fd = m_files[w.file];
                m_hooks.open(fd.path, int(fd.text.left(fd.parsed.entries[w.entry].start).count(QLatin1Char('\n'))) + 1, r.name);
            });
        if (m_mode == Mode::Colors && column >= fc)
            connect(menu.addAction(tr("Pick a Color…")), &QAction::triggered, this, [this, row, column] { pickColor(row, column); });
        if (column >= fc && (it->flags() & Qt::ItemIsEditable))
            connect(menu.addAction(tr("Edit")), &QAction::triggered, this, [this, it] { m_table->editItem(it); });
        if (column > fc && w.file >= 0)
            connect(menu.addAction(tr("Clear (Use the Default)")), &QAction::triggered, this, [this, row, column] { writeCell(row, column, QString()); });
        if (m_mode == Mode::Strings) {
            menu.addSeparator();
            // The selected cells that need review (the clicked one at least).
            QHash<QString, QStringList> marked;
            QList<QModelIndex> cells = m_table->selectionModel()->selectedIndexes();
            cells << m_table->indexFromItem(it);
            for (const QModelIndex &i : std::as_const(cells)) {
                const QString f = i.column() >= fc ? m_folders.value(i.column() - fc) : QString();
                const QString name = m_rows.value(i.row()).name;
                if (!f.isEmpty() && needsReview(f, name) && !marked.value(f).contains(name))
                    marked[f] << name;
            }
            if (!marked.isEmpty())
                connect(menu.addAction(tr("Mark Reviewed")), &QAction::triggered, this, [this, marked] {
                    for (auto m = marked.begin(); m != marked.end(); ++m)
                        setReviewed(m.key(), m.value(), false);
                });
            if (column > fc && !m_review.value(folder).isEmpty())
                connect(menu.addAction(tr("Mark All of %1 Reviewed").arg(folderTitle(folder))), &QAction::triggered, this,
                        [this, folder] { setReviewed(folder, m_review.value(folder).values(), false); });
            connect(menu.addAction(r.translatable ? tr("Mark as Not Translated") : tr("Mark as Translatable")), &QAction::triggered, this,
                    [this, row, on = !r.translatable] { setTranslatable(row, on); });
        }
        menu.addSeparator();
        if (m_hooks.rename)
            connect(menu.addAction(tr("Rename…")), &QAction::triggered, this, [this, r] {
                m_hooks.rename(r.type, r.name);
                m_signature = 0;
                reload();
            });
        connect(menu.addAction(tr("Remove from Every Folder…")), &QAction::triggered, this, &ValuesTable::removeRows);
        menu.addSeparator();
    }
    connect(menu.addAction(m_addRow->toolTip() + QStringLiteral("…")), &QAction::triggered, m_addRow, &QToolButton::click);
    if (m_addLanguage)
        connect(menu.addAction(m_addLanguage->toolTip()), &QAction::triggered, this, &ValuesTable::addLanguage);
    if (m_translate)
        connect(menu.addAction(m_translate->toolTip()), &QAction::triggered, this, &ValuesTable::translateMissing);
    menu.exec(m_table->viewport()->mapToGlobal(pos));
}

// --- Translate Missing ------------------------------------------------------------------------------------------------

QList<StringTranslate::Item> ValuesTable::missingItems(const QString &folder) const
{
    QList<StringTranslate::Item> out;
    QSet<QString> seen;
    for (const Row &r : m_rows) {
        if (!r.translatable || seen.contains(r.name))
            continue;
        const Where def = find(QStringLiteral("values"), r);
        if (def.file < 0)
            continue;
        const FileData &fd = m_files[def.file];
        const ResourceXml::Entry &e = fd.parsed.entries[def.entry];
        if (find(folder, Row{r.type, r.name, QString(), true}).file >= 0)
            continue; // the folder has it (a plural: some of its forms; those are left to the user)
        seen.insert(r.name);
        StringTranslate::Item item;
        item.name = r.name;
        bool markup = false, any = false;
        if (r.type == QLatin1String("plurals")) {
            for (const ResourceXml::Item &i : e.items) {
                bool m = false;
                const QString text = ResourceXml::unescape(fd.text.mid(i.innerStart, i.innerEnd - i.innerStart), &m);
                markup = markup || m;
                any = any || !text.isEmpty();
                item.quantities << i.quantity;
                item.texts.insert(i.quantity, text);
            }
        } else {
            const QString text = ResourceXml::unescape(fd.text.mid(e.innerStart, e.innerEnd - e.innerStart), &markup);
            any = !text.isEmpty();
            item.texts.insert(QString(), text);
        }
        if (!markup && any) // markup (<b>, <xliff:g>) is edited in the XML
            out << item;
    }
    return out;
}

void ValuesTable::translateMissing()
{
    if (!m_translating.isEmpty())
        return;
    QList<QPair<QString, int>> languages; // folder, missing
    for (int c = 1; c < m_folders.size(); ++c)
        if (isLocaleFolder(m_folders[c]))
            if (const int n = int(missingItems(m_folders[c]).size()))
                languages.append({m_folders[c], n});
    const QString model = m_hooks.translator ? m_hooks.translator() : QString();
    if (!m_hooks.translate || model.isEmpty()) {
        QMessageBox::information(this, tr("Translate Missing"),
                                 tr("Filling translations in uses the model of the QODE chat's inline edit, which needs an API key. "
                                    "Add one in the QODE chat first."));
        return;
    }
    if (languages.isEmpty()) {
        QMessageBox::information(this, tr("Translate Missing"),
                                 m_folders.size() > 1 ? tr("No language lacks a translatable text (texts with markup are left to the XML).")
                                                      : tr("Add a language first (the globe button)."));
        return;
    }
    // The language of the current cell, else a choice.
    const int fc = 2;
    if (QTableWidgetItem *cur = m_table->currentItem(); cur && cur->column() > fc && languages.size() > 1) {
        const QString folder = m_folders.value(cur->column() - fc);
        for (const auto &l : std::as_const(languages))
            if (l.first == folder) {
                languages = {l};
                break;
            }
    }
    QMenu menu(this);
    QAction *head = menu.addAction(tr("Fill in with %1, marked for review:").arg(model));
    head->setEnabled(false);
    for (const auto &l : std::as_const(languages)) {
        const int n = qMin(l.second, StringTranslate::kMaxItems);
        QString text = tr("%1: %n text(s)", nullptr, n).arg(folderTitle(l.first));
        if (l.second > n)
            text += tr(" (of %1; again for the rest)").arg(l.second);
        connect(menu.addAction(text), &QAction::triggered, this, [this, folder = l.first] { startTranslation(folder); });
    }
    menu.exec(m_translate->mapToGlobal(QPoint(0, m_translate->height())));
}

void ValuesTable::startTranslation(const QString &folder)
{
    QList<StringTranslate::Item> items = missingItems(folder);
    if (items.isEmpty())
        return;
    if (items.size() > StringTranslate::kMaxItems)
        items = items.mid(0, StringTranslate::kMaxItems);
    QString appName;
    if (const Where w = find(QStringLiteral("values"), Row{QStringLiteral("string"), QStringLiteral("app_name"), QString(), true}); w.file >= 0) {
        const ResourceXml::Entry &e = m_files[w.file].parsed.entries[w.entry];
        appName = ResourceXml::unescape(m_files[w.file].text.mid(e.innerStart, e.innerEnd - e.innerStart));
    }
    const QLocale loc(localeName(folder));
    const QString language = loc.language() != QLocale::C ? QLocale::languageToString(loc.language())
                                                          + (loc.territory() != QLocale::AnyTerritory && folder.contains(QLatin1String("-r"))
                                                                 ? QStringLiteral(" (%1)").arg(QLocale::territoryToString(loc.territory()))
                                                                 : QString())
                                                          : folder.section(QLatin1Char('-'), 1);
    m_translating = folder;
    m_translate->setEnabled(false);
    m_status->setText(tr("Translating %n text(s) into %1…", nullptr, int(items.size())).arg(language));
    m_status->setStyleSheet(QString());
    m_status->show();
    QPointer<ValuesTable> self(this);
    m_hooks.translate(StringTranslate::systemPrompt(), StringTranslate::userPrompt(language, folder.section(QLatin1Char('-'), 1), appName, items),
                      [self, folder, items](const QString &reply, const QString &error) {
                          if (self)
                              self->writeTranslations(folder, items, reply, error);
                      });
}

void ValuesTable::writeTranslations(const QString &folder, const QList<StringTranslate::Item> &items, const QString &reply, const QString &error)
{
    m_translating.clear();
    m_translate->setEnabled(true);
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    auto fail = [this, &t](const QString &why) {
        m_status->setText(why);
        m_status->setStyleSheet(QStringLiteral("color: %1;").arg(t.danger.name()));
        m_status->show();
    };
    if (!error.isEmpty() && reply.isEmpty()) {
        fail(tr("Nothing was translated: %1").arg(error));
        return;
    }
    QString parseError;
    const StringTranslate::Answer answer = StringTranslate::parse(reply, items, &parseError);
    if (!parseError.isEmpty()) {
        fail(tr("Nothing was translated: %1%2").arg(parseError, error.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(error)));
        return;
    }
    // What the folder still lacks now (the user may have typed some meanwhile), in the default's order.
    m_signature = 0;
    reload();
    const QString path = fileFor(folder);
    const QString text = m_hooks.text ? m_hooks.text(path) : QString();
    const ResourceXml::File f = ResourceXml::parse(text);
    QStringList elements, names;
    for (const StringTranslate::Item &item : items) {
        if (find(folder, Row{item.plural() ? QStringLiteral("plurals") : QStringLiteral("string"), item.name, QString(), true}).file >= 0)
            continue;
        if (item.plural()) {
            const auto forms = answer.plurals.value(item.name);
            if (forms.isEmpty())
                continue;
            QList<QPair<QString, QString>> escaped;
            for (const auto &q : forms)
                escaped.append({q.first, ResourceXml::escape(q.second)});
            elements << ResourceXml::pluralsElement(f.valid ? f : ResourceXml::File(), item.name, escaped);
        } else {
            if (!answer.strings.contains(item.name))
                continue;
            elements << ResourceXml::element(QStringLiteral("string"), item.name, ResourceXml::escape(answer.strings.value(item.name)));
        }
        names << item.name;
    }
    bool written = false;
    if (!elements.isEmpty()) {
        // One change to the file (one undo step): the new elements after its last string.
        if (f.valid)
            written = applyEdits(path, ResourceXml::add(text, f, QStringLiteral("string"), elements.join(QLatin1Char('\n'))));
        else if (text.trimmed().isEmpty())
            written = applyEdits(path, {{0, int(text.size()), ResourceXml::newFile(elements)}});
        else
            fail(tr("%1 has no <resources> element.").arg(QDir::toNativeSeparators(path)));
        if (!written)
            return;
        setReviewed(folder, names, true);
    }
    QStringList lines;
    lines << tr("%1: %n text(s) filled in and marked for review.", nullptr, int(names.size())).arg(folderTitle(folder));
    const int notAnswered = int(items.size() - names.size() - answer.rejected.size());
    if (!answer.rejected.isEmpty())
        lines << tr("Not written (the check failed): %1").arg(answer.rejected.join(QStringLiteral("; ")));
    if (notAnswered > 0)
        lines << tr("%n text(s) not answered.", nullptr, notAnswered);
    if (!error.isEmpty())
        lines << error;
    m_status->setText(lines.join(QLatin1Char(' ')));
    m_status->setStyleSheet(answer.rejected.isEmpty() && notAnswered <= 0 ? QStringLiteral("color: %1;").arg(t.textMuted.name())
                                                                          : QStringLiteral("color: %1;").arg(t.warning.name()));
    m_status->show();
}

void ValuesTable::setReviewed(const QString &folder, const QStringList &names, bool review)
{
    QSet<QString> &set = m_review[folder];
    for (const QString &n : names) {
        if (review)
            set.insert(n);
        else
            set.remove(n);
    }
    if (m_hooks.setReview) {
        QStringList list(set.begin(), set.end());
        std::sort(list.begin(), list.end());
        m_hooks.setReview(folder, list);
    }
    m_signature = 0;
    reload();
}
