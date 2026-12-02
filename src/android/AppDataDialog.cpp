#include "android/AppDataDialog.h"

#include "android/BuildSize.h"
#include "android/ResourceDialogStyle.h"
#include "android/SqliteReader.h"
#include "dialogs/FileDialogs.h"
#include "window/ElidedLabel.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTime>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

namespace {

enum Page { MessagePage, PrefsPage, DbPage, TextPage, ImagePage };
enum PrefColumn { KeyColumn, TypeColumn, ValueColumn };
constexpr int kRowsPerPage = 200;
constexpr int kPathRole = Qt::UserRole + 1;

QString kindText(AppData::Kind k)
{
    switch (k) {
    case AppData::Kind::SharedPreferences: return QObject::tr("SharedPreferences");
    case AppData::Kind::PreferencesDataStore: return QObject::tr("Preferences DataStore");
    case AppData::Kind::ProtoDataStore: return QObject::tr("Proto DataStore (fields by number: QODE does not know the schema)");
    case AppData::Kind::Database: return QObject::tr("SQLite database");
    case AppData::Kind::DatabaseSidecar: return QObject::tr("database journal (read with its database)");
    case AppData::Kind::Text: return QObject::tr("text");
    case AppData::Kind::Image: return QObject::tr("image");
    case AppData::Kind::Binary: return QObject::tr("binary file");
    }
    return QString();
}

// The first bytes as a hex dump: offset, 16 bytes, their printable characters.
QString hexDump(const QByteArray &data, int max)
{
    QString out;
    const int n = qMin(int(data.size()), max);
    for (int off = 0; off < n; off += 16) {
        QString hex, ascii;
        for (int i = off; i < off + 16; ++i) {
            if (i < n) {
                const uchar c = uchar(data[i]);
                hex += QStringLiteral("%1 ").arg(c, 2, 16, QLatin1Char('0'));
                ascii += c >= 0x20 && c < 0x7f ? QChar(c) : QLatin1Char('.');
            } else {
                hex += QStringLiteral("   ");
            }
        }
        out += QStringLiteral("%1  %2 %3\n").arg(off, 8, 16, QLatin1Char('0')).arg(hex, ascii);
    }
    if (data.size() > max)
        out += QObject::tr("… %1 more bytes (Save to Computer… for the whole file)").arg(QLocale().toString(data.size() - max));
    return out;
}

QString cellText(const QVariant &v, QString *tip)
{
    if (v.isNull())
        return QStringLiteral("NULL");
    if (v.typeId() == QMetaType::QByteArray) {
        const QByteArray b = v.toByteArray();
        *tip = QString::fromLatin1(b.left(256).toHex(' '));
        return b.size() == 1 ? QObject::tr("BLOB, 1 byte") : QObject::tr("BLOB, %1 bytes").arg(QLocale().toString(b.size()));
    }
    if (v.typeId() == QMetaType::Double)
        return QString::number(v.toDouble(), 'g', 15);
    const QString s = v.toString();
    if (s.size() > 200 || s.contains(QLatin1Char('\n'))) {
        *tip = s.left(4000);
        QString shown = s.left(200);
        shown.replace(QLatin1Char('\n'), QChar(0x23ce));
        return s.size() > 200 ? shown + QChar(0x2026) : shown;
    }
    return s;
}

} // namespace

