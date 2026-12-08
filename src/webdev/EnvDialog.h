#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QTableWidget;
class QTreeWidget;

// Edits the .env files next to the server's package.json as a KEY / VALUE table. Saving rewrites only the lines that
// changed: comments, blank lines, `export` prefixes and untouched entries stay exactly as they were. Below the table it
// lists the variables the app's code reads that no .env file loaded in development sets (EnvUsage), each with Add, and
// those browser code reads without the prefix the framework needs there.
class EnvDialog : public QDialog
{
    Q_OBJECT
public:
    // `serverActive` offers to restart the running server after saving (most frameworks read .env only at start).
    // `framework` is WebProject::framework, for the browser prefix check.
    EnvDialog(const QString &dir, bool serverActive, const QString &framework, QWidget *parent = nullptr);

signals:
    void openFileRequested(const QString &path);
    void saved(bool restartServer);

private:
    struct Entry
    {
        QString key, value;
    };
    void loadFile(const QString &name);
    bool save();
    bool confirmDiscard();
    void addRow(const QString &key = {}, const QString &value = {});
    QString currentName() const;
    QString pathOf(const QString &name) const;
    void fillMissing(const QString &framework);
    void addMissing(bool all);
    void updateMissingNote();

    QString m_dir;
    QComboBox *m_files;
    QTableWidget *m_table;
    QCheckBox *m_restart;
    QLabel *m_note;
    QWidget *m_missingBox = nullptr;
    QLabel *m_missingNote = nullptr;
    QTreeWidget *m_missing = nullptr;
    QString m_loaded;       // file name shown in the table
    QStringList m_rawLines; // the file as read (without '\r'), for in-place rewriting
    bool m_crlf = false;    // the file's line endings, written back the same way
    QList<Entry> m_original;
    bool m_dirty = false;
    bool m_loading = false;
};
