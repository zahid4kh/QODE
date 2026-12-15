#include "android/LogcatPanel.h"

#include "android/Retrace.h"

#include "dialogs/FileDialogs.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"
#include "spring/SpringLogView.h"
#include "window/ElidedLabel.h"

#include <QButtonGroup>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTime>
#include <QTimer>
#include <QTextBlock>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace {
const int kMaxEntries = 50000; // entries (a stack trace is one)
const int kMaxShown = 20000; // a filter change draws at most this many (the newest)
const QString kLevels = QStringLiteral("VDIWEA");

int levelIndex(QChar l)
{
    if (l == QLatin1Char('F'))
        return 5;
    const int i = kLevels.indexOf(l);
    return i < 0 ? 2 : i;
}

// "\tat com.example.app.MainActivity.onCreate(MainActivity.kt:19)"
const QRegularExpression &frameRe()
{
    static const QRegularExpression re(QStringLiteral(R"(^\s*at\s+([\w$.]+)\.[\w$<>-]+\(([\w$.-]+\.(?:kt|java)):(\d+)\))"));
    return re;
}
} // namespace

// --- LogcatView ------------------------------------------------------------------------------------------------------------

LogcatView::LogcatView(QWidget *parent)
    : QPlainTextEdit(parent), m_announce(new QTimer(this))
{
    setReadOnly(true);
    setUndoRedoEnabled(false);
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(WidgetWidth);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setMaximumBlockCount(kMaxEntries * 2); // blocks: an entry of several lines takes several
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    QFont f = SettingsManager::instance().editorFont();
    f.setPointSize(qMax(8, f.pointSize() - 1));
    setFont(f);
    // A crash's lines come in over a few batches: it is announced once they stop coming.
    m_announce->setSingleShot(true);
    m_announce->setInterval(400);
    connect(m_announce, &QTimer::timeout, this, &LogcatView::announce);
    updateColors();
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] {
        updateColors();
        rebuild();
    });
}

void LogcatView::updateColors()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    setStyleSheet(QStringLiteral("QPlainTextEdit { background: %1; color: %2; }").arg(t.panel.name(), t.editorFg.name()));
}

void LogcatView::setApp(const QString &appId)
{
    if (appId == m_app)
        return;
    m_app = appId;
    m_pids.clear();
    m_uid = -1;
    m_lastCrash = 0;
    for (Logcat::Entry &e : m_all) {
        e.aboutApp = false;
        notice(e);
    }
    rebuild();
}

void LogcatView::addAppPid(int pid)
{
    if (pid <= 0 || m_pids.contains(pid))
        return;
    m_pids.insert(pid);
    if (m_onlyApp)
        rebuild(); // its lines from before QODE knew the pid
}

void LogcatView::setAppUid(qint64 uid)
{
    if (uid == m_uid)
        return;
    m_uid = uid;
    if (m_onlyApp)
        rebuild();
}

void LogcatView::addProcesses(const QHash<int, QString> &processes)
{
    bool changed = false;
    for (auto it = processes.cbegin(); it != processes.cend(); ++it)
        if (m_processes.value(it.key()) != it.value()) {
            m_processes.insert(it.key(), it.value());
            changed = true;
        }
    if (changed && m_query.hasPackage())
        rebuild();
}

void LogcatView::notice(Logcat::Entry &e)
{
    if (e.tag != QLatin1String("ActivityManager") || m_app.isEmpty())
        return;
    auto ofApp = [this](const QString &process) { return process == m_app || process.startsWith(m_app + QLatin1Char(':')); };
    QString process;
    if (const int pid = Logcat::startedProcess(e, &process); pid > 0) {
        m_processes.insert(pid, process);
        if (ofApp(process))
            m_pids.insert(pid);
        return;
    }
    // "ANR in com.example.app (com.example.app/.MainActivity)\nPID: 1234\nReason: Input dispatching timed out …",
    // logged by system_server: shown with the app's lines.
    static const QRegularExpression anr(QStringLiteral(R"(^ANR in ([^\s(]+))"));
    const QRegularExpressionMatch m = anr.match(e.message);
    if (m.hasMatch() && ofApp(m.captured(1)))
        e.aboutApp = true;
}