AppDataDialog::AppDataDialog(QWidget *parent) : QDialog(parent), m_followTimer(new QTimer(this))
{
    setWindowTitle(tr("App Data"));
    resize(1120, 720);
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(14);

    auto *top = new QHBoxLayout;
    top->setSpacing(12);
    auto *titles = new QVBoxLayout;
    auto *title = new QLabel(tr("App Data"), this);
    title->setObjectName(QStringLiteral("dialogTitle"));
    titles->addWidget(title);
    m_subtitle = new QLabel(this);
    m_subtitle->setObjectName(QStringLiteral("mutedLabel"));
    m_subtitle->setWordWrap(true);
    titles->addWidget(m_subtitle);
    top->addLayout(titles, 1);
    m_refreshBtn = new QPushButton(tr("Refresh"), this);
    m_refreshBtn->setToolTip(tr("List the app's files again and read the file shown again"));
    top->addWidget(m_refreshBtn, 0, Qt::AlignTop);
    // No default button: Enter in a value being typed must not refresh or close the window.
    layout->addLayout(top);

    auto *split = new QSplitter(Qt::Horizontal, this);
    m_tree = new QTreeWidget(split);
    m_tree->setHeaderLabels({tr("File"), tr("Size")});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->setMinimumWidth(260);
    m_tree->setTextElideMode(Qt::ElideMiddle); // keeps the end of a long name (".xml", "-wal") visible
    split->addWidget(m_tree);

    auto *right = new QWidget(split);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(14, 6, 2, 2);
    rightLayout->setSpacing(10);
    // The file's path (elided, whole in the tooltip: a deep path must not widen the window) over its kind and size,
    // beside the file's buttons.
    auto *fileBar = new QHBoxLayout;
    fileBar->setSpacing(8);
    auto *fileText = new QVBoxLayout;
    fileText->setSpacing(2);
    m_fileLabel = new ElidedLabel(right);
    QFont bold = m_fileLabel->font();
    bold.setBold(true);
    m_fileLabel->setFont(bold);
    fileText->addWidget(m_fileLabel);
    m_fileInfo = new QLabel(right);
    m_fileInfo->setObjectName(QStringLiteral("mutedLabel"));
    fileText->addWidget(m_fileInfo);
    fileBar->addLayout(fileText, 1);
    m_saveCopyBtn = new QPushButton(tr("Save to Computer…"), right);
    m_deleteBtn = new QPushButton(tr("Delete…"), right);
    m_deleteBtn->setToolTip(tr("Delete the file on the device"));
    fileBar->addWidget(m_saveCopyBtn, 0, Qt::AlignVCenter);
    fileBar->addWidget(m_deleteBtn, 0, Qt::AlignVCenter);
    rightLayout->addLayout(fileBar);

    m_stack = new QStackedWidget(right);
    m_message = new QLabel(m_stack);
    m_message->setWordWrap(true);
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setObjectName(QStringLiteral("mutedLabel"));
    m_stack->addWidget(m_message);

    // Preferences.
    m_prefsPage = new QWidget(m_stack);
    auto *pl = new QVBoxLayout(m_prefsPage);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(10);
    m_prefsHint = new QLabel(m_prefsPage);
    m_prefsHint->setObjectName(QStringLiteral("mutedLabel"));
    m_prefsHint->setWordWrap(true);
    pl->addWidget(m_prefsHint);
    m_prefsTable = new QTableWidget(0, 3, m_prefsPage);
    m_prefsTable->setHorizontalHeaderLabels({tr("Key"), tr("Type"), tr("Value")});
    m_prefsTable->horizontalHeader()->setStretchLastSection(true);
    m_prefsTable->verticalHeader()->hide();
    m_prefsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_prefsTable->setColumnWidth(KeyColumn, 220);
    m_prefsTable->setColumnWidth(TypeColumn, 150);
    m_prefsTable->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    pl->addWidget(m_prefsTable, 1);
    auto *pb = new QHBoxLayout;
    pb->setSpacing(8);
    m_addBtn = new QPushButton(tr("Add…"), m_prefsPage);
    m_removeBtn = new QPushButton(tr("Remove"), m_prefsPage);
    m_follow = new QCheckBox(tr("Follow the app's changes"), m_prefsPage);
    m_follow->setChecked(true);
    m_follow->setToolTip(tr("Read the file again every two seconds while it is not being edited"));
    m_revertBtn = new QPushButton(tr("Revert"), m_prefsPage);
    m_saveBtn = new QPushButton(tr("Save to Device"), m_prefsPage);
    m_saveBtn->setObjectName(QStringLiteral("primaryBtn"));
    pb->addWidget(m_addBtn);
    pb->addWidget(m_removeBtn);
    pb->addSpacing(12);
    pb->addWidget(m_follow);
    pb->addStretch(1);
    pb->addWidget(m_revertBtn);
    pb->addWidget(m_saveBtn);
    pl->addLayout(pb);
    m_stack->addWidget(m_prefsPage);

    // Database.
    m_dbPage = new QWidget(m_stack);
    auto *dl = new QVBoxLayout(m_dbPage);
    dl->setContentsMargins(0, 0, 0, 0);
    dl->setSpacing(10);
    auto *db = new QHBoxLayout;
    db->setSpacing(8);
    m_tables = new QComboBox(m_dbPage);
    m_tables->setMinimumWidth(220);
    db->addWidget(new QLabel(tr("Table:"), m_dbPage));
    db->addWidget(m_tables);
    m_rowsLabel = new QLabel(m_dbPage);
    m_rowsLabel->setObjectName(QStringLiteral("mutedLabel"));
    db->addWidget(m_rowsLabel, 1);
    m_prevBtn = new QPushButton(tr("Previous"), m_dbPage);
    m_nextBtn = new QPushButton(tr("Next"), m_dbPage);
    db->addWidget(m_prevBtn);
    db->addWidget(m_nextBtn);
    dl->addLayout(db);
    m_rows = new QTableWidget(m_dbPage);
    m_rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_rows->verticalHeader()->setDefaultSectionSize(m_rows->verticalHeader()->defaultSectionSize());
    m_rows->horizontalHeader()->setStretchLastSection(true);
    dl->addWidget(m_rows, 1);
    m_schema = new QPlainTextEdit(m_dbPage);
    m_schema->setReadOnly(true);
    m_schema->setMaximumHeight(90);
    m_schema->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    dl->addWidget(m_schema);
    m_stack->addWidget(m_dbPage);

    // Text (also hex and Proto DataStore fields).
    m_text = new QPlainTextEdit(m_stack);
    m_text->setReadOnly(true);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_stack->addWidget(m_text);

    auto *scroll = new QScrollArea(m_stack);
    m_image = new QLabel(scroll);
    m_image->setAlignment(Qt::AlignCenter);
    scroll->setWidget(m_image);
    scroll->setWidgetResizable(true);
    m_stack->addWidget(scroll);

    rightLayout->addWidget(m_stack, 1);
    split->addWidget(right);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(6);
    split->setSizes({370, 750});
    layout->addWidget(split, 1);

    auto *bottom = new QHBoxLayout;
    bottom->setSpacing(12);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    bottom->addWidget(m_status, 1);
    auto *close = new QPushButton(tr("Close"), this);
    bottom->addWidget(close);
    layout->addLayout(bottom);

    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_refreshBtn, &QPushButton::clicked, this, &AppDataDialog::refresh);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        const QString path = item ? item->data(0, kPathRole).toString() : QString();
        if (path.isEmpty() || path == m_current)
            return;
        if (m_dirty) {
            const auto answer = QMessageBox::question(this, tr("App Data"), tr("Discard the changes to %1?").arg(m_current),
                                                      QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
            if (answer != QMessageBox::Discard) {
                QTimer::singleShot(0, this, [this] {
                    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
                        if ((*it)->data(0, kPathRole).toString() == m_current)
                            m_tree->setCurrentItem(*it);
                });
                return;
            }
        }
        openFile(path);
    });
    connect(m_prefsTable, &QTableWidget::cellChanged, this, &AppDataDialog::prefCellChanged);
    connect(m_addBtn, &QPushButton::clicked, this, &AppDataDialog::addPref);
    connect(m_removeBtn, &QPushButton::clicked, this, &AppDataDialog::removePref);
    connect(m_revertBtn, &QPushButton::clicked, this, [this] {
        showBytes(m_current, m_bytes, false);
        setStatus(tr("Changes discarded"));
    });
    connect(m_saveBtn, &QPushButton::clicked, this, &AppDataDialog::savePrefs);
    connect(m_saveCopyBtn, &QPushButton::clicked, this, &AppDataDialog::saveToComputer);
    connect(m_deleteBtn, &QPushButton::clicked, this, &AppDataDialog::deleteFile);
    connect(m_tables, &QComboBox::currentIndexChanged, this, [this] {
        m_page = 0;
        showTablePage();
    });
    connect(m_prevBtn, &QPushButton::clicked, this, [this] {
        m_page = qMax(0, m_page - 1);
        showTablePage();
    });
    connect(m_nextBtn, &QPushButton::clicked, this, [this] {
        ++m_page;
        showTablePage();
    });
    m_followTimer->setInterval(2000);
    connect(m_followTimer, &QTimer::timeout, this, &AppDataDialog::follow);
    m_followTimer->start();

    m_saveCopyBtn->setEnabled(false);
    m_deleteBtn->setEnabled(false);
    for (QPushButton *b : findChildren<QPushButton *>())
        b->setAutoDefault(false);
    showMessage(QString());
    ResourceDialogStyle::apply(this);
}

