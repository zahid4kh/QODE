#pragma once

#include "android/BuildSize.h"

#include <QDialog>

#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;

// The build size report window (Project > Analyze APK / Bundle Size…, the signed build's Size Report button, the
// Android bar's outputs menu): what an APK / AAB is made of and, when QODE saw an earlier build of the same module,
// variant and format, what changed: the biggest changes first ("+2.1 MB com.google.mlkit:barcode-scanning, new"),
// then tabs per category, library, resource type, native library and file, each with its change.
class BuildSizeDialog : public QDialog
{
    Q_OBJECT
public:
    // `inputsFor`: the analysis inputs of a file (its module, variant, the project's packages); `keyFor`: the key its
    // reports are kept under (BuildSize::storeKey).
    BuildSizeDialog(std::function<BuildSize::Inputs(const QString &file)> inputsFor, std::function<QString(const BuildSize::Inputs &)> keyFor,
                    QWidget *parent = nullptr);

    void analyze(const QString &file); // in a worker thread; the window shows the result

signals:
    void showInFolderRequested(const QString &path);

private:
    void showReport(const BuildSize::Report &report, const BuildSize::Report &previous);
    void fill(QTreeWidget *tree, const QList<BuildSize::Row> &rows, const QList<BuildSize::Row> &before, bool diff, bool withRemoved);
    void filterLibraries(const QString &text);

    std::function<BuildSize::Inputs(const QString &)> m_inputsFor;
    std::function<QString(const BuildSize::Inputs &)> m_keyFor;
    BuildSize::Report m_report, m_previous;
    QLabel *m_title, *m_summary, *m_changes, *m_notes;
    QTabWidget *m_tabs;
    QTreeWidget *m_categories, *m_libraries, *m_resources, *m_natives, *m_files;
    QLineEdit *m_filter;
    QPushButton *m_folderBtn, *m_copyBtn, *m_openBtn;
    int m_generation = 0;
};
