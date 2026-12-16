#include "WelcomePage.h"

#include "filesystem/FileManager.h"
#include "platform/Platform.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"

#include <QAbstractButton>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>

namespace {

constexpr int kMaxRecent = 6; // besides the one on the Resume card
constexpr int kColumnWidth = 760;

int z(int v)
{
    return SettingsManager::instance().scaled(v);
}

// The page's colours, all from the theme's fields.
struct Pal {
    QColor card, hover, border, hoverBorder, fg, muted, accent, tint, onAccent, chip, keyBg, warning, success, idle;
};

Pal palOf(const Theme &t)
{
    Pal p;
    p.card = t.raised(t.dark ? 0.035 : 0.45);
    p.hover = t.raised(t.dark ? 0.07 : 0.75);
    p.border = Theme::blend(t.editorBg, t.textMuted, t.dark ? 0.2 : 0.22);
    p.hoverBorder = Theme::blend(t.editorBg, t.textMuted, t.dark ? 0.38 : 0.42);
    p.fg = t.editorFg;
    p.muted = t.textMuted;
    p.accent = t.accent;
    p.tint = t.accent;
    p.tint.setAlphaF(t.dark ? 0.14f : 0.09f);
    p.onAccent = t.onAccent();
    p.chip = t.dark ? t.raised(0.07) : Theme::blend(t.editorBg, t.textMuted, 0.1);
    p.keyBg = t.dark ? Theme::blend(t.editorBg, t.frame, 0.6) : Theme::blend(t.editorBg, t.textMuted, 0.1);
    p.warning = t.warning;
    p.success = t.success;
    p.idle = t.idle;
    return p;
}

QFont sized(const QFont &base, qreal delta, QFont::Weight weight = QFont::Normal, qreal spacing = 0)
{
    QFont f = base;
    f.setPointSizeF(qMax(6.5, base.pointSizeF() + delta));
    f.setWeight(weight);
    if (spacing > 0)
        f.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
    return f;
}

QFont monoFont(const QFont &base, qreal delta)
{
    QFont f = SettingsManager::instance().editorFont();
    f.setPointSizeF(qMax(6.5, base.pointSizeF() + delta));
    return f;
}

void drawIcon(QPainter *p, const QString &res, const QColor &color, const QRect &r)
{
    p->drawPixmap(r.topLeft(), Icons::pixmap(res, color, r.width(), p->device()->devicePixelRatioF()));
}

// Keycaps ("Ctrl" "Shift" "P") from `x`, centred on `cy`; returns the width used.
int drawKeys(QPainter *p, int x, int cy, const QStringList &keys, const Pal &pal, const QFont &mono)
{
    const QFontMetrics fm(mono);
    const int h = fm.height() + z(4);
    int left = x;
    p->setFont(mono);
    for (const QString &k : keys) {
        const int w = fm.horizontalAdvance(k) + z(12);
        const QRectF r(left + 0.5, cy - h / 2.0 + 0.5, w - 1, h - 1);
        p->setPen(QPen(pal.border, 1));
        p->setBrush(pal.keyBg);
        p->drawRoundedRect(r, z(5), z(5));
        p->setPen(pal.muted);
        p->drawText(r, Qt::AlignCenter, k);
        left += w + z(3);
    }
    return keys.isEmpty() ? 0 : left - z(3) - x;
}

int keysWidth(const QStringList &keys, const QFont &mono)
{
    const QFontMetrics fm(mono);
    int w = 0;
    for (const QString &k : keys)
        w += fm.horizontalAdvance(k) + z(12) + z(3);
    return keys.isEmpty() ? 0 : w - z(3);
}

QString lastOpened(const QString &root)
{
    const QFileInfo fi(SettingsManager::projectFileFor(root));
    return fi.exists() ? WelcomePage::timeAgo(fi.lastModified(), QDateTime::currentDateTime()) : QString();
}

// The session's active file of `root`'s project, relative to it; "" when none was saved.
QString activeFileOf(const QString &root)
{
    QFile f(SettingsManager::projectFileFor(root));
    if (f.size() > 4 * 1024 * 1024 || !f.open(QIODevice::ReadOnly))
        return {};
    const QString file = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("session")).toObject().value(QStringLiteral("activeFile")).toString();
    if (file.isEmpty() || !QFileInfo::exists(file))
        return {};
    return Platform::isUnder(file, root) ? QDir(root).relativeFilePath(file) : QFileInfo(file).fileName();
}

} // namespace

namespace welcome {

// A painted, clickable card that knows the page's theme.
class Card : public QAbstractButton
{
public:
    explicit Card(WelcomePage *page, QWidget *parent)
        : QAbstractButton(parent)
        , m_page(page)
    {
        setAttribute(Qt::WA_Hover);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setProperty("qodeZoomed", true); // sizes come from the zoomed font and SettingsManager::scaled
        setContextMenuPolicy(Qt::CustomContextMenu);
    }
    std::function<void(const QPoint &)> onMenu;

protected:
    Pal pal() const { return palOf(m_page->theme()); }
    bool hot() const { return underMouse() || hasFocus(); }
    void paintBox(QPainter &p, qreal radius, bool filled = true)
    {
        const Pal c = pal();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(hot() ? c.hoverBorder : (filled ? c.border : Qt::transparent), 1));
        p.setBrush(hot() ? c.hover : (filled ? c.card : Qt::transparent));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }
    void contextMenuEvent(QContextMenuEvent *e) override
    {
        if (onMenu)
            onMenu(e->globalPos());
    }
    WelcomePage *m_page;
};