AppDataDialog::~AppDataDialog() = default;

void AppDataDialog::setTarget(const QString &adb, const QString &serial, const QString &deviceLabel, const QString &appId)
{
    const bool same = serial == m_serial && appId == m_appId;
    m_adb = adb;
    m_serial = serial;
    m_label = deviceLabel;
    m_appId = appId;
    m_subtitle->setText(tr("%1 on %2: the app's private folder, read as the app (debug builds only)").arg(appId, deviceLabel));
    if (!same) {
        m_current.clear();
        m_dirty = false;
        m_tree->clear();
    }
    refresh();
}

void AppDataDialog::setStatus(const QString &text, int kind)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_status->setStyleSheet(kind == 1 ? QStringLiteral("color: %1;").arg(t.danger.name())
                            : kind == 2 ? QStringLiteral("color: %1;").arg(t.success.name())
                                        : QString());
    m_status->setText(text);
}

void AppDataDialog::showMessage(const QString &text)
{
    m_message->setText(text);
    m_stack->setCurrentIndex(MessagePage);
}

const AppData::File *AppDataDialog::fileInfo(const QString &path) const
{
    for (const AppData::File &f : m_files)
        if (f.path == path)
            return &f;
    return nullptr;
}

void AppDataDialog::refresh()
{
    if (m_serial.isEmpty() || m_appId.isEmpty())
        return;
    const int generation = ++m_generation;
    m_refreshBtn->setEnabled(false);
    setStatus(tr("Listing the files of %1…").arg(m_appId));
    AppData::list(this, m_adb, m_serial, m_appId, [this, generation](const QList<AppData::File> &files, const QString &error) {
        if (generation != m_generation)
            return;
        m_refreshBtn->setEnabled(true);
        if (!error.isEmpty()) {
            m_files.clear();
            m_tree->clear();
            m_current.clear();
            setFileHeader(QString(), 0);
            m_saveCopyBtn->setEnabled(false);
            m_deleteBtn->setEnabled(false);
            showMessage(error);
            setStatus(QString());
            return;
        }
        m_files = files;
        m_tree->blockSignals(true);
        m_tree->clear();
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        QHash<QString, QTreeWidgetItem *> folders;
        std::function<QTreeWidgetItem *(const QString &)> folder = [&](const QString &dir) -> QTreeWidgetItem * {
            if (dir.isEmpty())
                return nullptr;
            if (QTreeWidgetItem *f = folders.value(dir))
                return f;
            QTreeWidgetItem *parent = folder(dir.section(QLatin1Char('/'), 0, -2));
            auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
            item->setText(0, dir.section(QLatin1Char('/'), -1));
            // the folders where an app keeps its settings and databases open; caches stay closed
            const QString top = dir.section(QLatin1Char('/'), 0, 0);
            item->setExpanded(top != QLatin1String("cache") && top != QLatin1String("code_cache") && top != QLatin1String("app_webview"));
            folders.insert(dir, item);
            return item;
        };
        QTreeWidgetItem *select = nullptr;
        for (const AppData::File &f : std::as_const(m_files)) {
            QTreeWidgetItem *parent = folder(f.path.section(QLatin1Char('/'), 0, -2));
            auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
            item->setText(0, f.path.section(QLatin1Char('/'), -1));
            item->setText(1, BuildSize::sizeText(f.size));
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setData(0, kPathRole, f.path);
            item->setToolTip(0, QStringLiteral("%1\n%2 · %3")
                                    .arg(f.path, kindText(AppData::kindOf(f.path)),
                                         QLocale().toString(QDateTime::fromSecsSinceEpoch(f.modified), QLocale::ShortFormat)));
            if (AppData::kindOf(f.path) == AppData::Kind::DatabaseSidecar)
                item->setForeground(0, t.textMuted);
            if (f.path == m_current)
                select = item;
        }
        m_tree->sortItems(0, Qt::AscendingOrder);
        m_tree->blockSignals(false);
        setStatus(m_files.isEmpty() ? tr("The app has no files yet") : (m_files.size() == 1 ? tr("1 file") : tr("%1 files").arg(m_files.size())));
        if (select) {
            m_tree->setCurrentItem(select);
            if (!m_dirty)
                openFile(m_current); // read again
        } else if (!m_current.isEmpty()) {
            m_current.clear();
            setFileHeader(QString(), 0);
            showMessage(tr("The file is gone"));
        } else {
            setFileHeader(QString(), 0);
            showMessage(tr("Pick a file: shared_prefs/ holds SharedPreferences, files/datastore/ DataStore files, databases/ the "
                           "SQLite and Room databases."));
        }
    });
}

