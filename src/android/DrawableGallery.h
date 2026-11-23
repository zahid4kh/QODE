#pragma once

#include "android/AndroidResources.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// Every drawable and launcher icon of the project as a grid of pictures (ResourcePreview), with a large preview of the
// chosen one, its variants (densities, night, API levels) and what each file is. Adaptive icons can be seen in each
// launcher shape. Buttons add a vector from SVG, a picture or a new launcher icon (signals: MainWindow does it).
class DrawableGallery : public QDialog
{
    Q_OBJECT
public:
    explicit DrawableGallery(QWidget *parent = nullptr);
    void setItems(const QList<AndroidResources::Item> &items);
    void select(const QString &type, const QString &name);

signals:
    void openRequested(const QString &file);
    void revealRequested(const QString &file);
    void importRequested(const QString &kind); // "svg", "picture", "launcher"

private:
    void rebuild();
    void showCurrent();
    void showVariant();

    QList<AndroidResources::Item> m_items;
    QList<AndroidResources::Item> m_resources; // one per type and name (its default declaration)
    QLineEdit *m_filter;
    QListWidget *m_grid;
    QLabel *m_title;
    QLabel *m_preview;
    QWidget *m_maskRow; // "Launcher shape" and m_mask, shown for adaptive icons
    QComboBox *m_mask;
    QListWidget *m_variants;
    QLabel *m_info;
    QPushButton *m_open;
    QPushButton *m_reveal;
    QPushButton *m_copy;
};