class ResumeCard : public Card
{
public:
    using Card::Card;
    QString path, name, shortPath, when, branch, file, kind;
    int changes = -1; // -1: not known (yet)

    QSize sizeHint() const override
    {
        const QFontMetrics label(labelFont()), nameFm(nameFont()), chip(chipFont());
        int h = 2 * z(18) + label.height() + z(3) + nameFm.height();
        if (hasChips())
            h += z(9) + chip.height() + z(6);
        return QSize(z(400), qMax(h, z(44) + 2 * z(18)));
    }
    QSize minimumSizeHint() const override { return QSize(z(300), sizeHint().height()); }

protected:
    QFont labelFont() const { return sized(font(), -2.5, QFont::Bold, 1.0); }
    QFont nameFont() const { return sized(font(), 3, QFont::Bold); }
    QFont pathFont() const { return sized(font(), -1.5); }
    QFont chipFont() const { return sized(font(), -1.5); }
    bool hasChips() const { return !branch.isEmpty() || changes >= 0 || !file.isEmpty(); }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        paintBox(p, z(14));
        const Pal c = pal();
        const int padX = z(20), padY = z(18);

        // Resume, on the right.
        const QFont bf = sized(font(), -0.5, QFont::Bold);
        const QFontMetrics bfm(bf);
        const QString resume = WelcomePage::tr("Resume");
        const int bw = z(13) + z(8) + bfm.horizontalAdvance(resume) + 2 * z(16), bh = qMax(z(36), bfm.height() + z(16));
        const QRect btn(width() - padX - bw, (height() - bh) / 2, bw, bh);
        p.setPen(Qt::NoPen);
        p.setBrush(underMouse() ? c.accent.lighter(112) : c.accent);
        p.drawRoundedRect(btn, z(10), z(10));
        const int iconX = btn.left() + z(16);
        drawIcon(&p, QStringLiteral(":/new-icons/play.svg"), c.onAccent, QRect(iconX, btn.center().y() - z(6), z(13), z(13)));
        p.setFont(bf);
        p.setPen(c.onAccent);
        p.drawText(QRect(iconX + z(13) + z(8), btn.top(), bw, bh), Qt::AlignVCenter | Qt::AlignLeft, resume);

        // Icon box.
        const QRect box(padX, (height() - z(44)) / 2, z(44), z(44));
        p.setBrush(c.tint);
        p.drawRoundedRect(box, z(12), z(12));
        const QString icon = kind == QLatin1String("Android") ? QStringLiteral(":/new-icons/smartphone.svg") : QStringLiteral(":/new-icons/folder-open.svg");
        drawIcon(&p, icon, c.accent, QRect(box.center().x() - z(11) + 1, box.center().y() - z(11) + 1, z(22), z(22)));

        const int left = box.right() + z(18), right = btn.left() - z(18), w = qMax(0, right - left);
        int y = padY;
        const QFontMetrics lfm(labelFont());
        p.setFont(labelFont());
        p.setPen(c.muted);
        p.drawText(QRect(left, y, w, lfm.height()), Qt::AlignVCenter | Qt::AlignLeft, lfm.elidedText(WelcomePage::tr("CONTINUE WHERE YOU LEFT OFF"), Qt::ElideRight, w));
        y += lfm.height() + z(3);

        const QFontMetrics nfm(nameFont()), pfm(pathFont());
        const QString n = nfm.elidedText(name, Qt::ElideRight, w);
        p.setFont(nameFont());
        p.setPen(c.fg);
        p.drawText(QRect(left, y, w, nfm.height()), Qt::AlignVCenter | Qt::AlignLeft, n);
        const int nameW = nfm.horizontalAdvance(n) + z(10);
        if (nameW < w) {
            const QString sub = when.isEmpty() ? shortPath : shortPath + QStringLiteral(" · ") + when;
            p.setFont(pathFont());
            p.setPen(c.muted);
            // Baselines line up: the path's box ends where the name's text does.
            const int base = y + nfm.ascent();
            p.drawText(QRect(left + nameW, base - pfm.ascent(), w - nameW, pfm.height()), Qt::AlignLeft | Qt::AlignTop,
                       pfm.elidedText(sub, Qt::ElideMiddle, w - nameW));
        }
        y += nfm.height() + z(9);

        if (!hasChips())
            return;
        const QFont cf = chipFont();
        const QFontMetrics cfm(cf);
        const int ch = cfm.height() + z(6);
        int x = left;
        auto chip = [&](const QString &text, const QFont &f, const QString &iconRes, const QColor &dot) {
            const QFontMetrics fm(f);
            const int lead = !iconRes.isEmpty() ? z(13) + z(5) : dot.isValid() ? z(7) + z(6) : 0;
            const int cw = z(9) + lead + fm.horizontalAdvance(text) + z(9);
            if (x + cw > right)
                return;
            const QRect r(x, y, cw, ch);
            p.setPen(Qt::NoPen);
            p.setBrush(c.chip);
            p.drawRoundedRect(r, ch / 2.0, ch / 2.0);
            int tx = r.left() + z(9);
            if (!iconRes.isEmpty()) {
                drawIcon(&p, iconRes, c.muted, QRect(tx, r.center().y() - z(6), z(13), z(13)));
                tx += z(13) + z(5);
            } else if (dot.isValid()) {
                p.setBrush(dot);
                p.drawEllipse(QRectF(tx, r.center().y() - z(7) / 2.0 + 0.5, z(7), z(7)));
                tx += z(7) + z(6);
            }
            p.setFont(f);
            p.setPen(c.fg);
            p.drawText(QRect(tx, r.top(), cw, ch), Qt::AlignVCenter | Qt::AlignLeft, text);
            x += cw + z(8);
        };
        if (!branch.isEmpty())
            chip(branch, cf, QStringLiteral(":/new-icons/git-branch.svg"), QColor());
        if (changes > 0)
            chip(WelcomePage::tr("%n uncommitted", "", changes), cf, {}, c.warning);
        else if (changes == 0)
            chip(WelcomePage::tr("clean"), cf, {}, c.success);
        if (!file.isEmpty())
            chip(file, monoFont(font(), -2), {}, QColor());
    }
};

