#include "WelcomePage.h"

#include "filesystem/FileManager.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace {
constexpr int kRowHeight = 46;
constexpr int kMaxRows = 6;
enum Role { RolePath = Qt::UserRole + 1, RoleName, RoleShort };

QString shortPath(const QString &path)
{
    return FileManager::displayPath(path); // ~/x; Windows: C:\x, ~\x
}

class RecentDelegate : public QStyledItemDelegate
{
public:
    explicit RecentDelegate(QObject *parent)
        : QStyledItemDelegate(parent)
    {
        refresh();
        connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] { refresh(); });
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(0, SettingsManager::instance().scaled(kRowHeight)); }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QRect r = option.rect;
        const bool hover = option.state & QStyle::State_MouseOver;
        auto z = [](int v) { return SettingsManager::instance().scaled(v); };
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(m_theme.currentLine);
            p->drawRoundedRect(r.adjusted(2, 2, -2, -2), 6, 6);
        }
        p->drawPixmap(r.left() + z(14), r.center().y() - z(9), Icons::pixmap(QStringLiteral(":/new-icons/folder.svg"), m_theme.accent, z(18)));
        const int left = r.left() + z(44);
        int right = r.right() - z(14);
        if (hover) {
            right -= z(22);
            p->drawPixmap(r.right() - z(30), r.center().y() - z(7), Icons::pixmap(QStringLiteral(":/new-icons/x.svg"), m_theme.textMuted, z(14)));
        }
        QFont nf = option.font;
        nf.setWeight(QFont::DemiBold);
        p->setFont(nf);
        p->setPen(m_theme.editorFg);
        const QFontMetrics nfm(nf);
        p->drawText(QRect(left, r.top() + z(5), right - left, z(18)), Qt::AlignVCenter | Qt::AlignLeft,
                    nfm.elidedText(index.data(RoleName).toString(), Qt::ElideRight, right - left));
        QFont pf = option.font;
        pf.setPointSizeF(qMax(7.5, pf.pointSizeF() - 1));
        p->setFont(pf);
        p->setPen(m_theme.textMuted);
        const QFontMetrics pfm(pf);
        p->drawText(QRect(left, r.top() + z(23), right - left, z(16)), Qt::AlignVCenter | Qt::AlignLeft,
                    pfm.elidedText(index.data(RoleShort).toString(), Qt::ElideMiddle, right - left));
        p->restore();
    }

private:
    void refresh() { m_theme = Theme::byName(SettingsManager::instance().theme()); }
    Theme m_theme;
};
} // namespace

// A plain list whose rows open a project on click and have a hover "remove" button on the right.
class RecentList : public QListWidget
{
public:
    explicit RecentList(WelcomePage *page)
        : QListWidget(page)
        , m_page(page)
    {
        setFrameShape(QFrame::NoFrame);
        setItemDelegate(new RecentDelegate(this));
        setMouseTracking(true);
        setSelectionMode(QAbstractItemView::NoSelection);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        viewport()->setAutoFillBackground(false);
        setStyleSheet(QStringLiteral("QListWidget { background: transparent; }"));
        setFixedWidth(460);
        setContextMenuPolicy(Qt::CustomContextMenu);
        connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
            QListWidgetItem *it = itemAt(pos);
            QMenu menu(this);
            if (it) {
                const QString path = it->data(RolePath).toString();
                menu.addAction(tr("Open"), this, [this, path] { emit m_page->openRecentRequested(path); });
                menu.addAction(tr("Remove from Recent"), this, [this, path] { emit m_page->removeRecentRequested(path); });
                menu.addSeparator();
            }
            menu.addAction(tr("Clear Recent Projects"), this, [this] { emit m_page->clearRecentRequested(); });
            menu.exec(viewport()->mapToGlobal(pos));
        });
    }

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QListWidgetItem *it = itemAt(event->position().toPoint());
        if (event->button() == Qt::LeftButton && it) {
            const QString path = it->data(RolePath).toString();
            if (event->position().toPoint().x() > viewport()->width() - 36)
                emit m_page->removeRecentRequested(path);
            else
                emit m_page->openRecentRequested(path);
            return;
        }
        QListWidget::mouseReleaseEvent(event);
    }

private:
    WelcomePage *m_page;
};

