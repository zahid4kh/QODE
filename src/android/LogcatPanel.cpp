#include "android/LogcatPanel.h"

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
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
const int kMaxEntries = 50000;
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
    : QPlainTextEdit(parent)
{
    setReadOnly(true);
    setUndoRedoEnabled(false);
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(WidgetWidth);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setMaximumBlockCount(kMaxEntries);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    QFont f = SettingsManager::instance().editorFont();
    f.setPointSize(qMax(8, f.pointSize() - 1));
    setFont(f);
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
    for (const Logcat::Entry &e : std::as_const(m_all))
        notice(e);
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

bool LogcatView::notice(const Logcat::Entry &e)
{
    QString process;
    if (const int pid = Logcat::startedProcess(e, &process);
        pid > 0 && !m_app.isEmpty() && (process == m_app || process.startsWith(m_app + QLatin1Char(':'))))
        m_pids.insert(pid);
    return m_pids.contains(e.pid);
}

bool LogcatView::shows(const Logcat::Entry &e) const
{
    if (m_onlyApp && (e.level == QLatin1Char(' ') || !m_pids.contains(e.pid)))
        return false;
    if (e.level != QLatin1Char(' ') && levelIndex(e.level) < m_minLevel)
        return false;
    if (!m_filter.isEmpty() && !e.message.contains(m_filter, Qt::CaseInsensitive) && !e.tag.contains(m_filter, Qt::CaseInsensitive))
        return false;
    return true;
}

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
    QColor color;
    switch (e.level.unicode()) {
    case 'V': color = t.textMuted; break;
    case 'D': color = t.editorFg; break;
    case 'I': color = t.success; break;
    case 'W': color = t.warning; break;
    default: color = t.danger; break; // E, F, A
    }
    const bool crash = e.tag == QLatin1String("AndroidRuntime") && e.level == QLatin1Char('E');
    c.insertText(e.time.mid(0, 12) + QLatin1Char(' '), muted);
    if (!m_onlyApp)
        c.insertText(QString::number(e.pid).rightJustified(6) + QLatin1Char(' '), muted);
    QTextCharFormat level;
    level.setForeground(color);
    level.setFontWeight(QFont::Bold);
    c.insertText(QString(e.level) + QLatin1Char(' '), level);
    QTextCharFormat tag;
    tag.setForeground(t.type);
    c.insertText(e.tag + QStringLiteral(": "), tag);
    QTextCharFormat msg;
    msg.setForeground(color);
    if (crash && e.message.startsWith(QLatin1String("FATAL EXCEPTION")))
        msg.setFontWeight(QFont::Bold);
    // A stack frame in project code: a link to the line.
    if (m_resolver) {
        const QRegularExpressionMatch m = frameRe().match(e.message);
        if (m.hasMatch()) {
            const QString cls = m.captured(1);
            const QString pkgPath = cls.left(qMax(0, cls.lastIndexOf(QLatin1Char('.')))).replace(QLatin1Char('.'), QLatin1Char('/'));
            const QString key = pkgPath + QLatin1Char('|') + m.captured(2);
            auto it = m_resolved.constFind(key);
            if (it == m_resolved.constEnd())
                it = m_resolved.insert(key, m_resolver(pkgPath, m.captured(2)));
            if (!it.value().isEmpty()) {
                msg.setForeground(t.accent);
                msg.setFontUnderline(true);
                msg.setAnchor(true);
                msg.setAnchorHref(it.value() + QLatin1Char('\n') + m.captured(3));
                msg.setToolTip(tr("Open %1:%2").arg(m.captured(2), m.captured(3)));
            }
        }
    }
    c.insertText(e.message, msg);
}

void LogcatView::append(const QList<Logcat::Entry> &batch)
{
    QList<int> shown; // indices: appending may move the list's storage
    for (const Logcat::Entry &e : batch) {
        m_all << e;
        const Logcat::Entry &kept = m_all.last();
        const bool app = notice(kept);
        if (app && kept.tag == QLatin1String("AndroidRuntime") && kept.message.startsWith(QLatin1String("FATAL EXCEPTION")))
            emit crashed(kept.message);
        if (!m_paused && shows(kept))
            shown << int(m_all.size()) - 1;
    }
    if (m_all.size() > kMaxEntries) {
        m_all.erase(m_all.begin(), m_all.begin() + (int(m_all.size()) - kMaxEntries + kMaxEntries / 10));
        rebuild();
        return;
    }
    if (shown.isEmpty())
        return;
    QScrollBar *bar = verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum() - 4;
    QTextCursor c(document());
    c.movePosition(QTextCursor::End);
    c.beginEditBlock();
    for (int i : std::as_const(shown))
        render(m_all.at(i), c);
    c.endEditBlock();
    if (atEnd)
        bar->setValue(bar->maximum());
}

void LogcatView::rebuild()
{
    clear();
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

void LogcatView::setTextFilter(const QString &text)
{
    m_filter = text.trimmed();
    rebuild();
}

void LogcatView::setPaused(bool paused)
{
    m_paused = paused;
    rebuild();
}

void LogcatView::clearLog()
{
    m_all.clear();
    m_resolved.clear();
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
    if (!href.isEmpty())
        emit locationRequested(href.section(QLatin1Char('\n'), 0, 0), href.section(QLatin1Char('\n'), 1).toInt());
}

void LogcatView::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu *menu = createStandardContextMenu();
    menu->addSeparator();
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
    m_filter->setPlaceholderText(tr("Filter"));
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

    connect(group, &QButtonGroup::idClicked, this, &LogcatPanel::selectPage);
    connect(m_close, &QToolButton::clicked, this, &LogcatPanel::closeRequested);
    connect(m_onlyApp, &QToolButton::toggled, m_view, &LogcatView::setOnlyApp);
    connect(m_level, &QComboBox::currentIndexChanged, m_view, &LogcatView::setMinLevel);
    connect(m_filter, &QLineEdit::textChanged, m_view, &LogcatView::setTextFilter);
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