class ActionCard : public Card
{
public:
    ActionCard(WelcomePage *page, QWidget *parent, const QString &icon, const QString &title, const QString &sub, const QStringList &keys)
        : Card(page, parent)
        , m_icon(icon)
        , m_title(title)
        , m_sub(sub)
        , m_keys(keys)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setToolTip(sub);
    }
    QSize sizeHint() const override
    {
        const QFontMetrics t(titleFont()), s(subFont()), k(monoFont(font(), -2.5));
        const int h = 2 * z(16) + z(20) + z(10) + t.height() + z(2) + s.height() + z(10) + k.height() + z(4);
        return QSize(qMax(z(140), keysWidth(m_keys, monoFont(font(), -2.5)) + 2 * z(16)), h);
    }
    QSize minimumSizeHint() const override { return QSize(z(110), sizeHint().height()); }

protected:
    QFont titleFont() const { return sized(font(), 0.5, QFont::Bold); }
    QFont subFont() const { return sized(font(), -1.5); }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        paintBox(p, z(12));
        const Pal c = pal();
        const int pad = z(16), w = width() - 2 * pad;
        int y = pad;
        drawIcon(&p, m_icon, c.accent, QRect(pad, y, z(20), z(20)));
        y += z(20) + z(10);
        const QFontMetrics t(titleFont()), s(subFont());
        p.setFont(titleFont());
        p.setPen(c.fg);
        p.drawText(QRect(pad, y, w, t.height()), Qt::AlignVCenter | Qt::AlignLeft, t.elidedText(m_title, Qt::ElideRight, w));
        y += t.height() + z(2);
        p.setFont(subFont());
        p.setPen(c.muted);
        p.drawText(QRect(pad, y, w, s.height()), Qt::AlignVCenter | Qt::AlignLeft, s.elidedText(m_sub, Qt::ElideRight, w));
        y += s.height() + z(10);
        const QFont mono = monoFont(font(), -2.5);
        drawKeys(&p, pad, y + (QFontMetrics(mono).height() + z(4)) / 2, m_keys, c, mono);
    }

private:
    QString m_icon, m_title, m_sub;
    QStringList m_keys;
};

class RecentCard : public Card
{
public:
    using Card::Card;
    QString path, name, shortPath, kind, when;
    std::function<void()> onRemove;

    QSize sizeHint() const override
    {
        const QFontMetrics n(nameFont()), s(pathFont());
        return QSize(z(260), 2 * z(10) + n.height() + s.height());
    }
    QSize minimumSizeHint() const override { return QSize(z(200), sizeHint().height()); }

protected:
    QFont nameFont() const { return sized(font(), 0.5, QFont::DemiBold); }
    QFont pathFont() const { return sized(font(), -1.5); }
    QFont badgeFont() const { return sized(font(), -3, QFont::Bold); }
    QRect removeRect() const { return QRect(width() - z(12) - z(22), (height() - z(22)) / 2, z(22), z(22)); }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && removeRect().contains(e->position().toPoint()) && onRemove) {
            setDown(false);
            onRemove();
            return;
        }
        QAbstractButton::mouseReleaseEvent(e);
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        update();
        QAbstractButton::mouseMoveEvent(e);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        paintBox(p, z(10), false);
        const Pal c = pal();
        const int padX = z(12);
        drawIcon(&p, QStringLiteral(":/new-icons/folder.svg"), c.accent, QRect(padX, (height() - z(18)) / 2, z(18), z(18)));
        const int left = padX + z(18) + z(12);
        int right = width() - padX;
        const QFont sf = sized(font(), -2);
        const QFontMetrics sfm(sf);
        if (underMouse()) {
            const QRect x = removeRect();
            const bool onX = x.contains(mapFromGlobal(QCursor::pos()));
            if (onX) {
                p.setPen(Qt::NoPen);
                p.setBrush(c.chip);
                p.drawRoundedRect(x, z(5), z(5));
            }
            drawIcon(&p, QStringLiteral(":/new-icons/x.svg"), onX ? c.fg : c.muted, x.adjusted(z(4), z(4), -z(4), -z(4)));
            right = x.left() - z(8);
        } else if (!when.isEmpty()) {
            const int ww = sfm.horizontalAdvance(when);
            p.setFont(sf);
            p.setPen(c.muted);
            p.drawText(QRect(right - ww, 0, ww, height()), Qt::AlignVCenter | Qt::AlignRight, when);
            right -= ww + z(12);
        }
        const int w = qMax(0, right - left);
        const QFontMetrics nfm(nameFont()), pfm(pathFont());
        const int top = (height() - nfm.height() - pfm.height()) / 2;

        const QFont bfont = badgeFont();
        const QFontMetrics bfm(bfont);
        const int badgeW = kind.isEmpty() ? 0 : bfm.horizontalAdvance(kind) + z(14);
        const QString n = nfm.elidedText(name, Qt::ElideRight, qMax(z(40), w - (badgeW ? badgeW + z(8) : 0)));
        p.setFont(nameFont());
        p.setPen(c.fg);
        p.drawText(QRect(left, top, w, nfm.height()), Qt::AlignVCenter | Qt::AlignLeft, n);
        if (badgeW) {
            const int bx = left + nfm.horizontalAdvance(n) + z(8);
            if (bx + badgeW <= right) {
                const int bh = bfm.height() + z(2);
                const QRect b(bx, top + (nfm.height() - bh) / 2, badgeW, bh);
                p.setPen(Qt::NoPen);
                p.setBrush(c.tint);
                p.drawRoundedRect(b, bh / 2.0, bh / 2.0);
                p.setFont(bfont);
                p.setPen(c.accent);
                p.drawText(b, Qt::AlignCenter, kind);
            }
        }
        p.setFont(pathFont());
        p.setPen(c.muted);
        p.drawText(QRect(left, top + nfm.height(), w, pfm.height()), Qt::AlignVCenter | Qt::AlignLeft, pfm.elidedText(shortPath, Qt::ElideMiddle, w));
    }
};

