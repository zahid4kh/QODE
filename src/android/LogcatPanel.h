#pragma once

#include "android/Logcat.h"

#include <QPlainTextEdit>
#include <QSet>
#include <QWidget>

#include <functional>

class ElidedLabel;
class QComboBox;
class QLineEdit;
class QStackedWidget;
class QToolButton;
class SpringLogView;

// The log of the device, filtered: by default only the app's processes (their pids: from ActivityManager's
// "Start proc <pid>:<appId>" lines and from what MainWindow finds with pidof), a minimum level and a text. Lines are
// coloured by level; a crash (AndroidRuntime's FATAL EXCEPTION) is bold, and its stack frames in project code are
// links to the source line. Keeps the last 50 000 lines; paused, it keeps collecting without showing.
class LogcatView : public QPlainTextEdit
{
    Q_OBJECT
public:
    using Resolver = std::function<QString(const QString &pkgPath, const QString &fileName)>;

    explicit LogcatView(QWidget *parent = nullptr);

    void setResolver(const Resolver &r) { m_resolver = r; }
    void setApp(const QString &appId);    // forgets the pids of another app
    void addAppPid(int pid);
    void append(const QList<Logcat::Entry> &batch);
    void setOnlyApp(bool on);
    void setMinLevel(int level);          // index in "VDIWEA"
    void setTextFilter(const QString &text);
    void setPaused(bool paused);
    void clearLog();
    void jumpToEnd();
    QString shownText() const { return toPlainText(); }

signals:
    void locationRequested(const QString &path, int line);
    void crashed(const QString &summary); // a FATAL EXCEPTION of the app

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    bool shows(const Logcat::Entry &e) const;
    void render(const Logcat::Entry &e, class QTextCursor &c);
    void rebuild();
    void updateColors();
    bool notice(const Logcat::Entry &e); // the app's new pids; true when it is a pid of the app

    QList<Logcat::Entry> m_all;
    QSet<int> m_pids;
    QString m_app, m_filter;
    int m_minLevel = 0;
    bool m_onlyApp = true, m_paused = false;
    Resolver m_resolver;
    QHash<QString, QString> m_resolved;
};

// The right-hand island's Logcat panel (View > Logcat, Ctrl+Alt+L, the Android bar's log button): the device log
// (LogcatView with its filters) and a Run page with what the last Run / live reload printed (Gradle, adb install,
// am start; compiler errors are links).
class LogcatPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LogcatPanel(QWidget *parent = nullptr);

    LogcatView *logcat() const { return m_view; }
    SpringLogView *runLog() const { return m_run; }
    void showLogcat();
    void showRun();
    bool showsRun() const;
    void setStatus(const QString &text, const QString &tip = QString());

signals:
    void closeRequested();
    void clearDeviceRequested(); // `adb logcat -c` along with the view

private:
    void selectPage(int page);
    void updateColors();

    QStackedWidget *m_pages;
    LogcatView *m_view;
    SpringLogView *m_run;
    QToolButton *m_logTab, *m_runTab, *m_close, *m_onlyApp, *m_pause, *m_clear, *m_end;
    QComboBox *m_level;
    QLineEdit *m_filter;
    ElidedLabel *m_status;
    QWidget *m_logBar;
};
