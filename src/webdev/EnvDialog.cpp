#include "EnvDialog.h"
#include "filesystem/FileManager.h"
#include "webdev/EnvUsage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

const QRegularExpression &entryPattern()
{
    static const QRegularExpression re(QStringLiteral(R"(^(\s*export\s+)?([A-Za-z_][A-Za-z0-9_.]*)\s*=\s*(.*)$)"));
    return re;
}

// The value of the right-hand side of KEY=..., the way dotenv reads it.
QString parseValue(const QString &raw)
{
    const QString t = raw.trimmed();
    if (t.isEmpty())
        return {};
    const QChar q = t.at(0);
    if (q == QLatin1Char('\'') || q == QLatin1Char('"') || q == QLatin1Char('`')) {
        const int end = t.indexOf(q, 1);
        if (end > 0) {
            QString v = t.mid(1, end - 1);
            if (q == QLatin1Char('"'))
                v.replace(QStringLiteral("\\n"), QStringLiteral("\n")).replace(QStringLiteral("\\\""), QStringLiteral("\""));
            return v;
        }
    }
    const int hash = t.indexOf(QRegularExpression(QStringLiteral(R"(\s#)")));
    return (hash >= 0 ? t.left(hash) : t).trimmed();
}

QString formatValue(const QString &v)
{
    static const QRegularExpression plain(QStringLiteral(R"(^[A-Za-z0-9_\-./:@,+%=]*$)"));
    if (plain.match(v).hasMatch())
        return v;
    if (!v.contains(QLatin1Char('\'')) && !v.contains(QLatin1Char('\n')))
        return QLatin1Char('\'') + v + QLatin1Char('\''); // literal: no $ expansion
    QString e = v;
    e.replace(QStringLiteral("\\"), QStringLiteral("\\\\")).replace(QStringLiteral("\""), QStringLiteral("\\\""))
        .replace(QStringLiteral("\n"), QStringLiteral("\\n"));
    return QLatin1Char('"') + e + QLatin1Char('"');
}

} // namespace

