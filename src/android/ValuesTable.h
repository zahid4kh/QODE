#pragma once

#include "android/ResourceXml.h"
#include "android/StringTranslate.h"

#include <QColor>
#include <QHash>
#include <QSet>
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
//             and missing translations marked, a filter for the missing ones; Add Language creates values-xx/strings.xml;
//             Translate Missing fills a language's missing texts in with one request to the chat's model (Hooks::translate)
//             and marks them "needs review" (kept per project by MainWindow, not in the XML) until Mark Reviewed or an
//             edit of the cell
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
        // Strings: the model that fills translations in ("" when none can: no key), the request (the answer comes to
        // `done` later: the reply's text, or an error), and the names marked "needs review" per language folder.
        std::function<QString()> translator;
        std::function<void(const QString &system, const QString &prompt, std::function<void(const QString &reply, const QString &error)> done)> translate;
        std::function<QStringList(const QString &folder)> review;
        std::function<void(const QString &folder, const QStringList &names)> setReview;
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
    // Translate Missing: the items a language folder lacks (translatable, default text without markup; a plural only
    // when the folder has none of its forms).
    QList<StringTranslate::Item> missingItems(const QString &folder) const;
    void translateMissing();
    void startTranslation(const QString &folder);
    void writeTranslations(const QString &folder, const QList<StringTranslate::Item> &items, const QString &reply, const QString &error);
    void setReviewed(const QString &folder, const QStringList &names, bool review);
    bool needsReview(const QString &folder, const QString &name) const { return m_review.value(folder).contains(name); }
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
    QCheckBox *m_reviewOnly = nullptr;
    QToolButton *m_addLanguage = nullptr;
    QToolButton *m_translate = nullptr;
    QLabel *m_status = nullptr;            // the last translation's outcome
    QString m_translating;                 // the folder being filled in, "" when none
    QHash<QString, QSet<QString>> m_review; // folder → names that need review
    QToolButton *m_addRow;
    QToolButton *m_removeRow;
    QLabel *m_summary;
    QTableWidget *m_table;
    QTimer *m_poll;
};