bool LogcatView::isApp(const Logcat::Entry &e) const
{
    return e.aboutApp || m_pids.contains(e.pid) || Logcat::sameUid(e.uid, m_uid);
}

bool LogcatView::isCrash(const Logcat::Entry &e) const
{
    return e.level == QLatin1Char('E') && e.tag == QLatin1String("AndroidRuntime") && e.message.startsWith(QLatin1String("FATAL EXCEPTION"));
}

bool LogcatView::isAnr(const Logcat::Entry &e) const
{
    return e.aboutApp && e.message.startsWith(QLatin1String("ANR in "));
}

bool LogcatView::hasCrash() const
{
    return m_lastCrash > 0 && indexOf(m_lastCrash) >= 0;
}

int LogcatView::indexOf(qint64 seq) const
{
    const auto it = std::lower_bound(m_all.cbegin(), m_all.cend(), seq, [](const Logcat::Entry &e, qint64 s) { return e.seq < s; });
    return it != m_all.cend() && it->seq == seq ? int(it - m_all.cbegin()) : -1;
}

bool LogcatView::shows(const Logcat::Entry &e) const
{
    const bool onlyApp = m_onlyApp && !m_query.hasPackage(); // package: in the query decides itself
    if (e.level == QLatin1Char(' '))
        return !onlyApp && m_query.matches(e, {});
    const bool app = isApp(e);
    if (onlyApp && !app)
        return false;
    if (levelIndex(e.level) < m_minLevel)
        return false;
    if (m_query.isEmpty())
        return true;
    LogcatQuery::Context c;
    c.app = app;
    c.process = m_processes.value(e.pid);
    c.crash = isCrash(e);
    c.anr = isAnr(e);
    return m_query.matches(e, c);
}

QStringList LogcatView::recent(const QString &query, int max, qint64 afterSeq, QString *error) const
{
    const LogcatQuery q = LogcatQuery::parse(query.trimmed().isEmpty() ? QStringLiteral("level:I") : query);
    if (!q.error().isEmpty()) {
        if (error)
            *error = q.error();
        return {};
    }
    QStringList out;
    for (int i = int(m_all.size()) - 1; i >= 0 && out.size() < max; --i) {
        const Logcat::Entry &e = m_all.at(i);
        if (e.seq <= afterSeq)
            break;
        if (e.level == QLatin1Char(' '))
            continue;
        LogcatQuery::Context c;
        c.app = isApp(e);
        if (!q.hasPackage() && !c.app)
            continue;
        c.process = m_processes.value(e.pid);
        c.crash = isCrash(e);
        c.anr = isAnr(e);
        if (!q.matches(e, c))
            continue;
        // A stack trace keeps its first frames: the cause is at the top (and in "Caused by", kept too).
        QStringList lines = e.message.split(QLatin1Char('\n'));
        if (lines.size() > 25) {
            QStringList kept = lines.mid(0, 20);
            int dropped = 0;
            for (int n = 20; n < lines.size(); ++n)
                if (lines.at(n).trimmed().startsWith(QLatin1String("Caused by")))
                    kept << lines.at(n);
                else
                    ++dropped;
            kept << QStringLiteral("\t…%1 more lines").arg(dropped);
            lines = kept;
        }
        out.prepend(QStringLiteral("%1 %2 %3: %4").arg(e.time, QString(e.level), e.tag, lines.join(QLatin1Char('\n'))));
    }
    return out;
}