// Chips laid out in rows like words, wrapping to the width.
class ToolStrip : public QWidget
{
public:
    explicit ToolStrip(WelcomePage *page, QWidget *parent)
        : QWidget(parent)
        , m_page(page)
    {
        setMouseTracking(true);
        setAttribute(Qt::WA_Hover);
        setProperty("qodeZoomed", true);
        QSizePolicy sp(QSizePolicy::Preferred, QSizePolicy::Preferred);
        sp.setHeightForWidth(true);
        setSizePolicy(sp);
    }
    std::function<void(const QString &)> onSetup;

    void setTools(const QList<MachineTool> &tools)
    {
        m_tools = tools;
        updateGeometry();
        update();
    }
    bool clickable(const MachineTool &t) const
    {
        // JDKs, the Android SDK and Claude Code have QODE's own dialog or page; the rest only when missing (a website).
        if (t.id == QLatin1String("jdk") || t.id == QLatin1String("android") || t.id == QLatin1String("claude"))
            return true;
        return !t.found && t.id != QLatin1String("device");
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override
    {
        const QList<QRect> r = rects(w);
        return r.isEmpty() ? 0 : r.last().bottom() + 1;
    }
    QSize sizeHint() const override { return QSize(z(400), heightForWidth(z(kColumnWidth))); }
    QSize minimumSizeHint() const override { return QSize(z(120), 0); }

protected:
    QFont nameFont() const { return sized(font(), -1.5, QFont::DemiBold); }
    QFont detailFont() const { return sized(font(), -1.5); }
    QString detailOf(const MachineTool &t) const
    {
        if (!t.found)
            return WelcomePage::tr("Set up…");
        return t.detail;
    }
    QList<QRect> rects(int width) const
    {
        QList<QRect> out;
        const QFontMetrics n(nameFont()), d(detailFont());
        const int h = n.height() + z(12), gap = z(8);
        int x = 0, y = 0;
        for (const MachineTool &t : m_tools) {
            const QString detail = detailOf(t);
            const int w = z(11) + z(7) + z(7) + n.horizontalAdvance(t.name) + (detail.isEmpty() ? 0 : z(5) + d.horizontalAdvance(detail)) + z(11);
            if (x > 0 && x + w > width) {
                x = 0;
                y += h + gap;
            }
            out << QRect(x, y, w, h);
            x += w + gap;
        }
        return out;
    }
    int hit(const QPoint &pos) const
    {
        const QList<QRect> r = rects(width());
        for (int i = 0; i < r.size(); ++i)
            if (r.at(i).contains(pos))
                return i;
        return -1;
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int i = hit(e->position().toPoint());
        const int hot = i >= 0 && clickable(m_tools.at(i)) ? i : -1;
        if (hot != m_hot) {
            m_hot = hot;
            setCursor(hot >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }
    void leaveEvent(QEvent *) override
    {
        m_hot = -1;
        unsetCursor();
        update();
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        const int i = hit(e->position().toPoint());
        if (e->button() == Qt::LeftButton && i >= 0 && clickable(m_tools.at(i)) && onSetup)
            onSetup(m_tools.at(i).id);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const Pal c = palOf(m_page->theme());
        const QList<QRect> r = rects(width());
        const QFontMetrics n(nameFont());
        for (int i = 0; i < r.size(); ++i) {
            const MachineTool &t = m_tools.at(i);
            const QRectF box = QRectF(r.at(i)).adjusted(0.5, 0.5, -0.5, -0.5);
            QPen pen(i == m_hot ? c.hoverBorder : c.border, 1, t.found ? Qt::SolidLine : Qt::DashLine);
            p.setPen(pen);
            p.setBrush(i == m_hot ? c.hover : (t.found ? c.card : Qt::transparent));
            p.drawRoundedRect(box, box.height() / 2, box.height() / 2);
            int x = r.at(i).left() + z(11);
            p.setPen(Qt::NoPen);
            p.setBrush(t.found ? c.success : c.idle);
            p.drawEllipse(QRectF(x, r.at(i).center().y() - z(7) / 2.0 + 0.5, z(7), z(7)));
            x += z(7) + z(7);
            p.setFont(nameFont());
            p.setPen(t.found ? c.fg : c.muted);
            p.drawText(QRect(x, r.at(i).top(), r.at(i).width(), r.at(i).height()), Qt::AlignVCenter | Qt::AlignLeft, t.name);
            x += n.horizontalAdvance(t.name) + z(5);
            const QString detail = detailOf(t);
            if (!detail.isEmpty()) {
                QFont df = detailFont();
                df.setUnderline(!t.found && i == m_hot);
                p.setFont(df);
                p.setPen(!t.found && i == m_hot ? c.fg : c.muted);
                p.drawText(QRect(x, r.at(i).top(), r.at(i).width(), r.at(i).height()), Qt::AlignVCenter | Qt::AlignLeft, detail);
            }
        }
    }

private:
    WelcomePage *m_page;
    QList<MachineTool> m_tools;
    int m_hot = -1;
};

// "Ctrl Shift P  Command palette   Ctrl Alt G  QODE Chat …", centred, wrapping.
class KeyHints : public QWidget
{
public:
    struct Hint {
        QStringList keys;
        QString label;
    };
    KeyHints(WelcomePage *page, QWidget *parent, const QList<Hint> &hints)
        : QWidget(parent)
        , m_page(page)
        , m_hints(hints)
    {
        setProperty("qodeZoomed", true);
        QSizePolicy sp(QSizePolicy::Preferred, QSizePolicy::Preferred);
        sp.setHeightForWidth(true);
        setSizePolicy(sp);
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return rows(w).size() * (rowHeight() + z(8)) - z(8); }
    QSize sizeHint() const override { return QSize(z(400), heightForWidth(z(kColumnWidth))); }
    QSize minimumSizeHint() const override { return QSize(z(120), rowHeight()); }

protected:
    QFont mono() const { return monoFont(font(), -2.5); }
    QFont labelFont() const { return sized(font(), -1.5); }
    int rowHeight() const { return qMax(QFontMetrics(mono()).height() + z(4), QFontMetrics(labelFont()).height()); }
    int itemWidth(const Hint &h) const { return keysWidth(h.keys, mono()) + z(8) + QFontMetrics(labelFont()).horizontalAdvance(h.label); }
    QList<QList<int>> rows(int width) const
    {
        QList<QList<int>> out;
        int x = 0;
        for (int i = 0; i < m_hints.size(); ++i) {
            const int w = itemWidth(m_hints.at(i));
            if (out.isEmpty() || (x > 0 && x + w > width)) {
                out.append(QList<int>());
                x = 0;
            }
            out.last() << i;
            x += w + z(22);
        }
        return out;
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const Pal c = palOf(m_page->theme());
        const QList<QList<int>> rs = rows(width());
        int y = 0;
        for (const QList<int> &row : rs) {
            int total = 0;
            for (int i : row)
                total += itemWidth(m_hints.at(i)) + z(22);
            total -= z(22);
            int x = (width() - total) / 2;
            const int cy = y + rowHeight() / 2;
            for (int i : row) {
                const Hint &h = m_hints.at(i);
                x += drawKeys(&p, x, cy, h.keys, c, mono()) + z(8);
                p.setFont(labelFont());
                p.setPen(c.muted);
                const int lw = QFontMetrics(labelFont()).horizontalAdvance(h.label);
                p.drawText(QRect(x, y, lw + 2, rowHeight()), Qt::AlignVCenter | Qt::AlignLeft, h.label);
                x += lw + z(22);
            }
            y += rowHeight() + z(8);
        }
    }

private:
    WelcomePage *m_page;
    QList<Hint> m_hints;
};

class TextLink : public QAbstractButton
{
public:
    TextLink(WelcomePage *page, const QString &text, QWidget *parent)
        : QAbstractButton(parent)
        , m_page(page)
    {
        setText(text);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setProperty("qodeZoomed", true);
    }
    QSize sizeHint() const override
    {
        const QFontMetrics fm(sized(font(), -1.5));
        return QSize(fm.horizontalAdvance(text()) + 2, fm.height());
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        QFont f = sized(font(), -1.5);
        f.setUnderline(underMouse());
        p.setFont(f);
        p.setPen(underMouse() ? m_page->theme().editorFg : m_page->theme().textMuted);
        p.drawText(rect(), Qt::AlignVCenter | Qt::AlignRight, text());
    }

private:
    WelcomePage *m_page;
};

} // namespace welcome

using namespace welcome;

namespace {
// "RECENT PROJECTS" on the left, `right` (may be null) on the right.
QWidget *sectionHeader(const QString &title, QWidget *right, QWidget *parent)
{
    auto *w = new QWidget(parent);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    auto *label = new QLabel(title, w);
    label->setObjectName(QStringLiteral("emptyText"));
    label->setFont(sized(label->font(), -2.5, QFont::Bold, 1.0));
    l->addWidget(label);
    l->addStretch(1);
    if (right) {
        right->setParent(w);
        l->addWidget(right);
    }
    return w;
}
} // namespace

WelcomePage::WelcomePage(QWidget *parent)
    : QWidget(parent)
    , m_theme(Theme::byName(SettingsManager::instance().theme()))
{
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] {
        m_theme = Theme::byName(SettingsManager::instance().theme());
        const auto children = findChildren<QWidget *>();
        for (QWidget *w : children)
            w->update();
    });

