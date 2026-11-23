#pragma once

#include "android/AndroidResources.h"

#include <QDialog>
#include <QImage>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSpinBox;

// Adding drawables to a module's res/ folder. Both dialogs only collect and preview: MainWindow writes the files.

// An SVG file as a VectorDrawable (SvgToVector): the original and the converted drawing side by side, what was left
// out, the name, the size in dp and the drawable folder.
class VectorImportDialog : public QDialog
{
    Q_OBJECT
public:
    VectorImportDialog(const QString &resDir, const QList<AndroidResources::Item> &items, QWidget *parent = nullptr);
    void setSource(const QString &svgFile);
    QString name() const;
    QString file() const; // <res>/<folder>/<name>.xml
    QString xml() const { return m_xml; }

    void accept() override;

private:
    void browse();
    void convert();
    void validate();

    QString m_resDir;
    QList<AndroidResources::Item> m_items;
    QString m_svg, m_xml;
    QLineEdit *m_source;
    QLineEdit *m_name;
    QDoubleSpinBox *m_width;
    QDoubleSpinBox *m_height;
    QComboBox *m_folder;
    QLabel *m_original;
    QLabel *m_converted;
    QLabel *m_warnings;
    QLabel *m_problem;
    QPushButton *m_ok;
    double m_aspect = 1;
};

// A PNG / JPEG / WebP picture: copied as it is into drawable-nodpi (or another folder), or scaled for each screen
// density from a size in dp (mdpi 1×, hdpi 1.5×, xhdpi 2×, xxhdpi 3×, xxxhdpi 4×).
class PictureImportDialog : public QDialog
{
    Q_OBJECT
public:
    PictureImportDialog(const QString &resDir, const QList<AndroidResources::Item> &items, QWidget *parent = nullptr);
    void setSource(const QString &file);
    QString name() const;
    // The files to write: absolute path → bytes (PNG for scaled pictures; the original bytes when copied).
    QList<QPair<QString, QByteArray>> outputs() const;

    void accept() override;

private:
    void browse();
    void load();
    void validate();

    QString m_resDir;
    QList<AndroidResources::Item> m_items;
    QImage m_image;
    QLineEdit *m_source;
    QLineEdit *m_name;
    QRadioButton *m_asIs;
    QRadioButton *m_scaled;
    QComboBox *m_folder;
    QSpinBox *m_dp;
    QLabel *m_preview;
    QLabel *m_info;
    QLabel *m_problem;
    QPushButton *m_ok;
};

// A name for a file resource from a file name: lower case, [a-z0-9_], not starting with a digit.
QString drawableNameFrom(const QString &fileName);
// "" when `name` can be a file resource name, else why not.
QString drawableNameProblem(const QString &name);