void AppDataDialog::setFileHeader(const QString &path, qint64 size)
{
    m_fileLabel->setFullText(path);
    m_fileInfo->setText(path.isEmpty() ? QString() : QStringLiteral("%1 · %2").arg(kindText(m_kind), BuildSize::sizeText(size)));
}

void AppDataDialog::openFile(const QString &path)
{
    const AppData::File *f = fileInfo(path);
    if (!f)
        return;
    m_current = path;
    m_dirty = false;
    m_kind = AppData::kindOf(path);
    m_saveCopyBtn->setEnabled(true);
    m_deleteBtn->setEnabled(true);
    setFileHeader(path, f->size);
    if (m_kind == AppData::Kind::DatabaseSidecar) {
        showMessage(tr("SQLite keeps the newest changes of a database in its -wal file until it copies them into the database: QODE reads "
                       "both together. Pick the database itself."));
        return;
    }
    if (f->size > 64ll * 1024 * 1024 && m_kind != AppData::Kind::Database) {
        showMessage(tr("%1 is too large to show here: Save to Computer… copies it.").arg(BuildSize::sizeText(f->size)));
        return;
    }
    const int generation = ++m_generation;
    m_busy = true;
    setStatus(tr("Reading %1…").arg(path));
    AppData::read(this, m_adb, m_serial, m_appId, path, [this, path, generation](const QByteArray &data, const QString &error) {
        if (generation != m_generation || path != m_current)
            return;
        if (!error.isEmpty()) {
            m_busy = false;
            showMessage(error);
            setStatus(QString());
            return;
        }
        if (AppData::kindOf(path, data.left(64)) != AppData::Kind::Database || !fileInfo(path + QStringLiteral("-wal"))) {
            m_busy = false;
            showBytes(path, data, false);
            setStatus(QString());
            return;
        }
        AppData::read(this, m_adb, m_serial, m_appId, path + QStringLiteral("-wal"), [this, path, data, generation](const QByteArray &wal, const QString &) {
            if (generation != m_generation || path != m_current)
                return;
            m_busy = false;
            m_bytes = data;
            m_kind = AppData::Kind::Database;
            showDatabase(data, wal);
            setStatus(QString());
        });
    });
}

