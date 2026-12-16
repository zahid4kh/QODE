#include "window/WaveTabBar.h"

#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QAbstractButton>
#include <QCursor>
#include <QEvent>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>

#include <cmath>

namespace {

// A tab's close button: Lucide's x as two round-capped lines, muted until the tab is current or hovered, on a
// rounded square while the pointer is over it.
class WaveCloseButton : public QAbstractButton
{
public:
    explicit WaveCloseButton(QTabBar *bar)
        : QAbstractButton(bar)
    {
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QTabBar::tr("Close Tab"));
        // Qt puts the button flush with the tab's right edge and centres it on the whole tab, while the
        // label is centred on the selected shape (kShapeInset lower): the margin and the extra height
        // at the top line the X up with the label.
        setFixedSize(20 + int(WaveTabBar::kButtonMargin), 20 + int(WaveTabBar::kShapeInset));
        setAttribute(Qt::WA_Hover);
    }

protected:
    void enterEvent(QEnterEvent *e) override { update(); QAbstractButton::enterEvent(e); }
    void leaveEvent(QEvent *e) override { update(); QAbstractButton::leaveEvent(e); }

    void paintEvent(QPaintEvent *) override
    {
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(0, WaveTabBar::kShapeInset);
        const bool hot = underMouse();
        if (hot) {
            p.setPen(Qt::NoPen);
            p.setBrush(isDown() ? t.border : t.selection);
            p.drawRoundedRect(QRectF(0, 0, 20, 20), 5, 5);
        }
        auto *bar = static_cast<QTabBar *>(parentWidget());
        const QPoint inBar = bar->mapFromGlobal(QCursor::pos());
        const int index = bar->tabAt(mapToParent(QPoint(10, 10 + int(WaveTabBar::kShapeInset))));
        const bool active = hot || index == bar->currentIndex() || index == bar->tabAt(inBar);
        QPen pen(active ? t.editorFg : t.textMuted, 1.5);
        pen.setCapStyle(Qt::RoundCap);
        p.setPen(pen);
        const QPointF c(10, 10);
        const qreal a = 4; // Lucide's x spans 12 of 24 units: 8 px at the usual 16 px icon size
        p.drawLine(c + QPointF(-a, -a), c + QPointF(a, a));
        p.drawLine(c + QPointF(a, -a), c + QPointF(-a, a));
    }
};

} // namespace

WaveTabBar::WaveTabBar(QWidget *parent)
    : QTabBar(parent)
{
    setDrawBase(false);
}

bool WaveTabBar::event(QEvent *e)
{
    // Qt repaints only the tabs whose hover state changed; the dividers beside them change too.
    if (e->type() == QEvent::HoverMove || e->type() == QEvent::HoverLeave || e->type() == QEvent::HoverEnter) {
        const int hovered = tabAt(mapFromGlobal(QCursor::pos()));
        if (hovered != m_hovered || e->type() != QEvent::HoverMove) {
            m_hovered = hovered;
            update();
            for (int i = 0; i < count(); ++i) // close buttons are muted unless their tab is current or hovered
                if (QWidget *b = tabButton(i, QTabBar::RightSide))
                    b->update();
        }
    }
    return QTabBar::event(e);
}

void WaveTabBar::tabInserted(int index)
{
    QTabBar::tabInserted(index);
    if (!tabsClosable())
        return;
    // Replace Qt's close button (a style sheet image) with the painted one.
    QWidget *old = tabButton(index, QTabBar::RightSide);
    if (old && dynamic_cast<WaveCloseButton *>(old))
        return;
    auto *close = new WaveCloseButton(this);
    connect(close, &QAbstractButton::clicked, this, [this, close] {
        for (int i = 0; i < count(); ++i) {
            if (tabButton(i, QTabBar::RightSide) == close) {
                emit tabCloseRequested(i);
                return;
            }
        }
    });
    setTabButton(index, QTabBar::RightSide, close);
    if (old)
        old->deleteLater();
}

// Width from the label as paintLabels lays it out (the style sheet's estimate leaves a wide gap before the close
// button); the height stays the style sheet's (its vertical padding).
QSize WaveTabBar::tabSizeHint(int index) const
{
    QSize size = QTabBar::tabSizeHint(index);
    const QFontMetricsF fm(font());
    // +2: the advance is fractional and Qt places a tab button a pixel inside the tab
    qreal w = kPadding + std::ceil(fm.horizontalAdvance(tabText(index))) + 2 + kPadding;
    if (!tabIcon(index).isNull())
        w += iconSize().width() + kGap;
    if (const QWidget *b = tabButton(index, QTabBar::RightSide))
        w += b->width() + kButtonGap - kPadding; // the button's width includes its right margin
    size.setWidth(int(std::ceil(w)));
    return size;
}

