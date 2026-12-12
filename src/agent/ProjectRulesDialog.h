#pragma once

#include <QDialog>

class QLabel;
class QPlainTextEdit;

namespace agent {

// The QODE chat's rules for one project: kept in QODE's per-project data (never in the project), added to the system
// prompt after AGENTS.md.
class ProjectRulesDialog : public QDialog
{
    Q_OBJECT
public:
    static constexpr int kMaxChars = 4000; // what the prompt takes; the rest is cut off

    ProjectRulesDialog(const QString &file, const QString &project, QWidget *parent = nullptr);

    static QString read(const QString &file);

private:
    void updateCount();
    void save();

    QString m_file;
    QPlainTextEdit *m_text;
    QLabel *m_count;
};

} // namespace agent
