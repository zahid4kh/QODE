#pragma once

#include <QDialog>

class QListWidget;

namespace agent {

// The QODE chat's Command Permissions (model menu): command prefixes run without asking or always asked about, for
// this project (project JSON) and for every project (QODE settings). Saves on Save. See agent/CommandRules.
class CommandRulesDialog : public QDialog
{
    Q_OBJECT
public:
    // `hasProject`: offer the This project page. `chatGrants`: what the open chat allows besides (shown, not edited).
    CommandRulesDialog(bool hasProject, const QStringList &chatGrants, QWidget *parent = nullptr);
    void save() const;

private:
    QWidget *page(bool project);
    QListWidget *m_lists[2][2] = {}; // [project][allow]
    bool m_hasProject;
};

} // namespace agent
