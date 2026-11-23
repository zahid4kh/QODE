#pragma once

#include "android/AndroidResources.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

// A new value resource (string, color, dimen, bool, integer) in a module's res/ folder: its name, value, the values
// folder (values, values-de, values-night …) and the file in it. The value is checked for its type and written the way
// aapt2 reads it (strings escaped).
class NewResourceDialog : public QDialog
{
    Q_OBJECT
public:
    // `resDir`: <module>/src/main/res. `items`: the project's resources, for names already taken.
    NewResourceDialog(const QString &type, const QString &resDir, const QList<AndroidResources::Item> &items, QWidget *parent = nullptr);

    void setName(const QString &name);
    void setValue(const QString &value);

    QString name() const;
    QString file() const;    // absolute path of the values file (may not exist yet)
    QString element() const; // the whole element to add

    // The usual file of a type in a values folder: strings.xml, colors.xml, dimens.xml, bools.xml, integers.xml.
    static QString defaultFile(const QString &type);
    // "" when `name` can be a resource name, else why not.
    static QString nameProblem(const QString &name);
    // "" when `value` is a valid value of `type` (color: #RGB…#AARRGGBB or a reference; dimen: 16dp …), else why not.
    static QString valueProblem(const QString &type, const QString &value);

    void accept() override;

private:
    void fillFiles();
    void validate();
    QString valueText() const;

    QString m_type, m_resDir;
    QList<AndroidResources::Item> m_items;
    QLineEdit *m_name;
    QLineEdit *m_value = nullptr;
    QPlainTextEdit *m_text = nullptr; // strings
    QToolButton *m_swatch = nullptr;  // colours
    QComboBox *m_folder;
    QComboBox *m_file;
    QCheckBox *m_translatable = nullptr;
    QLabel *m_problem;
    QPushButton *m_ok = nullptr;
};