QStringList LogcatView::before(qint64 seq, int seconds, int max) const
{
    const int at = indexOf(seq);
    if (at < 0)
        return {};
    // "17:40:01.123" → ms of the day; a log that crosses midnight wraps.
    auto ms = [](const QString &time) {
        const QTime t = QTime::fromString(time.left(12), QStringLiteral("HH:mm:ss.zzz"));
        return t.isValid() ? t.msecsSinceStartOfDay() : -1;
    };
    const int end = ms(m_all.at(at).time);
    if (end < 0)
        return {};
    static const QString levels = QStringLiteral("IWEFA");
    QStringList out;
    for (int i = at - 1; i >= 0 && out.size() < max; --i) {
        const Logcat::Entry &e = m_all.at(i);
        const int t = ms(e.time);
        if (t < 0)
            continue;
        int age = end - t;
        if (age < 0)
            age += 24 * 3600 * 1000;
        if (age > seconds * 1000)
            break;
        if (!levels.contains(e.level) || !isApp(e))
            continue;
        QStringList lines = e.message.split(QLatin1Char('\n'));
        if (lines.size() > 6) {
            const int dropped = int(lines.size()) - 5;
            lines = lines.mid(0, 5);
            lines << QStringLiteral("\t…%1 more lines").arg(dropped);
        }
        out.prepend(QStringLiteral("%1 %2 %3: %4").arg(e.time, QString(e.level), e.tag, lines.join(QLatin1Char('\n'))));
    }
    return out;
}

QString LogcatView::crashSummary(const QString &message)
{
    // FATAL EXCEPTION: main / Process: com.example.app, PID: 1234 / java.lang.IllegalStateException: boom / \tat …
    for (const QString &line : message.split(QLatin1Char('\n'))) {
        const QString l = line.trimmed();
        if (l.isEmpty() || l.startsWith(QLatin1String("FATAL EXCEPTION")) || l.startsWith(QLatin1String("Process:")) || l.startsWith(QLatin1String("at ")))
            continue;
        return l;
    }
    return QString();
}

QString LogcatView::anrReason(const QString &message)
{
    // "Reason: Input dispatching timed out (be87807 com.example.app/….MainActivity is not responding. Waited 5000ms for
    // MotionEvent)." → "Input dispatching timed out" (the window id and the rest repeat what the log shows).
    for (const QString &line : message.split(QLatin1Char('\n'))) {
        const QString l = line.trimmed();
        if (l.startsWith(QLatin1String("Reason:"))) {
            const QString reason = l.mid(7).trimmed();
            const int paren = reason.indexOf(QLatin1String(" ("));
            return paren > 0 ? reason.left(paren) : reason;
        }
    }
    return QString();
}

void LogcatView::insertMessage(const QString &text, QTextCharFormat msg, QTextCursor &c)
{
    // Leading white space (a frame's tab) stays out of the link and is kept short: the panel is narrow.
    int lead = 0;
    while (lead < text.size() && text.at(lead).isSpace())
        ++lead;
    if (lead > 0) {
        QTextCharFormat plain;
        plain.setForeground(msg.foreground());
        c.insertText(QString(text.at(0) == QLatin1Char('\t') ? 2 : qMin(lead, 4), QLatin1Char(' ')), plain);
    }
    const QString line = text.mid(lead);
    // "at" stays with its frame when the line wraps (copying turns the non-breaking space back into a space).
    QString shown = line;
    if (shown.startsWith(QLatin1String("at ")))
        shown[2] = QChar(0x00A0);
    // A stack frame in project code: a link to the line.
    if (m_resolver) {
        const QRegularExpressionMatch m = frameRe().match(line);
        if (m.hasMatch()) {
            const QString cls = m.captured(1);
            const QString pkgPath = cls.left(qMax(0, cls.lastIndexOf(QLatin1Char('.')))).replace(QLatin1Char('.'), QLatin1Char('/'));
            const QString key = pkgPath + QLatin1Char('|') + m.captured(2);
            auto it = m_resolved.constFind(key);
            if (it == m_resolved.constEnd())
                it = m_resolved.insert(key, m_resolver(pkgPath, m.captured(2)));
            if (!it.value().isEmpty()) {
                const Theme t = Theme::byName(SettingsManager::instance().theme());
                msg.setForeground(t.accent);
                msg.setFontUnderline(true);
                msg.setAnchor(true);
                msg.setAnchorHref(it.value() + QLatin1Char('\n') + m.captured(3));
                msg.setToolTip(tr("Open %1:%2").arg(m.captured(2), m.captured(3)));
            }
        }
    }
    c.insertText(shown, msg);
}

namespace {
QColor levelColor(const Theme &t, QChar level)
{
    switch (level.unicode()) {
    case 'V': return t.textMuted;
    case 'D': return t.editorFg;
    case 'I': return t.success;
    case 'W': return t.warning;
    default: return t.danger; // E, F, A
    }
}
} // namespace

