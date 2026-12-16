#pragma once

#include <QTabBar>

class QPainterPath;

// A tab bar whose selected tab is one surface with the page below it: rounded top corners and bottom corners
// that curve outwards into the page, on a darker strip. Hovered tabs get a rounded pill, the others short
// dividers. Used by the editor groups and the Gradle / Maven panels; styled by the WaveTabBar rules in Theme.cpp,
// which leave the tabs' own backgrounds transparent.
class WaveTabBar : public QTabBar
{
    Q_OBJECT
public:
    explicit WaveTabBar(QWidget *parent = nullptr);

    static QPainterPath tabShape(const QRectF &tab, qreal barHeight);

protected:
    bool event(QEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;

private:
    QWidget *movingTab() const;
    void paintTabShapes();

    int m_hovered = -1;
};