void WaveTabBar::paintEvent(QPaintEvent *)
{
    // QTabBar::paintEvent (not called) is what places Qt's moving-tab widget; once the button is released, put
    // it in the tab's slot so it does not hang where the drag ended while the drop animation runs.
    if (QWidget *m = movingTab(); m && !(QGuiApplication::mouseButtons() & Qt::LeftButton) && currentIndex() >= 0) {
        const int overlap = style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, this);
        m->setGeometry(tabRect(currentIndex()).adjusted(-overlap, 0, overlap, 0));
    }
    paintTabShapes();
    paintLabels();
}

// Icon and text, painted here rather than by QTabBar so they share one vertical middle: the middle of the selected
// shape, with the text's capitals centred on it (the style centres the font's whole line box, which puts the text
// a pixel or two off the icon).
void WaveTabBar::paintLabels()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QPainter p(this);
    const int current = currentIndex();
    const bool moving = movingTab() != nullptr;
    const int hovered = moving || !underMouse() ? -1 : tabAt(mapFromGlobal(QCursor::pos()));
    for (int i = 0; i < count(); ++i) {
        if (moving && i == current)
            continue; // painted on the moving tab (eventFilter)
        const QRect r = tabRect(i);
        if (r.intersects(rect()))
            paintLabel(p, t, i, r, i == current || i == hovered);
    }
}

void WaveTabBar::paintLabel(QPainter &p, const Theme &t, int i, const QRect &r, bool active) const
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(font());
    const QFontMetricsF fm(font());
    const QSize iconSz = iconSize();
    const QWidget *button = tabButton(i, QTabBar::RightSide);
    const bool hasButton = button && !button->isHidden();
    const qreal mid = std::round((r.top() + kShapeInset + r.bottom() + 1) / 2.0);

    const QIcon icon = tabIcon(i);
    const qreal iconW = icon.isNull() ? 0 : iconSz.width() + kGap;
    // Qt places a tab button a pixel inside the tab's right edge.
    const qreal right = hasButton ? r.right() - button->width() - kButtonGap : r.right() + 1 - kPadding;
    qreal x = r.left() + kPadding;
    const qreal room = right - x - iconW;
    const QString text = fm.elidedText(tabText(i), elideMode(), qMax<qreal>(0, room));
    const qreal contentW = iconW + fm.horizontalAdvance(text);
    if (!hasButton)
        x = r.left() + (r.width() - contentW) / 2.0; // panels: centred
    x = std::round(x);

    if (!icon.isNull()) {
        const QRect ir(int(x), int(mid - iconSz.height() / 2.0), iconSz.width(), iconSz.height());
        icon.paint(&p, ir, Qt::AlignCenter, isTabEnabled(i) ? QIcon::Normal : QIcon::Disabled);
        x += iconW;
    }
    p.setPen(active ? t.editorFg : t.textMuted);
    p.drawText(QPointF(x, std::round(mid + fm.capHeight() / 2.0)), text);
}

// The tab being dragged: Qt's widget would show a style-sheet pixmap of it; paint the selected shape and the label
// instead, opaque, so the tabs sliding underneath do not show through.
bool WaveTabBar::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() == QEvent::Paint && o == m_moving && currentIndex() >= 0) {
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        QPainter p(m_moving);
        p.setRenderHint(QPainter::Antialiasing);
        const int overlap = style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, this);
        const QRect r = m_moving->rect().adjusted(overlap, 0, -overlap, 0);
        p.setPen(Qt::NoPen);
        p.setBrush(t.editorBg);
        p.drawPath(tabShape(r, m_moving->height()));
        paintLabel(p, t, currentIndex(), r, true);
        return true;
    }
    return QTabBar::eventFilter(o, e);
}

void WaveTabBar::mousePressEvent(QMouseEvent *e)
{
    const int i = tabAt(e->position().toPoint());
    m_grabOffset = i >= 0 ? e->position().x() - tabRect(i).left() : 0;
    QTabBar::mousePressEvent(e);
}

