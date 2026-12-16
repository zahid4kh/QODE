#pragma once

#include <QPointer>
#include <QTabBar>
#include <QWidget>

class QPainter;
class QPainterPath;
struct Theme;

// A tab bar whose selected tab is one surface with the page below it: rounded top corners and bottom corners
// that curve outwards into the page, on a darker strip. Hovered tabs get a rounded pill, the others short
// dividers. Used by the editor groups and the Gradle / Maven panels; styled by the WaveTabBar rules in Theme.cpp,
// which leave the tabs' own backgrounds transparent and size the tabs. The labels (icon + text) and the close
// buttons are painted here, not by the style sheet, so the icon sits on the text's visual middle and the X is
// two crisp lines (Lucide's x) whatever the font.
class WaveTabBar : public QTabBar
{
    Q_OBJECT
public:
    explicit WaveTabBar(QWidget *parent = nullptr);

    static QPainterPath tabShape(const QRectF &tab, qreal barHeight);

    // The selected shape's top below the tab's top; the label is centred in what is left.
    static constexpr qreal kShapeInset = 4;
    // Label layout: padding left of the icon (and right of the text when there is no close button), icon to text,
    // text to close button, close button to the tab's right edge (part of the button: Qt places a tab button flush
    // with the tab's edge).
    static constexpr qreal kPadding = 16, kGap = 6, kButtonGap = 6, kButtonMargin = 8;

protected:
    bool event(QEvent *e) override;
    void tabInserted(int index) override;
    QSize tabSizeHint(int index) const override;
    void paintEvent(QPaintEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    QWidget *movingTab() const;
    void paintTabShapes();
    void paintLabels();
    void paintLabel(QPainter &p, const Theme &t, int index, const QRect &r, bool active) const;

    int m_hovered = -1;
    qreal m_grabOffset = 0; // pointer x minus the pressed tab's left edge
    QPointer<QWidget> m_moving; // Qt's moving-tab widget, filtered once
};