    // The content keeps its natural height; when the page gets shorter than that (terminal dragged tall) it scrolls
    // instead of squeezing the cards.
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    m_scroll = scroll;
    scroll->viewport()->installEventFilter(this); // its width decides the columns, see relayout
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
    scroll->viewport()->setAutoFillBackground(false);
    outer->addWidget(scroll);
    auto *content = new QWidget;
    content->setAutoFillBackground(false);
    scroll->setWidget(content);
    auto *row = new QHBoxLayout(content);
    row->setContentsMargins(16, 16, 16, 16);
    row->addStretch(1);
    m_column = new QWidget(content);
    m_column->setMaximumWidth(kColumnWidth);
    m_column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    row->addWidget(m_column, 100);
    row->addStretch(1);

    auto *wl = new QVBoxLayout(m_column);
    wl->setContentsMargins(0, 0, 0, 0);
    wl->setSpacing(0);
    wl->addStretch(1);

    auto *title = new QLabel(QStringLiteral("QODE"), m_column);
    title->setObjectName(QStringLiteral("emptyTitle"));
    title->setAlignment(Qt::AlignCenter);
    wl->addWidget(title);
    auto *heading = new QLabel(tr("Pick up a project, or start something new."), m_column);
    heading->setAlignment(Qt::AlignCenter);
    heading->setObjectName(QStringLiteral("emptyText"));
    wl->addWidget(heading);
    wl->addSpacing(22);