void AppDataDialog::showBytes(const QString &path, const QByteArray &data, bool reload)
{
    m_bytes = data;
    m_kind = AppData::kindOf(path, data.left(512));
    QString error;
    switch (m_kind) {
    case AppData::Kind::SharedPreferences:
        m_prefs = AppData::parseSharedPreferences(data, &error);
        break;
    case AppData::Kind::PreferencesDataStore:
        m_prefs = AppData::parseDataStore(data, &error);
        break;
    case AppData::Kind::Database:
        showDatabase(data, QByteArray());
        return;
    case AppData::Kind::ProtoDataStore:
        m_text->setPlainText(AppData::protobufText(data));
        m_stack->setCurrentIndex(TextPage);
        return;
    case AppData::Kind::Text:
        if (!reload || m_text->toPlainText() != QString::fromUtf8(data))
            m_text->setPlainText(QString::fromUtf8(data));
        m_stack->setCurrentIndex(TextPage);
        return;
    case AppData::Kind::Image: {
        const QImage img = QImage::fromData(data);
        if (img.isNull()) {
            m_text->setPlainText(hexDump(data, 64 * 1024));
            m_stack->setCurrentIndex(TextPage);
            return;
        }
        m_image->setPixmap(QPixmap::fromImage(img));
        m_stack->setCurrentIndex(ImagePage);
        return;
    }
    default:
        m_text->setPlainText(hexDump(data, 64 * 1024));
        m_stack->setCurrentIndex(TextPage);
        return;
    }
    if (!error.isEmpty()) {
        m_text->setPlainText(error + QStringLiteral("\n\n") + QString::fromUtf8(data.left(64 * 1024)));
        m_stack->setCurrentIndex(TextPage);
        return;
    }
    showPrefs(m_kind == AppData::Kind::PreferencesDataStore);
}