void WaveTabBar::mouseMoveEvent(QMouseEvent *e)
{
    if (e->buttons() & Qt::LeftButton)
        update(); // the selected shape follows a dragged tab
    QTabBar::mouseMoveEvent(e);
    if (QWidget *m = movingTab(); m && m != m_moving) {
        m_moving = m;
        m->installEventFilter(this);
    }
    if (m_moving && m_moving->isVisible() && currentIndex() >= 0 && (e->buttons() & Qt::LeftButton)) {
        // Under the pointer, kept within the tabs (Qt does this in its paintEvent, which this bar replaces).
        const int overlap = style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, this);
        const QRect slot = tabRect(currentIndex());
        const int maxLeft = tabRect(count() - 1).right() + 1 - slot.width();
        const int left = qBound(tabRect(0).left(), int(e->position().x() - m_grabOffset), qMax(tabRect(0).left(), maxLeft));
        m_moving->setGeometry(QRect(left, slot.top(), slot.width(), slot.height()).adjusted(-overlap, 0, overlap, 0));
        if (QWidget *b = tabButton(currentIndex(), QTabBar::RightSide))
            b->raise(); // the moving tab is opaque; its close button travels with it, above it
    }
}

// Qt draws a tab being dragged as a pixmap in a plain QWidget child (QMovableTabWidget, no Q_OBJECT) laid over
// the bar. eventFilter paints it; the bar paints the shape under it too, for the flares outside the widget.
QWidget *WaveTabBar::movingTab() const
{
    for (QObject *o : children()) {
        auto *w = qobject_cast<QWidget *>(o);
        if (w && w->isVisible() && w->metaObject() == &QWidget::staticMetaObject)
            return w;
    }
    return nullptr;
}

void WaveTabBar::paintTabShapes()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const int current = currentIndex();
    const QWidget *moving = movingTab();
    const int hovered = moving || !underMouse() ? -1 : tabAt(mapFromGlobal(QCursor::pos()));

    // Short dividers between unselected tabs, left out beside the selected and the hovered one.
    QColor divider = t.textMuted;
    divider.setAlpha(t.dark ? 70 : 90);
    p.setPen(QPen(divider, 1));
    for (int i = 0; i + 1 < count(); ++i) {
        if (i == current || i + 1 == current || i == hovered || i + 1 == hovered)
            continue;
        const QRect r = tabRect(i);
        const qreal x = r.right() + 0.5;
        const qreal h = r.height() * 0.4;
        const qreal mid = r.top() + r.height() / 2.0;
        p.drawLine(QPointF(x, mid - h / 2), QPointF(x, mid + h / 2));
    }
    p.setPen(Qt::NoPen);

    if (hovered >= 0 && hovered != current) {
        const QRectF r = QRectF(tabRect(hovered)).adjusted(4, kShapeInset, -4, -kShapeInset);
        p.setBrush(t.currentLine);
        p.drawRoundedRect(r, 8, 8);
    }

    if (current < 0)
        return;
    QRectF r = tabRect(current);
    if (moving) {
        const int overlap = style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, this);
        r = QRectF(moving->geometry()).adjusted(overlap, 0, -overlap, 0);
    }
    p.setBrush(t.editorBg);
    p.drawPath(tabShape(r, height()));
}

// The selected tab: rounded top corners level with the hover pill, and bottom corners that curve outwards into
// the page below. No flare where the tab meets the bar's left edge.
QPainterPath WaveTabBar::tabShape(const QRectF &tab, qreal barHeight)
{
    const qreal r = 8; // top corners
    const qreal f = 6; // bottom flares
    const qreal top = tab.top() + kShapeInset;
    const qreal bottom = barHeight;
    const qreal left = tab.left();
    const qreal right = tab.right();
    QPainterPath path;
    if (left - f >= 0) {
        path.moveTo(left - f, bottom);
        path.arcTo(QRectF(left - 2 * f, bottom - 2 * f, 2 * f, 2 * f), 270, 90);
    } else {
        path.moveTo(left, bottom);
    }
    path.lineTo(left, top + r);
    path.arcTo(QRectF(left, top, 2 * r, 2 * r), 180, -90);
    path.lineTo(right - r, top);
    path.arcTo(QRectF(right - 2 * r, top, 2 * r, 2 * r), 90, -90);
    path.lineTo(right, bottom - f);
    path.arcTo(QRectF(right, bottom - 2 * f, 2 * f, 2 * f), 180, 90);
    path.closeSubpath();
    return path;
}