    // First run: no key for the chat yet.
    m_setup = new QFrame(m_column);
    m_setup->setObjectName(QStringLiteral("welcomeSetup"));
    {
        auto *sl = new QVBoxLayout(m_setup);
        sl->setContentsMargins(18, 14, 18, 14);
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
        auto *buttons = new QHBoxLayout;
        buttons->setSpacing(6);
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
        buttons->addWidget(gemini);
        buttons->addWidget(claude);
        buttons->addWidget(m_setupClaudeCode);
        buttons->addStretch(1);
        buttons->addWidget(later);
        sl->addLayout(buttons);
    }
    m_setup->hide();
    wl->addWidget(m_setup);
    wl->addSpacing(14);

    m_resume = new ResumeCard(this, m_column);
    m_resume->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(m_resume, &QAbstractButton::clicked, this, [this] { emit openRecentRequested(m_resume->path); });
    m_resume->onMenu = [this](const QPoint &pos) { showMenu(m_resume->path, pos); };
    m_resume->hide();
    wl->addWidget(m_resume);
    wl->addSpacing(14);

    m_actionGrid = new QGridLayout;
    m_actionGrid->setContentsMargins(0, 0, 0, 0);
    auto addAction = [&](const QString &icon, const QString &t, const QString &sub, const QStringList &keys, void (WelcomePage::*sig)()) {
        auto *card = new ActionCard(this, m_column, icon, t, sub, keys);
        connect(card, &QAbstractButton::clicked, this, sig);
        m_actions << card;
    };
    const QString ctrl = tr("Ctrl"), shift = tr("Shift");
    addAction(QStringLiteral(":/new-icons/folder-plus.svg"), tr("New Project"), tr("From a template"), {ctrl, shift, QStringLiteral("N")},
              &WelcomePage::newProjectRequested);
    addAction(QStringLiteral(":/new-icons/folder-open.svg"), tr("Open Project"), tr("Any folder"), {ctrl, shift, QStringLiteral("O")},
              &WelcomePage::openProjectRequested);
    addAction(QStringLiteral(":/new-icons/file-plus.svg"), tr("New File"), tr("Scratch, no project"), {ctrl, QStringLiteral("N")},
              &WelcomePage::newFileRequested);
    addAction(QStringLiteral(":/new-icons/file-text.svg"), tr("Open File"), tr("Edit a single file"), {ctrl, QStringLiteral("O")},
              &WelcomePage::openFileRequested);
    wl->addLayout(m_actionGrid);
    wl->addSpacing(26);

    auto *clear = new TextLink(this, tr("Clear"), nullptr);
    clear->setToolTip(tr("Clear Recent Projects"));
    connect(clear, &QAbstractButton::clicked, this, &WelcomePage::clearRecentRequested);
    m_recentHeader = sectionHeader(tr("RECENT PROJECTS"), clear, m_column);
    wl->addWidget(m_recentHeader);
    wl->addSpacing(8);
    m_recentGrid = new QGridLayout;
    m_recentGrid->setContentsMargins(0, 0, 0, 0);
    for (int i = 0; i < kMaxRecent; ++i) {
        auto *card = new RecentCard(this, m_column);
        card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(card, &QAbstractButton::clicked, this, [this, card] { emit openRecentRequested(card->path); });
        card->onRemove = [this, card] { emit removeRecentRequested(card->path); };
        card->onMenu = [this, card](const QPoint &pos) { showMenu(card->path, pos); };
        card->hide();
        m_recent << card;
    }
    wl->addLayout(m_recentGrid);
    wl->addSpacing(26);

    m_toolsNote = new QLabel(tr("What QODE found for building and running"));
    m_toolsNote->setObjectName(QStringLiteral("emptyText"));
    m_toolsNote->setFont(sized(m_toolsNote->font(), -1.5));
    m_toolsHeader = sectionHeader(tr("YOUR MACHINE"), m_toolsNote, m_column);
    m_toolsHeader->hide();
    wl->addWidget(m_toolsHeader);
    wl->addSpacing(8);
    m_tools = new ToolStrip(this, m_column);
    m_tools->onSetup = [this](const QString &id) { emit toolSetupRequested(id); };
    m_tools->hide();
    wl->addWidget(m_tools);
    wl->addSpacing(30);