void AppDataDialog::showPrefs(bool dataStore)
{
    m_filling = true;
    const int keep = m_prefsTable->currentRow();
    m_prefsTable->setRowCount(0);
    m_prefsTable->setRowCount(int(m_prefs.size()));
    const QStringList types = AppData::prefTypes(dataStore);
    for (int i = 0; i < m_prefs.size(); ++i) {
        const AppData::Pref &p = m_prefs.at(i);
        m_prefsTable->setItem(i, KeyColumn, new QTableWidgetItem(p.key));
        auto *type = new QComboBox(m_prefsTable);
        type->addItems(types);
        if (!types.contains(p.type))
            type->addItem(p.type);
        type->setCurrentText(p.type);
        type->setEnabled(p.type != QLatin1String("null"));
        connect(type, &QComboBox::currentTextChanged, this, [this, type](const QString &text) {
            for (int r = 0; r < m_prefsTable->rowCount(); ++r)
                if (m_prefsTable->cellWidget(r, TypeColumn) == type) {
                    AppData::Pref &pref = m_prefs[r];
                    QString error;
                    const QString current = AppData::valueText(pref);
                    if (!AppData::setValue(pref, text, current, &error)) {
                        // a value that does not fit the new type: its empty value instead
                        AppData::setValue(pref, text,
                                          text == QLatin1String("boolean") ? QStringLiteral("false")
                                          : text == QLatin1String("set")   ? QStringLiteral("[]")
                                          : text == QLatin1String("string") || text == QLatin1String("bytes") ? QString()
                                                                                                                : QStringLiteral("0"),
                                          &error);
                    }
                    m_filling = true;
                    m_prefsTable->item(r, ValueColumn)->setText(AppData::valueText(pref));
                    m_filling = false;
                    setDirty(true);
                }
        });
        m_prefsTable->setCellWidget(i, TypeColumn, type);
        auto *value = new QTableWidgetItem(AppData::valueText(p));
        value->setToolTip(tr("Double-click to change it"));
        m_prefsTable->setItem(i, ValueColumn, value);
    }
    if (keep >= 0 && keep < m_prefsTable->rowCount())
        m_prefsTable->selectRow(keep);
    m_prefsHint->setText(dataStore
                             ? tr("Values as the app's DataStore reads them. Save to Device stops the app, writes the file and starts the app again: "
                                  "DataStore keeps the values in memory and would not see the change otherwise.")
                             : tr("Values as the app reads them with getSharedPreferences(). Save to Device stops the app, writes the file and starts "
                                  "the app again: Android keeps the values in memory and the app would write its own back."));
    m_filling = false;
    setDirty(false);
    m_stack->setCurrentIndex(PrefsPage);
}

void AppDataDialog::setDirty(bool dirty)
{
    m_dirty = dirty;
    m_saveBtn->setEnabled(dirty);
    m_revertBtn->setEnabled(dirty);
}

void AppDataDialog::prefCellChanged(int row, int column)
{
    if (m_filling || row < 0 || row >= m_prefs.size())
        return;
    AppData::Pref &p = m_prefs[row];
    QTableWidgetItem *item = m_prefsTable->item(row, column);
    if (!item)
        return;
    if (column == KeyColumn) {
        const QString key = item->text();
        bool taken = key.isEmpty();
        for (int i = 0; i < m_prefs.size(); ++i)
            if (i != row && m_prefs.at(i).key == key)
                taken = true;
        if (taken) {
            setStatus(key.isEmpty() ? tr("A key cannot be empty") : tr("%1 is already a key").arg(key), 1);
            m_filling = true;
            item->setText(p.key);
            m_filling = false;
            return;
        }
        p.key = key;
    } else if (column == ValueColumn) {
        QString error;
        if (!AppData::setValue(p, p.type, item->text(), &error)) {
            setStatus(error, 1);
            m_filling = true;
            item->setText(AppData::valueText(p));
            m_filling = false;
            return;
        }
        m_filling = true;
        item->setText(AppData::valueText(p)); // normalised: "1.50" → "1.5"
        m_filling = false;
    }
    setStatus(tr("Changed: Save to Device writes it"));
    setDirty(true);
}

void AppDataDialog::addPref()
{
    const bool dataStore = m_kind == AppData::Kind::PreferencesDataStore;
    QDialog d(this);
    d.setWindowTitle(tr("Add a Value"));
    d.setMinimumWidth(460);
    auto *form = new QFormLayout(&d);
    auto *key = new QLineEdit(&d);
    auto *type = new QComboBox(&d);
    type->addItems(AppData::prefTypes(dataStore));
    auto *value = new QLineEdit(&d);
    value->setPlaceholderText(tr("a set: [\"a\", \"b\"]; a boolean: true or false"));
    form->addRow(tr("Key:"), key);
    form->addRow(tr("Type:"), type);
    form->addRow(tr("Value:"), value);
    auto *error = new QLabel(&d);
    error->setWordWrap(true);
    form->addRow(error);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    AppData::Pref p;
    connect(buttons, &QDialogButtonBox::accepted, &d, [&] {
        QString why;
        for (const AppData::Pref &x : std::as_const(m_prefs))
            if (x.key == key->text())
                why = tr("%1 is already a key").arg(key->text());
        if (key->text().isEmpty())
            why = tr("Type a key");
        p.key = key->text();
        if (why.isEmpty())
            AppData::setValue(p, type->currentText(), value->text(), &why);
        if (!why.isEmpty()) {
            error->setText(why);
            return;
        }
        d.accept();
    });
    ResourceDialogStyle::apply(&d);
    if (d.exec() != QDialog::Accepted)
        return;
    m_prefs << p;
    showPrefs(dataStore);
    m_prefsTable->selectRow(int(m_prefs.size()) - 1);
    setDirty(true);
    setStatus(tr("Added %1: Save to Device writes it").arg(p.key));
}