EnvDialog::EnvDialog(const QString &dir, bool serverActive, const QString &framework, QWidget *parent) : QDialog(parent), m_dir(dir)
{
    setWindowTitle(tr("Environment Variables"));
    resize(660, 560);
    auto *layout = new QVBoxLayout(this);

    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("File"), this));
    m_files = new QComboBox(this);
    QStringList names = QDir(dir).entryList({QStringLiteral(".env"), QStringLiteral(".env.*")}, QDir::Files | QDir::Hidden, QDir::Name);
    for (const QString &d : {QStringLiteral(".env"), QStringLiteral(".env.local")})
        if (!names.contains(d))
            names << d;
    names.sort();
    for (const QString &n : std::as_const(names))
        m_files->addItem(QFile::exists(pathOf(n)) ? n : tr("%1 (new)").arg(n), n);
    m_files->setCurrentIndex(qMax(0, m_files->findData(QStringLiteral(".env.local")) >= 0 && QFile::exists(pathOf(QStringLiteral(".env.local")))
                                          ? m_files->findData(QStringLiteral(".env.local"))
                                          : m_files->findData(QStringLiteral(".env"))));
    top->addWidget(m_files, 1);
    auto *open = new QPushButton(tr("Open in Editor"), this);
    open->setToolTip(tr("Edit the file as text instead"));
    top->addWidget(open);
    layout->addLayout(top);

    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    layout->addWidget(m_note);

    m_table = new QTableWidget(0, 2, this);
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Value")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_table->setColumnWidth(0, 220);
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setMinimumHeight(140);
    layout->addWidget(m_table, 1);

    auto *rows = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add Variable"), this);
    auto *remove = new QPushButton(tr("Remove"), this);
    rows->addWidget(add);
    rows->addWidget(remove);
    rows->addStretch(1);
    layout->addLayout(rows);

    // Read in the code, set nowhere the dev server looks.
    m_missingBox = new QWidget(this);
    auto *missingLayout = new QVBoxLayout(m_missingBox);
    missingLayout->setContentsMargins(0, 6, 0, 0);
    m_missingNote = new QLabel(m_missingBox);
    m_missingNote->setWordWrap(true);
    missingLayout->addWidget(m_missingNote);
    m_missing = new QTreeWidget(m_missingBox);
    m_missing->setHeaderLabels({tr("Name"), tr("Read in")});
    m_missing->setRootIsDecorated(false);
    m_missing->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_missing->setColumnWidth(0, 220);
    m_missing->setMinimumHeight(110);
    m_missing->setMaximumHeight(180);
    missingLayout->addWidget(m_missing);
    auto *missingButtons = new QHBoxLayout;
    auto *addMissing = new QPushButton(tr("Add"), m_missingBox);
    addMissing->setToolTip(tr("Add the chosen variables to the table with an empty value"));
    auto *addAll = new QPushButton(tr("Add All"), m_missingBox);
    missingButtons->addWidget(addMissing);
    missingButtons->addWidget(addAll);
    missingButtons->addStretch(1);
    missingLayout->addLayout(missingButtons);
    layout->addWidget(m_missingBox);
    connect(addMissing, &QPushButton::clicked, this, [this] { this->addMissing(false); });
    connect(addAll, &QPushButton::clicked, this, [this] { this->addMissing(true); });
    connect(m_missing, &QTreeWidget::itemDoubleClicked, this, [this] { this->addMissing(false); });
    connect(m_missing, &QTreeWidget::itemSelectionChanged, this, [this, addMissing] {
        bool any = false;
        for (QTreeWidgetItem *item : m_missing->selectedItems())
            any = any || item->data(0, Qt::UserRole).toBool();
        addMissing->setEnabled(any);
    });
    addMissing->setEnabled(false);

    m_restart = new QCheckBox(tr("Restart the dev server after saving"), this);
    m_restart->setChecked(true);
    m_restart->setVisible(serverActive);
    layout->addWidget(m_restart);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto *saveBtn = new QPushButton(tr("Save"), this);
    saveBtn->setDefault(true);
    auto *close = new QPushButton(tr("Close"), this);
    buttons->addWidget(saveBtn);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(add, &QPushButton::clicked, this, [this] {
        addRow();
        m_table->setCurrentCell(m_table->rowCount() - 1, 0);
        m_table->editItem(m_table->item(m_table->rowCount() - 1, 0));
        m_dirty = true;
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const auto rows = m_table->selectionModel()->selectedRows();
        for (int i = rows.size() - 1; i >= 0; --i)
            m_table->removeRow(rows.at(i).row());
        m_dirty = true;
    });
    connect(m_table, &QTableWidget::itemChanged, this, [this] {
        if (!m_loading)
            m_dirty = true;
    });
    connect(m_files, &QComboBox::activated, this, [this] {
        if (m_files->currentData().toString() == m_loaded)
            return;
        if (confirmDiscard())
            loadFile(currentName());
        else
            m_files->setCurrentIndex(m_files->findData(m_loaded));
    });
    connect(open, &QPushButton::clicked, this, [this] {
        const QString path = pathOf(currentName());
        if (!QFile::exists(path))
            FileManager::createFile(path, nullptr); // an empty file so the editor has something to open
        emit openFileRequested(path);
        accept();
    });
    connect(saveBtn, &QPushButton::clicked, this, [this] {
        if (save())
            accept();
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    loadFile(currentName());
    fillMissing(framework);
}

void EnvDialog::fillMissing(const QString &framework)
{
    const EnvReport report = EnvUsage::scan(m_dir, framework);
    auto places = [](const EnvReport::Var &v) {
        QStringList out;
        for (const EnvReport::Place &p : v.places)
            out << QStringLiteral("%1:%2").arg(p.file).arg(p.line);
        QString text = out.join(QStringLiteral(", "));
        if (v.uses > v.places.size())
            text += tr(" and %1 more").arg(v.uses - v.places.size());
        return text;
    };
    for (const EnvReport::Var &v : report.missing) {
        QString where = places(v);
        if (v.optional)
            where = tr("has a fallback: %1").arg(where);
        if (!v.listedIn.isEmpty())
            where += tr(" (listed in %1)").arg(v.listedIn.join(QStringLiteral(", ")));
        auto *item = new QTreeWidgetItem(m_missing, {v.name, where});
        item->setData(0, Qt::UserRole, true); // can be added
        item->setToolTip(1, where);
    }
    for (const EnvReport::Var &v : report.notExposed) {
        auto *item = new QTreeWidgetItem(m_missing, {v.name, tr("Undefined in the browser: %1").arg(v.why)});
        item->setToolTip(1, tr("%1\nRename it with the public prefix, or read it in server code.").arg(v.why));
    }
    m_missingBox->setVisible(m_missing->topLevelItemCount() > 0);
    updateMissingNote();
}

void EnvDialog::updateMissingNote()
{
    int addable = 0, other = 0;
    for (int i = 0; i < m_missing->topLevelItemCount(); ++i)
        (m_missing->topLevelItem(i)->data(0, Qt::UserRole).toBool() ? addable : other)++;
    QStringList parts;
    if (addable)
        parts << (addable == 1 ? tr("1 variable the code reads is not set in any .env file the dev server loads (%1).")
                               : tr("%1 variables the code reads are not set in any .env file the dev server loads (%2).").arg(addable))
                     .arg(EnvUsage::devFileNames().join(QStringLiteral(", ")));
    if (other)
        parts << (other == 1 ? tr("1 variable is read in browser code without the prefix the framework needs there, so it is undefined there.")
                             : tr("%1 variables are read in browser code without the prefix the framework needs there, so they are undefined there.").arg(other));
    if (addable && !EnvUsage::devFileNames().contains(m_loaded))
        parts << tr("%1 is not loaded in development: add them to .env.local instead.").arg(m_loaded);
    m_missingNote->setText(parts.join(QLatin1Char(' ')));
    m_missingBox->setVisible(addable + other > 0);
}

void EnvDialog::addMissing(bool all)
{
    QList<QTreeWidgetItem *> items;
    for (int i = 0; i < m_missing->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_missing->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toBool() && (all || item->isSelected()))
            items << item;
    }
    if (items.isEmpty())
        return;
    for (QTreeWidgetItem *item : std::as_const(items)) {
        addRow(item->text(0), QString());
        delete item;
    }
    m_dirty = true;
    // The first new row's value is what to type next.
    const int first = m_table->rowCount() - int(items.size());
    m_table->setCurrentCell(first, 1);
    m_table->editItem(m_table->item(first, 1));
    updateMissingNote();
}