    m_hints = new KeyHints(this, m_column,
                           {{{ctrl, shift, QStringLiteral("P")}, tr("Command palette")},
                            {{ctrl, tr("Alt"), QStringLiteral("G")}, tr("QODE Chat")},
                            {{ctrl, QStringLiteral("J")}, tr("Terminal")}});
    wl->addWidget(m_hints);
    wl->addStretch(1);

    connect(&SettingsManager::instance(), &SettingsManager::editorSettingsChanged, this, [this] { relayout(true); });
    setRecentProjects({});
    relayout(true);
}

WelcomePage::~WelcomePage()
{
    if (m_git) {
        m_git->disconnect(this);
        Platform::killTree(m_git);
    }
}

void WelcomePage::setRecentProjects(const QStringList &paths)
{
    QStringList dirs;
    for (const QString &path : paths)
        if (QFileInfo(path).isDir()) // moved or deleted since it was last opened
            dirs << path;
    const auto name = [](const QString &path) { return QFileInfo(path).fileName().isEmpty() ? path : QFileInfo(path).fileName(); };

    m_resume->setVisible(!dirs.isEmpty());
    if (!dirs.isEmpty()) {
        const QString root = dirs.first();
        m_resume->path = root;
        m_resume->name = name(root);
        m_resume->shortPath = FileManager::displayPath(root); // ~/x; Windows: C:\x, ~\x
        m_resume->when = lastOpened(root);
        m_resume->kind = projectKind(root);
        m_resume->branch = gitBranch(root);
        m_resume->file = activeFileOf(root);
        m_resume->changes = -1;
        m_resume->setToolTip(QDir::toNativeSeparators(root));
        m_resume->updateGeometry();
        m_resume->update();
        countChanges(m_resume->branch.isEmpty() ? QString() : root);
    }
    for (int i = 0; i < m_recent.size(); ++i) {
        RecentCard *card = m_recent.at(i);
        const bool show = i + 1 < dirs.size();
        card->setVisible(show);
        if (!show)
            continue;
        const QString path = dirs.at(i + 1);
        card->path = path;
        card->name = name(path);
        card->shortPath = FileManager::displayPath(path);
        card->kind = projectKind(path);
        card->when = lastOpened(path);
        card->setToolTip(QDir::toNativeSeparators(path));
        card->update();
    }
    m_recentHeader->setVisible(dirs.size() > 1);
    relayout(true);
}

void WelcomePage::setChatSetup(bool show, bool claudeCode)
{
    m_setupClaudeCode->setVisible(claudeCode);
    m_setup->setVisible(show);
}

void WelcomePage::setMachineTools(const QList<MachineTool> &tools)
{
    m_tools->setTools(tools);
    m_tools->setVisible(!tools.isEmpty());
    m_toolsHeader->setVisible(!tools.isEmpty());
}

void WelcomePage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    emit shown();
}

bool WelcomePage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_scroll->viewport() && event->type() == QEvent::Resize)
        relayout();
    return QWidget::eventFilter(watched, event);
}

// Four action cards in a row when they fit, else two; the recent projects in two columns when the column is wide
// enough, else one.
void WelcomePage::relayout(bool force)
{
    // The visible width, not the column's: a grid of four keeps the column at least that wide, so it would never
    // drop to two.
    const int w = qMin(m_scroll->viewport()->width() - z(32), z(kColumnWidth));
    const int actionCols = w >= z(560) ? 4 : 2;
    const int recentCols = w >= z(600) ? 2 : 1;
    m_toolsNote->setVisible(w >= z(520)); // the header's right side only while it fits beside the title
    const int spacing = z(12);
    if (!force && actionCols == m_actionCols && recentCols == m_recentCols && spacing == m_spacing)
        return;
    m_actionCols = actionCols;
    m_recentCols = recentCols;
    m_spacing = spacing;
    m_actionGrid->setSpacing(spacing);
    m_recentGrid->setHorizontalSpacing(spacing);
    m_recentGrid->setVerticalSpacing(z(4));
    for (ActionCard *c : std::as_const(m_actions))
        m_actionGrid->removeWidget(c);
    for (int i = 0; i < m_actions.size(); ++i)
        m_actionGrid->addWidget(m_actions.at(i), i / actionCols, i % actionCols);
    for (int c = 0; c < 4; ++c)
        m_actionGrid->setColumnStretch(c, c < actionCols ? 1 : 0);
    for (RecentCard *c : std::as_const(m_recent))
        m_recentGrid->removeWidget(c);
    int n = 0;
    for (RecentCard *c : std::as_const(m_recent)) {
        if (c->path.isEmpty() || c->isHidden())
            continue;
        m_recentGrid->addWidget(c, n / recentCols, n % recentCols);
        ++n;
    }
    for (int c = 0; c < 2; ++c)
        m_recentGrid->setColumnStretch(c, c < recentCols ? 1 : 0);
}

void WelcomePage::showMenu(const QString &path, const QPoint &globalPos)
{
    QMenu menu(this);
    menu.addAction(tr("Open"), this, [this, path] { emit openRecentRequested(path); });
    menu.addAction(tr("Remove from Recent"), this, [this, path] { emit removeRecentRequested(path); });
    menu.addSeparator();
    menu.addAction(tr("Clear Recent Projects"), this, [this] { emit clearRecentRequested(); });
    menu.exec(globalPos);
}

