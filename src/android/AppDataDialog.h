#pragma once

#include "android/AppData.h"

#include <QDialog>

#include <memory>

class ElidedLabel;
class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class SqliteReader;

// App Data (the device menu, Project > Inspect App Data…): the files of the app's private data folder on a device
// (AppData, run-as), shown by kind. SharedPreferences and Preferences DataStore files as a table whose values, types
// and keys can be changed, added and removed, then saved to the device (the app is stopped for the write and started
// again); while a preferences or text file is shown and not edited, it is read again every two seconds, so what the
// app writes shows as it happens. SQLite / Room databases (with their -wal) as tables of rows, read-only, with Save a
// Copy…; Proto DataStore files as their fields; text and images as they are; other files as hex. Any file can be
// saved to the computer or deleted.
class AppDataDialog : public QDialog
{
    Q_OBJECT
public:
    AppDataDialog(QWidget *parent = nullptr);
    ~AppDataDialog() override;

    // The device and app to show; lists the files again.
    void setTarget(const QString &adb, const QString &serial, const QString &deviceLabel, const QString &appId);
    QString serial() const { return m_serial; }
    QString appId() const { return m_appId; }

private:
    void refresh();
    void openFile(const QString &path);
    void showBytes(const QString &path, const QByteArray &data, bool reload);
    void showPrefs(bool dataStore);
    void showDatabase(const QByteArray &db, const QByteArray &wal);
    void showTablePage();
    void showMessage(const QString &text);
    void setFileHeader(const QString &path, qint64 size); // "" clears it
    void setStatus(const QString &text, int kind = 0); // 0 plain, 1 error, 2 success
    void setDirty(bool dirty);
    void prefCellChanged(int row, int column);
    void addPref();
    void removePref();
    void savePrefs();
    void saveToComputer();
    void deleteFile();
    void follow();
    const AppData::File *fileInfo(const QString &path) const;

    QString m_adb, m_serial, m_label, m_appId;
    QList<AppData::File> m_files;
    QString m_current;                 // the file shown
    AppData::Kind m_kind = AppData::Kind::Binary;
    QByteArray m_bytes;                // as read from the device
    QList<AppData::Pref> m_prefs;      // as edited
    std::unique_ptr<SqliteReader> m_db;
    QByteArray m_dbCopy;               // the database for Save a Copy… (WAL applied)
    int m_page = 0;
    bool m_dirty = false, m_busy = false, m_filling = false;
    int m_generation = 0;

    QLabel *m_subtitle, *m_fileInfo, *m_status;
    ElidedLabel *m_fileLabel;
    QPushButton *m_refreshBtn, *m_saveCopyBtn, *m_deleteBtn;
    QTreeWidget *m_tree;
    QStackedWidget *m_stack;
    QLabel *m_message;
    // preferences
    QWidget *m_prefsPage;
    QLabel *m_prefsHint;
    QTableWidget *m_prefsTable;
    QPushButton *m_addBtn, *m_removeBtn, *m_revertBtn, *m_saveBtn;
    QCheckBox *m_follow;
    // database
    QWidget *m_dbPage;
    QComboBox *m_tables;
    QLabel *m_rowsLabel;
    QPushButton *m_prevBtn, *m_nextBtn;
    QTableWidget *m_rows;
    QPlainTextEdit *m_schema;
    // text, image
    QPlainTextEdit *m_text;
    QLabel *m_image;
    QTimer *m_followTimer;
};