QString EnvDialog::currentName() const
{
    return m_files->currentData().toString();
}

QString EnvDialog::pathOf(const QString &name) const
{
    return m_dir + QLatin1Char('/') + name;
}

void EnvDialog::addRow(const QString &key, const QString &value)
{
    const bool was = m_loading;
    m_loading = true;
    const int r = m_table->rowCount();
    m_table->insertRow(r);
    m_table->setItem(r, 0, new QTableWidgetItem(key));
    m_table->setItem(r, 1, new QTableWidgetItem(value));
    m_loading = was;
}

bool EnvDialog::confirmDiscard()
{
    if (!m_dirty)
        return true;
    return QMessageBox::question(this, tr("Environment Variables"), tr("Discard the unsaved changes to %1?").arg(m_loaded)) ==
           QMessageBox::Yes;
}

void EnvDialog::loadFile(const QString &name)
{
    m_loading = true;
    m_table->setRowCount(0);
    m_rawLines.clear();
    m_original.clear();
    m_loaded = name;
    m_crlf = false;
    QString text;
    if (FileManager::readText(pathOf(name), &text)) { // a BOM or UTF-16 (Windows PowerShell 5's >) is kept on save
        m_crlf = text.contains(QLatin1String("\r\n"));
        text.remove(QLatin1Char('\r'));
        m_rawLines = text.split(QLatin1Char('\n'));
        if (m_rawLines.size() > 1 && m_rawLines.last().isEmpty())
            m_rawLines.removeLast();
        for (const QString &line : std::as_const(m_rawLines)) {
            const auto m = entryPattern().match(line);
            if (line.trimmed().startsWith(QLatin1Char('#')) || !m.hasMatch())
                continue;
            m_original.append({m.captured(2), parseValue(m.captured(3))});
        }
    }
    for (const Entry &e : std::as_const(m_original))
        addRow(e.key, e.value);
    m_loading = false;
    m_dirty = false;
    if (m_missing)
        updateMissingNote();
    m_note->setText(QFile::exists(pathOf(name))
                        ? tr("%1 in %2. Comments and untouched lines are kept as they are.").arg(name, QDir::toNativeSeparators(m_dir))
                        : tr("%1 does not exist yet; it is created when you save.").arg(name));
}

bool EnvDialog::save()
{
    QList<Entry> now;
    static const QRegularExpression valid(QStringLiteral(R"(^[A-Za-z_][A-Za-z0-9_.]*$)"));
    for (int r = 0; r < m_table->rowCount(); ++r) {
        const QString k = m_table->item(r, 0)->text().trimmed();
        const QString v = m_table->item(r, 1)->text();
        if (k.isEmpty() && v.isEmpty())
            continue;
        if (!valid.match(k).hasMatch()) {
            QMessageBox::warning(this, tr("Environment Variables"),
                                 tr("\"%1\" is not a valid variable name (letters, digits and underscores; it cannot start with a digit).").arg(k));
            m_table->setCurrentCell(r, 0);
            return false;
        }
        now.append({k, v});
    }
    QHash<QString, QString> values;
    for (const Entry &e : std::as_const(now))
        values.insert(e.key, e.value);
    QHash<QString, QString> before;
    for (const Entry &e : std::as_const(m_original))
        before.insert(e.key, e.value);

    QStringList out;
    QSet<QString> written;
    for (const QString &raw : std::as_const(m_rawLines)) {
        const auto m = entryPattern().match(raw);
        if (raw.trimmed().startsWith(QLatin1Char('#')) || !m.hasMatch()) {
            out << raw; // comments, blank lines, anything we do not understand
            continue;
        }
        const QString key = m.captured(2);
        if (!values.contains(key) || written.contains(key))
            continue; // removed (or a duplicate of a key already written)
        written.insert(key);
        if (values.value(key) == before.value(key))
            out << raw; // untouched
        else
            out << m.captured(1) + key + QLatin1Char('=') + formatValue(values.value(key));
    }
    for (const Entry &e : std::as_const(now))
        if (!written.contains(e.key)) {
            written.insert(e.key);
            out << e.key + QLatin1Char('=') + formatValue(e.value);
        }

    const QString eol = m_crlf ? QStringLiteral("\r\n") : QStringLiteral("\n");
    QString error;
    if (!FileManager::writeText(pathOf(m_loaded), out.join(eol) + (out.isEmpty() ? QString() : eol), &error)) {
        QMessageBox::warning(this, tr("Environment Variables"), tr("Could not write %1: %2").arg(m_loaded, error));
        return false;
    }
    m_dirty = false;
    emit saved(m_restart->isVisible() && m_restart->isChecked());
    return true;
}
