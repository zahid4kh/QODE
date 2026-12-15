#pragma once

#include "android/Logcat.h"
#include "android/LogcatQuery.h"

#include <QPlainTextEdit>
#include <QHash>
#include <QSet>
#include <QTextCharFormat>
#include <QWidget>

#include <functional>

class ElidedLabel;
class QComboBox;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QTextCursor;
class QTimer;
class QToolButton;
class SpringLogView;

// The log of the device, filtered: by default only the app's processes (known by the uid each line carries on Android 7
// and newer, and by their pids: from ActivityManager's "Start proc <pid>:<appId>" lines and from what MainWindow finds
// with pidof), a minimum level and a query (LogcatQuery: words, tag:, message:, level:, package:, is:crash …). The
// lines of one message (a stack trace) are one entry. Lines are coloured by level; a crash of the app (AndroidRuntime's
// FATAL EXCEPTION) is bold with a "Fix with QODE" link, its stack frames in project code link to the source line, the
// tag of an app line links to the project's Log call that printed it (also a double-click on the line), and
// the app's ANR (ActivityManager's "ANR in <appId>") is shown with the app's lines. Keeps the last 50 000 entries;
// paused, it keeps collecting without showing.
class LogcatView : public QPlainTextEdit
{
    Q_OBJECT
public:
    using Resolver = std::function<QString(const QString &pkgPath, const QString &fileName)>;
    // The Log call that printed a line of the app: "path\nline", "" when not known.
    using CallFinder = std::function<QString(const QString &tag, const QString &message)>;
    // A crash of a release build in the source names (Retrace): {decoded trace, a note naming the mapping file}; empty
    // when the trace needs no decoding.
    using Retracer = std::function<QStringList(const QString &message)>;

    explicit LogcatView(QWidget *parent = nullptr);

    void setResolver(const Resolver &r) { m_resolver = r; }
    void setCallFinder(const CallFinder &f) { m_callFinder = f; }
    void setRetracer(const Retracer &r); // also when the mapping changed: crashes are decoded again
    void refreshLinks(); // the project's Log calls changed
    void setApp(const QString &appId);    // forgets the pids and the uid of another app
    void addAppPid(int pid);
    void setAppUid(qint64 uid);           // -1: not known (an older device, the app not installed)
    void addProcesses(const QHash<int, QString> &processes); // pid → name from `ps` (package: in the query)
    void append(const QList<Logcat::Entry> &batch);
    void setOnlyApp(bool on);
    void setMinLevel(int level);          // index in "VDIWEA"
    QString setQuery(const QString &text); // the query's error ("" when fine)
    void setPaused(bool paused);
    void clearLog();
    void jumpToEnd();
    QString shownText() const { return toPlainText(); }
    bool hasCrash() const;                // the app's last crash is still in the log
    // For the chat's logcat tool: the newest `max` entries `query` keeps, oldest first, as "HH:mm:ss.zzz L tag: message"
    // (long messages cut). Only the app's lines unless the query names a package; an empty query keeps level I and up.
    // `afterSeq`: only entries logged after that one (lastSeq() at some moment).
    QStringList recent(const QString &query, int max, qint64 afterSeq, QString *error) const;
    qint64 lastSeq() const { return m_seq; }
    // For Fix with QODE on a crash: the app's entries (level I and up) logged in the `seconds` before entry `seq`,
    // oldest first, as recent() writes them; at most `max`, a long message cut to its first lines.
    QStringList before(qint64 seq, int seconds, int max) const;
    bool crashedAfter(qint64 seq) const { return m_lastCrash > seq; }
    // A crash after a change: "Show changes" next to its Fix with QODE (tooltip `toolTip`), sends changesRequested.
    void setChanges(qint64 seq, const QString &toolTip);
    void requestFix(qint64 seq); // as the crash's Fix with QODE link

    // "java.lang.IllegalStateException: boom" out of a FATAL EXCEPTION message; "" when there is none.
    static QString crashSummary(const QString &message);
    // "Input dispatching timed out (…)" out of an "ANR in …" message (its Reason line); "" when there is none.
    static QString anrReason(const QString &message);

signals:
    void locationRequested(const QString &path, int line);
    void crashed(const QString &summary, qint64 seq); // a FATAL EXCEPTION of the app, once its stack trace is in
    void anrNoticed(const QString &reason); // the app does not respond
    void fixRequested(const QString &trace, qint64 seq); // "Fix with QODE" on a crash (entry `seq`)
    void keepRuleRequested(const QString &rule, const QString &summary); // "Add Keep Rule" on a decoded release crash
    void changesRequested(qint64 seq); // "Show changes" on a crash
    void processesWanted();                  // the query names a package: the device's process list helps

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    bool isApp(const Logcat::Entry &e) const;
    bool isCrash(const Logcat::Entry &e) const;
    bool isAnr(const Logcat::Entry &e) const;
    bool shows(const Logcat::Entry &e) const;
    void render(const Logcat::Entry &e, QTextCursor &c);
    void renderLine(const Logcat::Entry &e, const QString &line, QTextCursor &c); // a further line of a message
    void insertMessage(const QString &line, QTextCharFormat format, QTextCursor &c);
    void rebuild();
    void updateColors();
    void notice(Logcat::Entry &e); // the app's new pids, process names, its ANR
    void announce();               // crashes and ANRs whose lines are all in
    int indexOf(qint64 seq) const;
    QStringList decoded(const Logcat::Entry &e) const; // the Retracer's answer, cached per entry
    QString callOf(const Logcat::Entry &e) const; // "path\nline" of the Log call that printed it
    const Logcat::Entry *entryAt(const QPoint &pos) const;
    void openLocation(const QString &href);

    QList<Logcat::Entry> m_all;
    QHash<qint64, QString> m_changes; // crash seq -> the Show changes link's tooltip
    QSet<int> m_pids;
    QHash<int, QString> m_processes; // pid → process name, from "Start proc" lines
    QString m_app;
    LogcatQuery m_query;
    qint64 m_uid = -1, m_seq = 0, m_lastCrash = 0;
    QList<qint64> m_pending; // crash / ANR entries to announce once their lines stopped coming
    QTimer *m_announce;
    int m_minLevel = 0;
    bool m_onlyApp = true, m_paused = false, m_tailShown = false;
    Resolver m_resolver;
    CallFinder m_callFinder;
    Retracer m_retracer;
    // seq → {message length it was decoded from, the Retracer's answer}: a crash's lines arrive after its first one.
    mutable QHash<qint64, QPair<int, QStringList>> m_decoded;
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
    // Why there is no log (no SDK, no adb, no device), shown in the middle of the empty log; "" hides it. Rich text:
    // its links' targets are given to noticeLinkActivated ("sdk", "devices").
    void setNotice(const QString &html);

signals:
    void closeRequested();
    void noticeLinkActivated(const QString &target);
    void clearDeviceRequested(); // `adb logcat -c` along with the view

private:
    void selectPage(int page);
    void updateColors();
    void updateNotice();
    bool eventFilter(QObject *watched, QEvent *event) override;

    QStackedWidget *m_pages;
    LogcatView *m_view;
    SpringLogView *m_run;
    QToolButton *m_logTab, *m_runTab, *m_close, *m_onlyApp, *m_pause, *m_clear, *m_end;
    QComboBox *m_level;
    QLineEdit *m_filter;
    ElidedLabel *m_status;
    QLabel *m_notice;
    QWidget *m_logBar;
};
