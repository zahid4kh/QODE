#pragma once

#include "android/ResourceXml.h"

#include <QColor>
#include <QHash>
#include <QWidget>

#include <functional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QTableWidget;
class QTableWidgetItem;
class QTimer;
class QToolButton;

// The values of one kind in every values folder of a res/ directory, as a table: one row per resource, one column per
// folder (Default, German (de), night …). Shown in place of the text of a values file (the editor's Table / Text
// switch).
//
//   strings   strings and plurals (a row per quantity); a column per language; untranslatable keys (translatable="false")
//             and missing translations marked, a filter for the missing ones; Add Language creates values-xx/strings.xml
//   colors    a swatch per cell, the colour picker; an empty cell shows what the default folder gives
//   dimens    plain values
//
// Every change is a ResourceXml splice applied through Hooks::apply (the open document or the file), so the text, undo
// and local history follow; the table reads the files again after each change and while it is visible.
class ValuesTable : public QWidget
{
    Q_OBJECT
public:
    enum class Mode { Strings, Colors, Dimens };
    struct Hooks {
        std::function<QString(const QString &path)> text;                                                // open document, else file
        std::function<bool(const QString &path, const QList<ResourceXml::Edit> &edits, QString *error)> apply;
        std::function<void(const QString &file, int line, const QString &name)> open;
        std::function<QColor(const QString &value)> color;    // resolves @color/ references (colors)
        std::function<void(const QString &type)> add;         // a new resource of the type (NewResourceDialog)
        std::function<void(const QString &type, const QString &name)> rename; // everywhere, references too (may be empty)
    };

    ValuesTable(Mode mode, const QString &resDir, Hooks hooks, QWidget *parent = nullptr);

    // The mode a values file's table shows ("" path → none): the kind most of its elements are, if strings / plurals,
    // colours or dimens.
    static bool modeOf(const QString &text, Mode *mode);
    Mode mode() const { return m_mode; }
    QString resDir() const { return m_resDir; }
    // Selects the row of a resource (and the folder's column when given).
    void select(const QString &name, const QString &folder = QString());
    void reload();

protected:
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;

private:
    struct FileData {
        QString path, folder, text;
        ResourceXml::File parsed;
    };
    struct Where {
        int file = -1, entry = -1, item = -1; // item: the plurals' item (strings mode)
    };
    struct Row {
        QString type, name, quantity; // quantity: plurals rows
        bool translatable = true;
    };

    void rebuild();
    void applyFilter();
    void cellEdited(QTableWidgetItem *item);
    void writeCell(int row, int column, const QString &value);
    void showMenu(const QPoint &pos);
    void addLanguage();
    void removeRows();
    void pickColor(int row, int column);
    void setTranslatable(int row, bool on);
    bool applyEdits(const QString &path, const QList<ResourceXml::Edit> &edits);
    Where find(const QString &folder, const Row &row) const;
    QString fileFor(const QString &folder) const; // where a new value of this kind goes in a folder
    QString cellText(const Where &w, bool *markup) const;
    bool isTypeOfMode(const QString &type) const;
    QString folderTitle(const QString &folder) const;

    Mode m_mode;
    QString m_resDir;
    Hooks m_hooks;
    QList<FileData> m_files;
    QStringList m_folders; // the columns after the name (and the untranslatable box)
    QList<Row> m_rows;
    size_t m_signature = 0;
    bool m_filling = false;
    QLineEdit *m_filter;
    QCheckBox *m_missingOnly = nullptr;
    QToolButton *m_addLanguage = nullptr;
    QToolButton *m_addRow;
    QToolButton *m_removeRow;
    QLabel *m_summary;
    QTableWidget *m_table;
    QTimer *m_poll;
};
