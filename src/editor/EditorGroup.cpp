#include "EditorGroup.h"

#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QContextMenuEvent>
#include <QCursor>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {

// Reorders tabs like a normal movable QTabBar, but dragging a tab well away from the bar hands over to a
// real drag so it can be dropped into another group.
class GroupTabBar : public QTabBar
{
    Q_OBJECT
public:
    using QTabBar::QTabBar;

signals:
    void dragOut(int index);
    void contextRequested(int index, const QPoint &globalPos);

protected:
    void mousePressEvent(QMouseEvent *e) override
    {
        m_pressed = e->button() == Qt::LeftButton ? tabAt(e->position().toPoint()) : -1;
        QTabBar::mousePressEvent(e);
    }
    bool event(QEvent *e) override
    {
        // Qt repaints only the tabs whose hover state changed; the dividers beside them change too.
        if (e->type() == QEvent::HoverMove || e->type() == QEvent::HoverLeave || e->type() == QEvent::HoverEnter) {
            const int hovered = tabAt(mapFromGlobal(QCursor::pos()));
            if (hovered != m_hovered || e->type() != QEvent::HoverMove) {
                m_hovered = hovered;
                update();
            }
        }
        return QTabBar::event(e);
    }
    void paintEvent(QPaintEvent *e) override
    {
        paintTabShapes();
        QTabBar::paintEvent(e); // labels, icons; the style sheet leaves #editorTabs' tab backgrounds transparent
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_pressed >= 0)
            update(); // the selected shape follows the dragged tab
        if (m_pressed >= 0 && (e->buttons() & Qt::LeftButton)) {
            const QPoint p = e->position().toPoint();
            if (!rect().adjusted(-40, -12, 40, 12).contains(p)) {
                // End the bar's own reorder, then start the drag.
                QMouseEvent release(QEvent::MouseButtonRelease, e->position(), e->globalPosition(), Qt::LeftButton, Qt::NoButton, e->modifiers());
                QTabBar::mouseReleaseEvent(&release);
                const int index = m_pressed;
                m_pressed = -1;
                emit dragOut(index);
                return;
            }
        }
        QTabBar::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        m_pressed = -1;
        QTabBar::mouseReleaseEvent(e);
    }
    void contextMenuEvent(QContextMenuEvent *e) override
    {
        const int i = tabAt(e->pos());
        if (i >= 0)
            emit contextRequested(i, e->globalPos());
    }

private:
    // Qt draws a tab being dragged as a pixmap in a plain QWidget child (QMovableTabWidget, no Q_OBJECT)
    // laid over the bar; its pixmap is transparent apart from the label, so the shape is painted under it.
    QWidget *movingTab() const
    {
        for (QObject *o : children()) {
            auto *w = qobject_cast<QWidget *>(o);
            if (w && w->isVisible() && w->metaObject() == &QWidget::staticMetaObject)
                return w;
        }
        return nullptr;
    }

    void paintTabShapes()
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
        for (int i = 0; i + 1 < count(); ++i) {
            if (i == current || i + 1 == current || i == hovered || i + 1 == hovered)
                continue;
            const QRect r = tabRect(i);
            const qreal x = r.right() + 0.5;
            const qreal h = r.height() * 0.4;
            const qreal mid = r.top() + r.height() / 2.0;
            p.setPen(QPen(divider, 1));
            p.drawLine(QPointF(x, mid - h / 2), QPointF(x, mid + h / 2));
        }
        p.setPen(Qt::NoPen);

        if (hovered >= 0 && hovered != current) {
            const QRectF r = QRectF(tabRect(hovered)).adjusted(4, 5, -4, -5);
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

public:
    // The selected tab: rounded top corners, and bottom corners that curve outwards into the editor below,
    // so the tab and the page read as one surface. No flare where the tab meets the bar's left edge.
    static QPainterPath tabShape(const QRectF &tab, qreal barHeight)
    {
        const qreal r = 8;     // top corners
        const qreal f = 6;     // bottom flares
        const qreal top = tab.top() + 5; // level with the hover pill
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

private:
    int m_pressed = -1;
    int m_hovered = -1;
};

class GroupTabs : public QTabWidget
{
public:
    explicit GroupTabs(GroupTabBar *bar, QWidget *parent)
        : QTabWidget(parent)
    {
        setTabBar(bar);
    }
};
}

