#pragma once

#include "android/AndroidResources.h"

#include <QHash>
#include <QIcon>
#include <QSet>
#include <QWidget>

#include <functional>

class QLineEdit;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

// The Resources section of the left panel (Android projects): the project's resources by kind (strings, colours,
// drawables, launcher icons …), one row per resource with its default value or a picture and the folders that vary it
// (de, night, xxhdpi …), each variant as a child row. A filter, a + menu, and a context menu per resource. Nothing is
// changed here: every action is a signal MainWindow carries out.
class ResourceBrowser : public QWidget
{
    Q_OBJECT
public:
    struct Module {
        QString name; // Gradle path without the leading ':' ("app")
        QString dir;  // absolute
    };
    struct Data {
        QList<AndroidResources::Item> items;
        QList<Module> modules;
    };

    explicit ResourceBrowser(QWidget *parent = nullptr);

    // Asked while the browser is visible (every 2 s and on refresh()); the tree is rebuilt only when the answer changed.
    void setSource(std::function<Data()> source);
    void refresh();
    // The Android project closed: nothing to show, nothing asked.
    void clear();

signals:
    void openRequested(const QString &file, int line, const QString &name);
    // "string", "color", "dimen", "bool", "integer" (a new value), "svg", "picture", "launcher"
    void addRequested(const QString &kind, const QString &moduleDir);
    void tableRequested(const QString &type, const QString &moduleDir); // the strings / colours table
    void galleryRequested(const QString &moduleDir);
    void usagesRequested(const QString &type, const QString &name);
    void renameRequested(const QString &type, const QString &name);
    void deleteRequested(const QList<AndroidResources::Item> &declarations);
    void revealRequested(const QString &file);

protected:
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;

private:
    void rebuild();
    void applyFilter();
    void showMenu(const QPoint &pos);
    void showAddMenu();
    QList<AndroidResources::Item> declarationsOf(QTreeWidgetItem *item) const;
    QString moduleDirOf(QTreeWidgetItem *item) const;
    QIcon iconFor(const AndroidResources::Item &item);
    QString kindFor(const AndroidResources::Item &item); // "vector", "png" … (cached with the icon)

    std::function<Data()> m_source;
    Data m_data;
    size_t m_signature = 0;
    QLineEdit *m_filter;
    QToolButton *m_add;
    QToolButton *m_table;
    QTreeWidget *m_tree;
    QTimer *m_poll;
    QSet<QString> m_expanded; // keys of open group rows, kept across rebuilds
    bool m_built = false;
    struct CachedIcon {
        qint64 stamp = 0;
        QIcon icon;
        QString kind; // ResourcePreview::kindOf
    };
    QHash<QString, CachedIcon> m_icons; // per file / colour value
};
