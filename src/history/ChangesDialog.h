#pragma once

#include <QDialog>
#include <QVector>

class DiffPane;
class QHBoxLayout;
class QLabel;
class QListWidget;
class QPushButton;

// What changed between two moments, file by file (modeless): the changed files on the left (added / removed ones
// marked), the selected one side by side on the right. The texts come with the dialog; it reads nothing itself.
// Used for an Android crash's "Show changes" (the project at the last good run against the crashing one).
class ChangesDialog : public QDialog
{
    Q_OBJECT
public:
    struct File {
        QString path;    // absolute
        QString display; // relative to the project
        QString before, after;
        bool added = false, removed = false;
        bool missing = false; // a side is no longer in the local history
    };
    ChangesDialog(const QString &title, const QString &oldTitle, const QString &newTitle, const QVector<File> &files,
                  QWidget *parent = nullptr);
    // A button at the right of the bar (e.g. Fix with QODE); the caller connects it.
    QPushButton *addButton(const QString &text, const QString &toolTip);

private:
    void showFile(int row);

    QVector<File> m_files;
    QString m_oldTitle, m_newTitle;
    QListWidget *m_list;
    QLabel *m_stats;
    QPushButton *m_prev, *m_next;
    QHBoxLayout *m_bar;
    DiffPane *m_pane;
};
