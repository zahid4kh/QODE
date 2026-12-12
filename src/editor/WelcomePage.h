#pragma once

#include <QWidget>

class QFrame;
class QLabel;
class QPushButton;
class RecentList;

// The empty state shown when no project or file is open: quick actions and the recent projects.
class WelcomePage : public QWidget
{
    Q_OBJECT
public:
    explicit WelcomePage(QWidget *parent = nullptr);

    void setRecentProjects(const QStringList &paths); // most recent first
    // The "Set up QODE chat" card: shown while QODE has no Gemini or Claude key (MainWindow decides). `claudeCode`:
    // the claude CLI is installed, so its page is offered too.
    void setChatSetup(bool show, bool claudeCode);

signals:
    void newProjectRequested();
    void openProjectRequested();
    void newFileRequested();
    void openFileRequested();
    void openRecentRequested(const QString &path);
    void removeRecentRequested(const QString &path);
    void clearRecentRequested();
    void chatKeyRequested(bool claude); // add a Gemini (false) or Claude (true) key
    void claudeCodeRequested();
    void chatSetupDismissed();

private:
    void fitRecent();
    QFrame *m_setup;
    QPushButton *m_setupClaudeCode;
    QLabel *m_recentTitle;
    RecentList *m_recent;
};