void AppDataDialog::removePref()
{
    const int row = m_prefsTable->currentRow();
    if (row < 0 || row >= m_prefs.size())
        return;
    const QString key = m_prefs.at(row).key;
    m_prefs.removeAt(row);
    showPrefs(m_kind == AppData::Kind::PreferencesDataStore);
    setDirty(true);
    setStatus(tr("Removed %1: Save to Device writes it").arg(key));
}

void AppDataDialog::savePrefs()
{
    if (m_current.isEmpty() || !m_dirty)
        return;
    const QByteArray data =
        m_kind == AppData::Kind::PreferencesDataStore ? AppData::writeDataStore(m_prefs) : AppData::writeSharedPreferences(m_prefs);
    const QString path = m_current;
    m_saveBtn->setEnabled(false);
    m_busy = true;
    setStatus(tr("Writing %1 on %2…").arg(path, m_label));
    AppData::write(this, m_adb, m_serial, m_appId, path, data, [this, path, data](const QString &error, bool restarted) {
        m_busy = false;
        if (!error.isEmpty()) {
            m_saveBtn->setEnabled(true);
            setStatus(tr("Not saved: %1").arg(error), 1);
            return;
        }
        if (path == m_current) {
            m_bytes = data;
            setDirty(false);
        }
        const QString saved = restarted ? tr("Saved %1: the app was stopped for it and started again, it reads the new values now").arg(path)
                                        : tr("Saved %1: the app reads the new values when it starts").arg(path);
        // the new size in the list and the header
        for (AppData::File &f : m_files)
            if (f.path == path)
                f.size = data.size();
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if ((*it)->data(0, kPathRole).toString() == path)
                (*it)->setText(1, BuildSize::sizeText(data.size()));
        if (path == m_current)
            setFileHeader(path, data.size());
        setStatus(saved, 2);
    });
}

void AppDataDialog::showDatabase(const QByteArray &data, const QByteArray &wal)
{
    m_db = std::make_unique<SqliteReader>();
    QString error;
    if (!m_db->open(data, wal, &error)) {
        m_db.reset();
        showMessage(error);
        return;
    }
    m_dbCopy = m_db->consolidated();
    const QString keep = m_tables->currentText();
    m_tables->blockSignals(true);
    m_tables->clear();
    for (const SqliteReader::Table &t : m_db->tables())
        m_tables->addItem(t.type == QLatin1String("view") ? tr("%1 (view)").arg(t.name) : t.name, t.name);
    const int idx = m_tables->findData(keep.section(QLatin1Char(' '), 0, 0));
    m_tables->setCurrentIndex(idx >= 0 ? idx : 0);
    m_tables->blockSignals(false);
    m_stack->setCurrentIndex(DbPage);
    showTablePage();
}

void AppDataDialog::showTablePage()
{
    if (!m_db)
        return;
    const SqliteReader::Table *t = m_db->table(m_tables->currentData().toString());
    m_rows->clear();
    m_rows->setRowCount(0);
    if (!t) {
        m_rowsLabel->clear();
        m_schema->clear();
        return;
    }
    m_schema->setPlainText(t->sql);
    QStringList headers;
    for (const SqliteReader::Column &c : t->columns)
        headers << (c.type.isEmpty() ? c.name : QStringLiteral("%1\n%2").arg(c.name, c.type));
    m_rows->setColumnCount(int(headers.size()));
    m_rows->setHorizontalHeaderLabels(headers);
    if (t->type == QLatin1String("view")) {
        m_rowsLabel->setText(tr("A view: its rows come from a query, see its SQL below"));
        m_prevBtn->setEnabled(false);
        m_nextBtn->setEnabled(false);
        return;
    }
    QList<QVariantList> rows;
    qint64 total = 0;
    QString error;
    const bool ok = m_db->rows(*t, m_page * kRowsPerPage, kRowsPerPage, &rows, &total, &error);
    if (m_page > 0 && m_page * kRowsPerPage >= total) {
        m_page = int(qMax<qint64>(0, (total - 1) / kRowsPerPage));
        showTablePage();
        return;
    }
    const Theme th = Theme::byName(SettingsManager::instance().theme());
    m_rows->setRowCount(int(rows.size()));
    for (int r = 0; r < rows.size(); ++r)
        for (int c = 0; c < rows.at(r).size() && c < headers.size(); ++c) {
            QString tip;
            const QVariant &v = rows.at(r).at(c);
            auto *item = new QTableWidgetItem(cellText(v, &tip));
            if (!tip.isEmpty())
                item->setToolTip(tip);
            if (v.isNull())
                item->setForeground(th.textMuted);
            if (v.typeId() == QMetaType::LongLong || v.typeId() == QMetaType::Double)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            m_rows->setItem(r, c, item);
        }
    m_rows->resizeColumnsToContents();
    for (int c = 0; c < m_rows->columnCount(); ++c)
        m_rows->setColumnWidth(c, qMin(m_rows->columnWidth(c), 320));
    const qint64 first = total ? qint64(m_page) * kRowsPerPage + 1 : 0;
    QString label = total ? tr("Rows %1–%2 of %3").arg(QLocale().toString(first), QLocale().toString(first + rows.size() - 1), QLocale().toString(total))
                          : tr("No rows");
    if (!ok)
        label += QStringLiteral(" · ") + error;
    m_rowsLabel->setText(label);
    m_prevBtn->setEnabled(m_page > 0);
    m_nextBtn->setEnabled(qint64(m_page + 1) * kRowsPerPage < total);
}

