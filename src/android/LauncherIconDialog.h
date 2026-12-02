#pragma once

#include <QColor>
#include <QDialog>
#include <QImage>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QToolButton;

// The app's launcher icon from one picture (PNG, JPEG, WebP or SVG), the way Android Studio's Image Asset tool writes it:
//   legacy     mipmap-mdpi … xxxhdpi/<name>.png (48dp: 48 to 192 px), the picture on the background colour
//   round      <name>_round.png in the same folders, cut to a circle
//   adaptive   mipmap-*/<name>_foreground.png (108dp: 108 to 432 px, the picture inside the 72dp the launcher shows),
//              mipmap-anydpi-v26/<name>.xml and <name>_round.xml with @color/<name>_background, optionally a
//              <monochrome> layer (Android 13 themed icons)
// It only collects and previews; MainWindow writes the files and the colour.
class LauncherIconDialog : public QDialog
{
    Q_OBJECT
public:
    // `resDir`: <module>/src/main/res. `name`: the manifest's android:icon name ("ic_launcher").
    LauncherIconDialog(const QString &resDir, const QString &name, QWidget *parent = nullptr);
    void setSource(const QString &file);

    struct Output {
        QList<QPair<QString, QByteArray>> pictures; // absolute path → PNG bytes
        QList<QPair<QString, QString>> xml;         // absolute path → text (adaptive icons)
        QStringList remove;                         // other files of the same names in those folders (.webp, .jpg …)
        QString colorName;                          // "" when no adaptive icon is written
        QColor color;
    };
    Output output(bool encode = true) const; // encode = false: the paths only (the file list)

    void accept() override;

private:
    void browse();
    void refresh();
    QImage legacy(int px, bool round) const;
    QImage foreground(int px) const;

    QString m_resDir;
    QString m_name;
    QImage m_image;
    QColor m_background = Qt::white;
    QLineEdit *m_source;
    QToolButton *m_color;
    QSlider *m_scale;
    QCheckBox *m_adaptive;
    QCheckBox *m_round;
    QCheckBox *m_monochrome;
    QList<QLabel *> m_previews; // circle, squircle, rounded square (adaptive); legacy; round
    QLabel *m_files;
    QLabel *m_problem;
    QPushButton *m_ok;
};