void LogcatView::render(const Logcat::Entry &e, QTextCursor &c)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    if (!c.atStart())
        c.insertBlock();
    QTextCharFormat muted;
    muted.setForeground(t.textMuted);
    if (e.level == QLatin1Char(' ')) {
        c.insertText(e.message, muted);
        return;
    }
    c.block().setUserState(int(e.seq % 0x7fffffff));
    const QColor color = levelColor(t, e.level);
    c.insertText(e.time.mid(0, 12) + QLatin1Char(' '), muted);
    if (!m_onlyApp || m_query.hasPackage())
        c.insertText(QString::number(e.pid).rightJustified(6) + QLatin1Char(' '), muted);
    QTextCharFormat level;
    level.setForeground(color);
    level.setFontWeight(QFont::Bold);
    c.insertText(QString(e.level) + QLatin1Char(' '), level);
    QTextCharFormat tag;
    tag.setForeground(t.type);
    if (const QString call = callOf(e); !call.isEmpty()) {
        QTextCharFormat link = tag;
        link.setAnchor(true);
        link.setAnchorHref(call);
        link.setUnderlineStyle(QTextCharFormat::DotLine);
        link.setUnderlineColor(t.type);
        link.setToolTip(tr("Open the Log call that printed this (%1:%2)")
                            .arg(call.section(QLatin1Char('\n'), 0, 0).section(QLatin1Char('/'), -1), call.section(QLatin1Char('\n'), 1)));
        c.insertText(e.tag, link);
        c.insertText(QStringLiteral(": "), tag);
    } else {
        c.insertText(e.tag + QStringLiteral(": "), tag);
    }
    QTextCharFormat msg;
    msg.setForeground(color);
    const bool crash = isCrash(e) && isApp(e);
    // A release build's crash in the source names (mapping.txt), with the keep rule that prevents the typical ones.
    const QStringList dec = crash ? decoded(e) : QStringList();
    const QStringList lines = (dec.isEmpty() ? e.message : dec.first()).split(QLatin1Char('\n'));
    QTextCharFormat first = msg;
    if (crash || isAnr(e))
        first.setFontWeight(QFont::Bold);
    insertMessage(lines.first(), first, c);
    if (crash) {
        QTextCharFormat fix;
        fix.setForeground(t.accent);
        fix.setFontUnderline(true);
        fix.setAnchor(true);
        fix.setAnchorHref(QStringLiteral("qode-fix:%1").arg(e.seq));
        fix.setToolTip(tr("Ask QODE to find and fix the cause of this crash"));
        c.insertText(QStringLiteral("  "), msg);
        c.insertText(tr("Fix with QODE"), fix);
        if (const auto ch = m_changes.constFind(e.seq); ch != m_changes.cend()) {
            QTextCharFormat changes = fix;
            changes.setAnchorHref(QStringLiteral("qode-changes:%1").arg(e.seq));
            changes.setToolTip(*ch);
            c.insertText(QStringLiteral("  "), msg);
            c.insertText(tr("Show changes"), changes);
        }
        if (!dec.isEmpty() && !Retrace::suggestedRule(dec.first()).isEmpty()) {
            QTextCharFormat keep = fix;
            keep.setAnchorHref(QStringLiteral("qode-keep:%1").arg(e.seq));
            keep.setToolTip(tr("Add the keep rule that stops R8 from renaming or removing what this crash looked for:\n%1")
                                .arg(Retrace::suggestedRule(dec.first())));
            c.insertText(QStringLiteral("  "), msg);
            c.insertText(tr("Add Keep Rule"), keep);
        }
        if (dec.size() > 1) {
            c.insertBlock();
            c.insertText(QStringLiteral("    ") + dec.at(1), muted);
        }
    }
    for (int i = 1; i < lines.size(); ++i)
        renderLine(e, lines.at(i), c);
}

