#pragma once

#include "app/MachineTools.h"
#include "settings/Theme.h"

#include <QDateTime>
#include <QList>
#include <QWidget>

class QFrame;
class QGridLayout;
class QLabel;
class QProcess;
class QScrollArea;
class QPushButton;
class QWidget;

namespace welcome {
class ResumeCard;
class ActionCard;
class RecentCard;
class ToolStrip;
class KeyHints;
class TextLink;
} // namespace welcome

// The empty state shown when no project or file is open (dev-docs/editor.md, "Welcome page"): the last project with
// its branch, uncommitted changes and open file (Resume), the four start actions with their shortcuts, the other
// recent projects with a badge for their kind, and "Your machine", the tools MachineTools found. Cards and chips are
// painted here in colours derived from the theme (Theme::raised / blend), so every theme, user themes included, gets
// them without new fields.
class WelcomePage : public QWidget
{
    Q_OBJECT
public:
    explicit WelcomePage(QWidget *parent = nullptr);
    ~WelcomePage() override;

    void setRecentProjects(const QStringList &paths); // most recent first
    // The "Set up QODE chat" card: shown while QODE has no Gemini or Claude key (MainWindow decides). `claudeCode`:
    // the claude CLI is installed, so its page is offered too.
    void setChatSetup(bool show, bool claudeCode);
    void setMachineTools(const QList<MachineTool> &tools);

    const Theme &theme() const { return m_theme; }

    // What a recent project is, for its badge: "Android", "Kotlin", "Java", "Maven", "Python", "Web", "Expo", "Rust",
    // "Go", "Qt / C++", "C++"; "" when nothing tells. Reads a few small build files only.
    static QString projectKind(const QString &root);
    // "just now", "5 min ago", "3 h ago", "yesterday", "4 days ago", "last week", "3 weeks ago", else "Mar 2026".
    static QString timeAgo(const QDateTime &when, const QDateTime &now);
    // The checked-out branch read from .git/HEAD (a worktree's or submodule's `.git` file followed); a detached HEAD
    // gives the commit's first 7 characters; "" without git.
    static QString gitBranch(const QString &root);
    // `git status --porcelain` output → how many files changed (untracked included).
    static int changedFiles(const QString &porcelain);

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
    void toolSetupRequested(const QString &id); // a MachineTool id: its dialog, or where to get it
    void shown(); // the page became visible: MainWindow refreshes "Your machine"

protected:
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void relayout(bool force = false);
    void showMenu(const QString &path, const QPoint &globalPos);
    void countChanges(const QString &root);

    Theme m_theme;
    QScrollArea *m_scroll;
    QWidget *m_column;
    QFrame *m_setup;
    QPushButton *m_setupClaudeCode;
    welcome::ResumeCard *m_resume;
    QList<welcome::ActionCard *> m_actions;
    QGridLayout *m_actionGrid;
    QWidget *m_recentHeader;
    QList<welcome::RecentCard *> m_recent;
    QGridLayout *m_recentGrid;
    QWidget *m_toolsHeader;
    QLabel *m_toolsNote;
    welcome::ToolStrip *m_tools;
    welcome::KeyHints *m_hints;
    QProcess *m_git = nullptr;
    int m_actionCols = 0, m_recentCols = 0, m_spacing = 0;
};