// `git status --porcelain` in the background for the Resume card's "N uncommitted".
void WelcomePage::countChanges(const QString &root)
{
    if (m_git) {
        m_git->disconnect(this);
        Platform::killTree(m_git);
        m_git->deleteLater();
        m_git = nullptr;
    }
    const QString git = root.isEmpty() ? QString() : Platform::gitExecutable();
    if (git.isEmpty())
        return;
    auto *proc = new QProcess(this);
    m_git = proc;
    proc->setWorkingDirectory(root);
    Platform::setCommand(proc, git, {QStringLiteral("--no-optional-locks"), QStringLiteral("status"), QStringLiteral("--porcelain")});
    connect(proc, &QProcess::finished, this, [this, proc, root](int code, QProcess::ExitStatus status) {
        if (proc != m_git)
            return;
        m_git = nullptr;
        proc->deleteLater();
        if (status == QProcess::NormalExit && code == 0 && m_resume->path == root) {
            m_resume->changes = changedFiles(Platform::decodeOutput(proc->readAllStandardOutput()));
            m_resume->updateGeometry();
            m_resume->update();
        }
    });
    QTimer::singleShot(8000, proc, [proc] { Platform::killTree(proc); }); // a huge repository: no count
    proc->start();
}

QString WelcomePage::projectKind(const QString &root)
{
    const QDir dir(root);
    auto has = [&](const char *name) { return QFileInfo::exists(dir.filePath(QLatin1String(name))); };
    auto text = [&](const char *name) {
        QFile f(dir.filePath(QLatin1String(name)));
        if (!f.open(QIODevice::ReadOnly))
            return QString();
        return QString::fromUtf8(f.read(256 * 1024));
    };
    QString gradle;
    for (const char *f : {"build.gradle.kts", "build.gradle", "settings.gradle.kts", "settings.gradle", "app/build.gradle.kts", "app/build.gradle"})
        gradle += text(f);
    if (!gradle.isEmpty() || has("gradlew")) {
        if (gradle.contains(QLatin1String("com.android")) || has("app/src/main/AndroidManifest.xml"))
            return QStringLiteral("Android");
        if (gradle.contains(QLatin1String("kotlin")))
            return QStringLiteral("Kotlin");
        return QStringLiteral("Java");
    }
    if (has("pom.xml"))
        return QStringLiteral("Maven");
    if (has("Cargo.toml"))
        return QStringLiteral("Rust");
    if (has("go.mod"))
        return QStringLiteral("Go");
    if (has("package.json")) {
        const QString pkg = text("package.json");
        return pkg.contains(QLatin1String("\"expo\"")) ? QStringLiteral("Expo") : QStringLiteral("Web");
    }
    if (has("pyproject.toml") || has("requirements.txt") || has("setup.py") || has("manage.py") || has("Pipfile"))
        return QStringLiteral("Python");
    if (!dir.entryList({QStringLiteral("*.pro")}, QDir::Files).isEmpty())
        return QStringLiteral("Qt / C++");
    if (has("CMakeLists.txt")) {
        const QString cmake = text("CMakeLists.txt");
        return cmake.contains(QLatin1String("Qt6")) || cmake.contains(QLatin1String("Qt5")) ? QStringLiteral("Qt / C++") : QStringLiteral("C++");
    }
    return {};
}

QString WelcomePage::timeAgo(const QDateTime &when, const QDateTime &now)
{
    const qint64 secs = when.secsTo(now);
    if (secs < 60)
        return tr("just now");
    if (secs < 3600)
        return tr("%1 min ago").arg(secs / 60);
    const qint64 days = when.date().daysTo(now.date());
    if (secs < 86400 && days == 0)
        return tr("%1 h ago").arg(secs / 3600);
    if (days <= 1)
        return tr("yesterday");
    if (days < 7)
        return tr("%1 days ago").arg(days);
    if (days < 14)
        return tr("last week");
    if (days < 60)
        return tr("%1 weeks ago").arg(days / 7);
    return QLocale().toString(when.date(), QStringLiteral("MMM yyyy"));
}

QString WelcomePage::gitBranch(const QString &root)
{
    QString gitDir = root + QStringLiteral("/.git");
    const QFileInfo fi(gitDir);
    if (fi.isFile()) { // a worktree or submodule: "gitdir: <path>"
        QFile f(gitDir);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (!line.startsWith(QLatin1String("gitdir:")))
            return {};
        const QString target = line.mid(7).trimmed();
        gitDir = QDir::isAbsolutePath(target) ? target : QDir(root).filePath(target);
    } else if (!fi.isDir()) {
        return {};
    }
    QFile head(gitDir + QStringLiteral("/HEAD"));
    if (!head.open(QIODevice::ReadOnly))
        return {};
    const QString text = QString::fromUtf8(head.readLine()).trimmed();
    if (text.startsWith(QLatin1String("ref: refs/heads/")))
        return text.mid(16);
    if (text.startsWith(QLatin1String("ref: ")))
        return text.mid(5);
    return text.left(7);
}

int WelcomePage::changedFiles(const QString &porcelain)
{
    int n = 0;
    const QStringList lines = porcelain.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &l : lines)
        if (l.size() > 3)
            ++n;
    return n;
}