void LogcatView::renderLine(const Logcat::Entry &e, const QString &line, QTextCursor &c)
{
    // The further lines of a message under its first one, slightly indented (a stack trace keeps the panel's width).
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    c.insertBlock();
    c.block().setUserState(int(e.seq % 0x7fffffff));
    c.insertText(QStringLiteral("  "), QTextCharFormat());
    QTextCharFormat msg;
    msg.setForeground(levelColor(t, e.level));
    insertMessage(line, msg, c);
}

void LogcatView::append(const QList<Logcat::Entry> &batch)
{
    QScrollBar *bar = verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum() - 4;
    QTextCursor c(document());
    c.movePosition(QTextCursor::End);
    bool editing = false;
    auto edit = [&] {
        if (!editing) {
            c.beginEditBlock();
            editing = true;
        }
    };
    for (const Logcat::Entry &in : batch) {
        if (!m_all.isEmpty() && Logcat::continues(m_all.last(), in)) {
            // One more line of the last message (a stack trace frame).
            Logcat::Entry &last = m_all.last();
            last.message += QLatin1Char('\n') + in.message;
            if (m_pending.contains(last.seq))
                m_announce->start();
            if (m_paused)
                continue;
            if (m_tailShown) {
                edit();
                renderLine(last, in.message, c);
            } else if (shows(last)) { // the new line made it match
                edit();
                render(last, c);
                m_tailShown = true;
            }
            continue;
        }
        m_all << in;
        Logcat::Entry &kept = m_all.last();
        kept.seq = ++m_seq;
        notice(kept);
        if (isApp(kept) && (isCrash(kept) || isAnr(kept))) {
            if (isCrash(kept))
                m_lastCrash = kept.seq;
            if (!kept.history) { // a crash from before the log started is shown, not announced
                m_pending << kept.seq;
                m_announce->start();
            }
        }
        m_tailShown = !m_paused && shows(kept);
        if (m_tailShown) {
            edit();
            render(kept, c);
        }
    }
    if (editing)
        c.endEditBlock();
    if (m_all.size() > kMaxEntries) {
        m_all.erase(m_all.begin(), m_all.begin() + (int(m_all.size()) - kMaxEntries + kMaxEntries / 10));
        rebuild();
        return;
    }
    if (editing && atEnd)
        bar->setValue(bar->maximum());
}

void LogcatView::announce()
{
    for (qint64 seq : std::exchange(m_pending, {})) {
        const int i = indexOf(seq);
        if (i < 0)
            continue;
        const Logcat::Entry &e = m_all.at(i);
        if (isCrash(e))
            emit crashed(crashSummary(e.message), e.seq);
        else
            emit anrNoticed(anrReason(e.message));
    }
}

QString LogcatView::callOf(const Logcat::Entry &e) const
{
    if (!m_callFinder || e.level == QLatin1Char(' ') || !isApp(e) || isCrash(e))
        return QString();
    return m_callFinder(e.tag, e.message);
}

const Logcat::Entry *LogcatView::entryAt(const QPoint &pos) const
{
    const QTextBlock block = cursorForPosition(pos).block();
    if (!block.isValid() || block.userState() <= 0)
        return nullptr;
    // userState holds the entry's seq (modulo 2^31 - 1: the newest entry with that remainder).
    const qint64 state = block.userState();
    for (int i = int(m_all.size()) - 1; i >= 0; --i)
        if (m_all.at(i).seq % 0x7fffffff == state)
            return &m_all.at(i);
    return nullptr;
}

void LogcatView::openLocation(const QString &href)
{
    emit locationRequested(href.section(QLatin1Char('\n'), 0, 0), href.section(QLatin1Char('\n'), 1).toInt());
}

void LogcatView::refreshLinks()
{
    if (!m_paused)
        rebuild();
}

void LogcatView::requestFix(qint64 seq)
{
    const int i = indexOf(seq);
    if (i < 0)
        return;
    const QStringList dec = decoded(m_all.at(i));
    emit fixRequested(dec.isEmpty() ? m_all.at(i).message : dec.first(), seq);
}

void LogcatView::setChanges(qint64 seq, const QString &toolTip)
{
    m_changes.insert(seq, toolTip);
    refreshLinks();
}