WelcomePage::WelcomePage(QWidget *parent)
    : QWidget(parent)
{
    // The content keeps its natural size; when the page gets shorter than that (terminal dragged tall)
    // it scrolls instead of squeezing the buttons and overlapping the text.
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
    scroll->viewport()->setAutoFillBackground(false);
    outer->addWidget(scroll);
    auto *content = new QWidget;
    content->setAutoFillBackground(false);
    scroll->setWidget(content);
    auto *wl = new QVBoxLayout(content);
    wl->setContentsMargins(12, 12, 12, 12);
    wl->setAlignment(Qt::AlignCenter);
    wl->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("QODE"), content);
    title->setObjectName(QStringLiteral("emptyTitle"));
    title->setAlignment(Qt::AlignCenter);
    wl->addWidget(title);
    auto *heading = new QLabel(tr("No project or file is open.\nCreate or select one to get started."), content);
    heading->setAlignment(Qt::AlignCenter);
    heading->setObjectName(QStringLiteral("emptyText"));
    wl->addWidget(heading);
    auto addButton = [&](const QString &text, void (WelcomePage::*sig)()) {
        auto *b = new QPushButton(text, content);
        b->setMinimumWidth(200);
        b->setMinimumHeight(b->sizeHint().height());
        connect(b, &QPushButton::clicked, this, sig);
        wl->addWidget(b, 0, Qt::AlignCenter);
    };
    addButton(tr("New Project…"), &WelcomePage::newProjectRequested);
    addButton(tr("Open Project…"), &WelcomePage::openProjectRequested);
    addButton(tr("New File"), &WelcomePage::newFileRequested);
    addButton(tr("Open File…"), &WelcomePage::openFileRequested);

    // First run: no key for the chat yet.
    m_setup = new QFrame(content);
    m_setup->setObjectName(QStringLiteral("welcomeSetup"));
    m_setup->setFixedWidth(560);
    {
        auto *sl = new QVBoxLayout(m_setup);
        sl->setContentsMargins(16, 12, 16, 12);
        sl->setSpacing(6);
        auto *head = new QLabel(tr("Set up QODE chat"), m_setup);
        QFont hf = head->font();
        hf.setWeight(QFont::DemiBold);
        head->setFont(hf);
        sl->addWidget(head);
        auto *text = new QLabel(tr("The chat works with your own Gemini or Claude API key. The key is kept in a file only you can read, "
                                   "and goes nowhere but to the provider."), m_setup);
        text->setObjectName(QStringLiteral("emptyText"));
        text->setWordWrap(true);
        sl->addWidget(text);
        auto *row = new QHBoxLayout;
        row->setSpacing(6);
        auto *gemini = new QPushButton(tr("Gemini Key…"), m_setup);
        auto *claude = new QPushButton(tr("Claude Key…"), m_setup);
        m_setupClaudeCode = new QPushButton(tr("Use Claude Code"), m_setup);
        m_setupClaudeCode->setToolTip(tr("Claude Code is installed: use it with your Claude account instead"));
        auto *later = new QPushButton(tr("Not Now"), m_setup);
        later->setFlat(true);
        connect(gemini, &QPushButton::clicked, this, [this] { emit chatKeyRequested(false); });
        connect(claude, &QPushButton::clicked, this, [this] { emit chatKeyRequested(true); });
        connect(m_setupClaudeCode, &QPushButton::clicked, this, &WelcomePage::claudeCodeRequested);
        connect(later, &QPushButton::clicked, this, [this] {
            m_setup->hide();
            emit chatSetupDismissed();
        });
        row->addWidget(gemini);
        row->addWidget(claude);
        row->addWidget(m_setupClaudeCode);
        row->addStretch(1);
        row->addWidget(later);
        sl->addLayout(row);
    }
    m_setup->hide();
    wl->addSpacing(8);
    wl->addWidget(m_setup, 0, Qt::AlignCenter);

    wl->addSpacing(14);
    m_recentTitle = new QLabel(tr("RECENT PROJECTS"), content);
    m_recentTitle->setObjectName(QStringLiteral("emptyText"));
    QFont tf = m_recentTitle->font();
    tf.setPointSizeF(qMax(7.5, tf.pointSizeF() - 1.5));
    tf.setWeight(QFont::Bold);
    tf.setLetterSpacing(QFont::AbsoluteSpacing, 1.0);
    m_recentTitle->setFont(tf);
    m_recentTitle->setAlignment(Qt::AlignCenter);
    wl->addWidget(m_recentTitle);
    m_recent = new RecentList(this);
    m_recent->setProperty("qodeZoomed", true); // its height is set already zoomed, see fitRecent
    wl->addWidget(m_recent, 0, Qt::AlignCenter);
    connect(&SettingsManager::instance(), &SettingsManager::editorSettingsChanged, this, &WelcomePage::fitRecent);

    auto *hint = new QLabel(tr("<span>Ctrl+Shift+O open project &nbsp;·&nbsp; Ctrl+O open file &nbsp;·&nbsp; Ctrl+Shift+P command palette &nbsp;·&nbsp; Ctrl+J terminal</span>"), content);
    hint->setAlignment(Qt::AlignCenter);
    hint->setObjectName(QStringLiteral("emptyText"));
    wl->addSpacing(6);
    wl->addWidget(hint);
    setRecentProjects({});
}

void WelcomePage::setRecentProjects(const QStringList &paths)
{
    m_recent->clear();
    int shown = 0;
    for (const QString &path : paths) {
        if (shown >= kMaxRows)
            break;
        if (!QFileInfo(path).isDir())
            continue; // moved or deleted since it was last opened
        auto *it = new QListWidgetItem(m_recent);
        it->setData(RolePath, path);
        it->setData(RoleName, QFileInfo(path).fileName().isEmpty() ? path : QFileInfo(path).fileName());
        it->setData(RoleShort, shortPath(path));
        it->setToolTip(QDir::toNativeSeparators(path));
        it->setSizeHint(QSize(0, kRowHeight));
        ++shown;
    }
    fitRecent();
    m_recent->setVisible(shown > 0);
    m_recentTitle->setVisible(shown > 0);
}

void WelcomePage::setChatSetup(bool show, bool claudeCode)
{
    m_setupClaudeCode->setVisible(claudeCode);
    m_setup->setVisible(show);
}

void WelcomePage::fitRecent()
{
    m_recent->setFixedHeight(SettingsManager::instance().scaled(m_recent->count() * kRowHeight + 4));
}