void AppDataDialog::saveToComputer()
{
    if (m_current.isEmpty())
        return;
    const bool db = m_kind == AppData::Kind::Database && !m_dbCopy.isEmpty();
    const QString name = m_current.section(QLatin1Char('/'), -1);
    const QString target = FileDialogs::getSaveFileName(this, tr("Save %1").arg(name), QDir::homePath() + QLatin1Char('/') + name);
    if (target.isEmpty())
        return;
    auto save = [this, target](const QByteArray &data) {
        QSaveFile f(target);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
            setStatus(tr("Could not write %1").arg(QDir::toNativeSeparators(target)), 1);
            return;
        }
        setStatus(tr("Saved %1").arg(QDir::toNativeSeparators(target)), 2);
    };
    if (db) {
        save(m_dbCopy); // with the -wal's changes in it: one file any SQLite tool opens
        return;
    }
    const QString path = m_current;
    setStatus(tr("Reading %1…").arg(path));
    AppData::read(this, m_adb, m_serial, m_appId, path, [this, save](const QByteArray &data, const QString &error) {
        if (!error.isEmpty())
            setStatus(error, 1);
        else
            save(data);
    });
}

void AppDataDialog::deleteFile()
{
    if (m_current.isEmpty())
        return;
    QStringList doomed{m_current};
    if (m_kind == AppData::Kind::Database)
        for (const char *suffix : {"-wal", "-shm", "-journal"})
            if (fileInfo(m_current + QLatin1String(suffix)))
                doomed << m_current + QLatin1String(suffix);
    if (QMessageBox::question(this, tr("Delete"), tr("Delete %1 from the app's data on %2?\n\nThe app may need it: a running app can also write it again.")
                                                      .arg(doomed.join(QStringLiteral(", ")), m_label),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    auto remaining = std::make_shared<int>(int(doomed.size()));
    auto failed = std::make_shared<QString>();
    for (const QString &path : std::as_const(doomed))
        AppData::remove(this, m_adb, m_serial, m_appId, path, [this, remaining, failed](const QString &error) {
            if (!error.isEmpty())
                *failed = error;
            if (--*remaining > 0)
                return;
            if (failed->isEmpty()) {
                setStatus(tr("Deleted"), 2);
                m_dirty = false;
            } else {
                setStatus(*failed, 1);
            }
            refresh();
        });
}

void AppDataDialog::follow()
{
    if (!isVisible() || m_busy || m_dirty || m_current.isEmpty() || !m_follow->isChecked())
        return;
    if (m_kind != AppData::Kind::SharedPreferences && m_kind != AppData::Kind::PreferencesDataStore && m_kind != AppData::Kind::Text
        && m_kind != AppData::Kind::ProtoDataStore)
        return;
    if (QWidget *f = QApplication::focusWidget(); f && m_prefsTable->viewport()->isAncestorOf(f))
        return; // a value being typed
    const QString path = m_current;
    const int generation = m_generation;
    m_busy = true;
    AppData::read(this, m_adb, m_serial, m_appId, path, [this, path, generation](const QByteArray &data, const QString &error) {
        m_busy = false;
        if (generation != m_generation || path != m_current || m_dirty || !error.isEmpty() || data == m_bytes)
            return;
        showBytes(path, data, true);
        setStatus(tr("%1 changed on the device: shown as the app wrote it (%2)")
                      .arg(path, QLocale().toString(QTime::currentTime(), QLocale::ShortFormat)));
    });
}