void LogcatView::setRetracer(const Retracer &r)
{
    m_retracer = r;
    m_decoded.clear();
    if (!m_all.isEmpty())
        rebuild();
}

QStringList LogcatView::decoded(const Logcat::Entry &e) const
{
    if (!m_retracer)
        return {};
    auto it = m_decoded.constFind(e.seq);
    if (it == m_decoded.constEnd() || it->first != e.message.size())
        it = m_decoded.insert(e.seq, qMakePair(int(e.message.size()), m_retracer(e.message)));
    return it->second;
}

void LogcatView::rebuild()
{
    clear();
    m_tailShown = false;
    if (m_paused)
        return;
    QList<int> idx;
    for (int i = int(m_all.size()) - 1; i >= 0 && idx.size() < kMaxShown; --i)
        if (shows(m_all.at(i)))
            idx.prepend(i);
    QTextCursor c(document());
    c.beginEditBlock();
    for (int i : std::as_const(idx))
        render(m_all.at(i), c);
    c.endEditBlock();
    m_tailShown = !idx.isEmpty() && idx.last() == int(m_all.size()) - 1;
    jumpToEnd();
}

void LogcatView::setOnlyApp(bool on)
{
    m_onlyApp = on;
    rebuild();
}

void LogcatView::setMinLevel(int level)
{
    m_minLevel = level;
    rebuild();
}

QString LogcatView::setQuery(const QString &text)
{
    m_query = LogcatQuery::parse(text);
    if (m_query.hasPackage())
        emit processesWanted();
    rebuild();
    return m_query.error();
}

void LogcatView::setPaused(bool paused)
{
    m_paused = paused;
    rebuild();
}

void LogcatView::clearLog()
{
    m_all.clear();
    m_changes.clear();
    m_pending.clear();
    m_lastCrash = 0;
    m_resolved.clear();
    m_tailShown = false;
    clear();
}

void LogcatView::jumpToEnd()
{
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void LogcatView::mouseMoveEvent(QMouseEvent *event)
{
    QPlainTextEdit::mouseMoveEvent(event);
    viewport()->setCursor(anchorAt(event->pos()).isEmpty() ? Qt::IBeamCursor : Qt::PointingHandCursor);
}

void LogcatView::mouseReleaseEvent(QMouseEvent *event)
{
    QPlainTextEdit::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton || textCursor().hasSelection())
        return;
    const QString href = anchorAt(event->pos());
    if (href.startsWith(QLatin1String("qode-fix:"))) {
        requestFix(href.mid(9).toLongLong());
    } else if (href.startsWith(QLatin1String("qode-changes:"))) {
        emit changesRequested(href.mid(13).toLongLong());
    } else if (href.startsWith(QLatin1String("qode-keep:"))) {
        const int i = indexOf(href.mid(10).toLongLong());
        const QStringList dec = i >= 0 ? decoded(m_all.at(i)) : QStringList();
        if (!dec.isEmpty())
            emit keepRuleRequested(Retrace::suggestedRule(dec.first()), crashSummary(dec.first()));
    }
    else if (!href.isEmpty())
        openLocation(href);
}

void LogcatView::mouseDoubleClickEvent(QMouseEvent *event)
{
    QPlainTextEdit::mouseDoubleClickEvent(event);
    if (event->button() != Qt::LeftButton || !anchorAt(event->pos()).isEmpty())
        return;
    if (const Logcat::Entry *e = entryAt(event->pos()))
        if (const QString call = callOf(*e); !call.isEmpty()) {
            QTextCursor c = textCursor();
            c.clearSelection();
            setTextCursor(c);
            openLocation(call);
        }
}