class EditorGroup::Overlay : public QWidget
{
public:
    explicit Overlay(EditorGroup *group)
        : QWidget(group)
        , m_group(group)
    {
        setAcceptDrops(true);
        hide();
    }

protected:
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (!e->mimeData()->hasFormat(EditorGroup::mimeType()))
            return;
        e->acceptProposedAction();
        m_zone = zoneAt(e->position().toPoint());
        update();
    }
    void dragMoveEvent(QDragMoveEvent *e) override
    {
        const Zone z = zoneAt(e->position().toPoint());
        if (z != m_zone) {
            m_zone = z;
            update();
        }
        e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override
    {
        const Zone z = zoneAt(e->position().toPoint());
        e->acceptProposedAction();
        emit m_group->tabDropped(z);
    }
    void paintEvent(QPaintEvent *) override
    {
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        QColor fill = t.accent;
        fill.setAlpha(60);
        QColor edge = t.accent;
        edge.setAlpha(200);
        QPainter p(this);
        p.setPen(QPen(edge, 2));
        p.setBrush(fill);
        p.drawRect(zoneRect(m_zone).adjusted(1, 1, -1, -1));
    }

private:
    Zone zoneAt(const QPoint &p) const
    {
        const qreal fx = qreal(p.x()) / qMax(1, width());
        const qreal fy = qreal(p.y()) / qMax(1, height());
        if (p.y() < 34) // the strip with the tabs always means "into this group"
            return Center;
        if (fx < 0.28)
            return Left;
        if (fx > 0.72)
            return Right;
        if (fy < 0.3)
            return Top;
        if (fy > 0.7)
            return Bottom;
        return Center;
    }
    QRect zoneRect(Zone z) const
    {
        const int w = width(), h = height();
        switch (z) {
        case Left: return QRect(0, 0, w / 2, h);
        case Right: return QRect(w - w / 2, 0, w / 2, h);
        case Top: return QRect(0, 0, w, h / 2);
        case Bottom: return QRect(0, h - h / 2, w, h / 2);
        default: return rect();
        }
    }

    EditorGroup *m_group;
    Zone m_zone = Center;
};

// Paints over the group without taking mouse events.
class EditorGroup::Marker : public QWidget
{
public:
    explicit Marker(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, qOverload<>(&QWidget::update));
        hide();
    }
    bool active = false;

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Theme t = Theme::byName(SettingsManager::instance().theme());
        QPainter p(this);
        if (active) {
            p.fillRect(QRect(0, 0, width(), 3), t.accent);
        } else {
            QColor dim = t.frame;
            dim.setAlpha(t.dark ? 90 : 70);
            p.fillRect(rect(), dim);
        }
    }
};

EditorGroup::EditorGroup(QWidget *parent)
    : QWidget(parent)
{
    auto *bar = new GroupTabBar;
    bar->setObjectName(QStringLiteral("editorTabs")); // its shapes are painted by GroupTabBar (Theme.cpp)
    m_tabs = new GroupTabs(bar, this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    bar->setMovable(true);
    bar->setExpanding(false);
    bar->setElideMode(Qt::ElideRight);
    bar->setUsesScrollButtons(true);
    connect(bar, &GroupTabBar::dragOut, this, &EditorGroup::tabDragStarted);
    connect(bar, &GroupTabBar::contextRequested, this, &EditorGroup::tabContextMenuRequested);

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_tabs);

    m_marker = new Marker(this);
    m_overlay = new Overlay(this);
}

void EditorGroup::setActiveMarker(bool multipleGroups, bool active)
{
    m_marker->active = active;
    m_marker->setGeometry(rect());
    m_marker->setVisible(multipleGroups);
    m_marker->raise();
    m_marker->update();
    if (m_overlay->isVisible())
        m_overlay->raise();
}

void EditorGroup::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    m_marker->setGeometry(rect());
}

void EditorGroup::setDragActive(bool active)
{
    m_overlay->setGeometry(rect());
    m_overlay->setVisible(active);
    if (active)
        m_overlay->raise();
}

QString EditorGroup::mimeType()
{
    return QStringLiteral("application/x-qode-tab");
}

#include "EditorGroup.moc"