void LogcatView::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu *menu = createStandardContextMenu();
    menu->addSeparator();
    if (const Logcat::Entry *e = entryAt(event->pos()))
        if (const QString call = callOf(*e); !call.isEmpty())
            connect(menu->addAction(tr("Go to the Log Call (%1:%2)").arg(call.section(QLatin1Char('\n'), 0, 0).section(QLatin1Char('/'), -1),
                                                                          call.section(QLatin1Char('\n'), 1))),
                    &QAction::triggered, this, [this, call] { openLocation(call); });
    if (hasCrash()) {
        const qint64 seq = m_lastCrash;
        connect(menu->addAction(tr("Fix the Last Crash with QODE")), &QAction::triggered, this, [this, seq] { requestFix(seq); });
    }
    connect(menu->addAction(tr("Copy All Shown")), &QAction::triggered, this, [this] { QGuiApplication::clipboard()->setText(toPlainText()); });
    connect(menu->addAction(tr("Save Shown Lines…")), &QAction::triggered, this, [this] {
        const QString path = FileDialogs::getSaveFileName(this, tr("Save Log"), QStringLiteral("logcat.txt"));
        if (path.isEmpty())
            return;
        QSaveFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(toPlainText().toUtf8());
            f.commit();
        }
    });
    menu->exec(event->globalPos());
    delete menu;
}

// --- LogcatPanel -----------------------------------------------------------------------------------------------------------

LogcatPanel::LogcatPanel(QWidget *parent)
    : QWidget(parent), m_pages(new QStackedWidget(this)), m_view(new LogcatView(this)), m_run(new SpringLogView(this))
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto *head = new QWidget(this);
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(6, 4, 4, 2);
    hl->setSpacing(2);
    auto tab = [this, hl](const QString &text, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(true);
        b->setAutoRaise(true);
        hl->addWidget(b);
        return b;
    };
    m_logTab = tab(tr("Logcat"), tr("The device's log, filtered to the app"));
    m_runTab = tab(tr("Run"), tr("What the last Run or live reload printed: build, install, start"));
    auto *group = new QButtonGroup(this);
    group->addButton(m_logTab, 0);
    group->addButton(m_runTab, 1);
    m_status = new ElidedLabel(this);
    m_status->setContentsMargins(8, 0, 4, 0);
    hl->addWidget(m_status, 1);
    m_close = new QToolButton(this);
    m_close->setAutoRaise(true);
    m_close->setToolTip(tr("Close"));
    Icons::bind(m_close, QStringLiteral(":/new-icons/x.svg"));
    hl->addWidget(m_close);
    v->addWidget(head);

    m_logBar = new QWidget(this);
    auto *bl = new QHBoxLayout(m_logBar);
    bl->setContentsMargins(6, 0, 4, 4);
    bl->setSpacing(4);
    m_onlyApp = new QToolButton(this);
    m_onlyApp->setText(tr("This app"));
    m_onlyApp->setCheckable(true);
    m_onlyApp->setChecked(true);
    m_onlyApp->setToolTip(tr("Only the app's processes; off: everything the device logs"));
    m_level = new QComboBox(this);
    m_level->addItems({tr("Verbose"), tr("Debug"), tr("Info"), tr("Warn"), tr("Error"), tr("Assert")});
    m_level->setToolTip(tr("Lowest level shown"));
    m_level->setMinimumContentsLength(5);
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter: words, tag:, level:, is:crash…"));
    const QString syntax = tr("<p>Words must each occur in the message or the tag. Keys:</p>"
                            "<p><b>tag:</b>Foo &nbsp; <b>message:</b>text (<b>msg:</b>) &nbsp; <b>level:</b>W (and above)<br>"
                            "<b>package:</b>mine &nbsp; <b>package:</b>com.example (overrides This app)<br>"
                            "<b>pid:</b>1234 &nbsp; <b>tid:</b>1250 &nbsp; <b>is:</b>crash &nbsp; <b>is:</b>anr &nbsp; <b>is:</b>stacktrace</p>"
                            "<p><b>key=:</b> exact, <b>key~:</b> regular expression, <b>-key:</b> excludes. "
                            "The same key twice: either; different keys: both. Quotes keep spaces: tag:\"My Tag\"</p>");
    m_filter->setToolTip(syntax);
    m_filter->setClearButtonEnabled(true);
    m_filter->setMinimumWidth(60);
    auto icon = [this](const QString &res, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setToolTip(tip);
        Icons::bind(b, res);
        return b;
    };
    m_pause = icon(QStringLiteral(":/new-icons/pause.svg"), tr("Pause: keep collecting without showing"));
    m_pause->setCheckable(true);
    m_end = icon(QStringLiteral(":/new-icons/arrow-down.svg"), tr("Scroll to the newest line and follow"));
    m_clear = icon(QStringLiteral(":/new-icons/trash-2.svg"), tr("Clear the log (on the device too)"));
    bl->addWidget(m_onlyApp);
    bl->addWidget(m_level);
    bl->addWidget(m_filter, 1);
    bl->addWidget(m_pause);
    bl->addWidget(m_end);
    bl->addWidget(m_clear);
    v->addWidget(m_logBar);

    m_pages->addWidget(m_view);
    m_pages->addWidget(m_run);
    v->addWidget(m_pages, 1);

    m_notice = new QLabel(m_view->viewport());
    m_notice->setAlignment(Qt::AlignCenter);
    m_notice->setWordWrap(true);
    m_notice->setTextFormat(Qt::RichText);
    m_notice->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    m_notice->hide();
    m_view->viewport()->installEventFilter(this);
    connect(m_notice, &QLabel::linkActivated, this, &LogcatPanel::noticeLinkActivated);
    connect(m_view, &QPlainTextEdit::textChanged, this, &LogcatPanel::updateNotice);

    connect(group, &QButtonGroup::idClicked, this, &LogcatPanel::selectPage);
    connect(m_close, &QToolButton::clicked, this, &LogcatPanel::closeRequested);
    connect(m_onlyApp, &QToolButton::toggled, m_view, &LogcatView::setOnlyApp);
    connect(m_level, &QComboBox::currentIndexChanged, m_view, &LogcatView::setMinLevel);
    connect(m_filter, &QLineEdit::textChanged, this, [this, syntax](const QString &text) {
        const QString error = m_view->setQuery(text);
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        m_filter->setStyleSheet(error.isEmpty() ? QString() : QStringLiteral("QLineEdit { color: %1; }").arg(t.danger.name()));
        m_filter->setToolTip(error.isEmpty() ? syntax : QStringLiteral("<p><b>%1</b></p>").arg(tr("Not a regular expression: %1").arg(error.toHtmlEscaped())) + syntax);
    });
    connect(m_pause, &QToolButton::toggled, m_view, &LogcatView::setPaused);
    connect(m_end, &QToolButton::clicked, m_view, &LogcatView::jumpToEnd);
    connect(m_clear, &QToolButton::clicked, this, [this] {
        m_view->clearLog();
        emit clearDeviceRequested();
    });
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, &LogcatPanel::updateColors);
    updateColors();
    selectPage(0);
}

void LogcatPanel::updateColors()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
    m_notice->setStyleSheet(QStringLiteral("QLabel { color: %1; padding: 24px; }").arg(t.textMuted.name()));
    setNotice(m_notice->property("html").toString()); // links take the theme's accent
}

void LogcatPanel::setNotice(const QString &html)
{
    m_notice->setProperty("html", html);
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QString text = html;
    text.replace(QLatin1String("<a href="), QStringLiteral("<a style=\"color: %1;\" href=").arg(t.accent.name()));
    m_notice->setText(text);
    updateNotice();
}

void LogcatPanel::updateNotice()
{
    const bool show = !m_notice->property("html").toString().isEmpty() && m_view->document()->isEmpty();
    if (show)
        m_notice->setGeometry(m_view->viewport()->rect());
    m_notice->setVisible(show);
}

bool LogcatPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view->viewport() && event->type() == QEvent::Resize && m_notice->isVisible())
        m_notice->setGeometry(m_view->viewport()->rect());
    return QWidget::eventFilter(watched, event);
}

void LogcatPanel::selectPage(int page)
{
    m_pages->setCurrentIndex(page);
    m_logTab->setChecked(page == 0);
    m_runTab->setChecked(page == 1);
    m_logBar->setVisible(page == 0);
}

void LogcatPanel::showLogcat()
{
    selectPage(0);
}

void LogcatPanel::showRun()
{
    selectPage(1);
}

bool LogcatPanel::showsRun() const
{
    return m_pages->currentIndex() == 1;
}

void LogcatPanel::setStatus(const QString &text, const QString &tip)
{
    m_status->setFullText(text);
    m_status->setToolTip(tip);
}
