#include "Application.h"

#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QPainter>
#include <QPixmap>
#include <QStyle>
#include <QTransform>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QGridLayout>
#include <QLayout>
#include <QTabWidget>
#include <QRegularExpression>
#include <functional>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QMenu>
#include <QMenuBar>
#include <QTabBar>
#include <QFont>
#include <QFontDatabase>
#include <QIcon>
#include <QPalette>
#include <QStyleFactory>
#include <QStyledItemDelegate>
#include <QScreen>
#include <QTimer>
#include <QTreeView>

namespace {
constexpr double kBaseFontSize = 9.5;
}

Application::Application(int &argc, char **argv)
    : QApplication(argc, argv)
{
    setApplicationName(QStringLiteral("QODE"));
    setOrganizationName(QStringLiteral("QODE-AGENTIC"));
    setApplicationVersion(QStringLiteral(QODE_VERSION));
    setDesktopFileName(QStringLiteral("qode"));
    QIcon appIcon;
    for (int size : {16, 32, 48, 64, 128, 256, 512})
        appIcon.addFile(QStringLiteral(":/icons/qode-%1.png").arg(size), QSize(size, size));
    setWindowIcon(appIcon);
    setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    // Bundled fonts: Plus Jakarta Sans for the UI, JetBrains Mono for code (see SettingsManager::editorFont).
    const QStringList fonts = QDir(QStringLiteral(":/fonts")).entryList({QStringLiteral("*.ttf")});
    for (const QString &f : fonts)
        QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/") + f);
    QFont ui(QStringLiteral("Plus Jakarta Sans"));
    ui.setPointSizeF(kBaseFontSize);
    setFont(ui);
    m_zoom = SettingsManager::instance().uiZoom() / 100.0;
    ui.setPointSizeF(kBaseFontSize * m_zoom);
    setFont(ui);

    installEventFilter(this); // app-wide: gives clickable widgets a hand cursor (see eventFilter)
    applyTheme(SettingsManager::instance().theme());
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, &Application::applyTheme);
    connect(&SettingsManager::instance(), &SettingsManager::editorSettingsChanged, this, &Application::applyZoom);
    connect(&SettingsManager::instance(), &SettingsManager::projectSettingsChanged, this, &Application::applyZoom);
}

namespace {
// Every size a widget has "from the program" is remembered together with the value we last wrote, so a
// later change made by the program itself (a new fixed height, a new style sheet) becomes the new base.
template<typename T, typename Scale>
void track(QWidget *w, const char *name, const T &current, Scale scale, const std::function<void(const T &)> &apply)
{
    const QByteArray baseKey = QByteArray("_zb_") + name, doneKey = QByteArray("_zd_") + name;
    QVariant base = w->property(baseKey.constData());
    const QVariant done = w->property(doneKey.constData());
    if (!base.isValid() || !done.isValid() || done.value<T>() != current)
        base = QVariant::fromValue(current);
    const T target = scale(base.value<T>());
    w->setProperty(baseKey.constData(), base);
    w->setProperty(doneKey.constData(), QVariant::fromValue(target));
    if (target != current)
        apply(target);
}
}

QString Application::scaled(const QString &sheet) const
{
    if (qFuzzyCompare(m_zoom, 1.0) || sheet.isEmpty())
        return sheet;
    static const QRegularExpression re(QStringLiteral("(\\d+(?:\\.\\d+)?)(px|pt)\\b"));
    QString out;
    qsizetype last = 0;
    for (auto it = re.globalMatch(sheet); it.hasNext();) {
        const auto m = it.next();
        out += sheet.mid(last, m.capturedStart() - last);
        const double v = m.captured(1).toDouble() * m_zoom;
        out += (m.captured(2) == QLatin1String("px") ? QString::number(qRound(v)) : QString::number(v, 'f', 1)) + m.captured(2);
        last = m.capturedEnd();
    }
    return out + sheet.mid(last);
}

void Application::scaleWidget(QWidget *w, double fontRatio)
{
    if (w->inherits("QTipLabel") || w->window()->property("qodeNoZoom").toBool())
        return;
    auto sc = [this](int v) { return qRound(v * m_zoom); };
    // style sheet
    {
        const QString cur = w->styleSheet();
        QString base = w->property("_zb_sheet").toString();
        if (cur != w->property("_zd_sheet").toString() || !w->property("_zd_sheet").isValid())
            base = cur;
        const QString target = scaled(base);
        w->setProperty("_zb_sheet", base);
        w->setProperty("_zd_sheet", target);
        if (target != cur)
            w->setStyleSheet(target);
    }
    // Fonts set explicitly are always derived from the application font or SettingsManager::editorFont(),
    // both already at the current zoom, so a new widget's font is left alone (scaling it here zoomed an
    // editor opened at 130% to 169%). On a zoom change they move by the ratio of the new zoom to the old.
    if (fontRatio != 1.0 && w->testAttribute(Qt::WA_SetFont) && w->font().pointSizeF() > 0) {
        QFont f = w->font();
        f.setPointSizeF(f.pointSizeF() * fontRatio);
        w->setFont(f);
    }
    if (!w->isWindow() && !w->property("qodeZoomed").toBool()) {
        const QSize mn = w->minimumSize(), mx = w->maximumSize();
        auto big = [](int v) { return v >= QWIDGETSIZE_MAX; };
        track<QSize>(w, "min", mn, [&](const QSize &s) { return QSize(sc(s.width()), sc(s.height())); }, [w](const QSize &s) { w->setMinimumSize(s); });
        track<QSize>(w, "max", mx, [&](const QSize &s) { return QSize(big(s.width()) ? s.width() : sc(s.width()), big(s.height()) ? s.height() : sc(s.height())); },
                     [w](const QSize &s) { w->setMaximumSize(s); });
    }
    QVariant icon = w->property("iconSize");
    if (qobject_cast<QAbstractItemView *>(w) && icon.toSize().isEmpty())
        icon = QSize(16, 16); // the style's default for item views
    if (icon.metaType() == QMetaType::fromType<QSize>() && icon.toSize().isValid() && !w->inherits("QMenu") && !qobject_cast<QTabWidget *>(w)) // QTabWidget::iconSize is its tab bar's: scaling both compounded
        track<QSize>(w, "icon", icon.toSize(), [&](const QSize &s) { return QSize(sc(s.width()), sc(s.height())); }, [w](const QSize &s) { w->setProperty("iconSize", s); });
    if (QLayout *l = w->layout()) {
        track<QMargins>(w, "margins", l->contentsMargins(), [&](const QMargins &m) { return QMargins(sc(m.left()), sc(m.top()), sc(m.right()), sc(m.bottom())); },
                        [l](const QMargins &m) { l->setContentsMargins(m); });
        if (l->spacing() >= 0 && !qobject_cast<QGridLayout *>(l))
            track<int>(w, "spacing", l->spacing(), sc, [l](const int &v) { l->setSpacing(v); });
    }
}

void Application::applyZoom()
{
    const double z = SettingsManager::instance().uiZoom() / 100.0;
    if (qFuzzyCompare(z, m_zoom))
        return;
    const double ratio = z / m_zoom;
    m_zoom = z;
    QFont f = font();
    f.setPointSizeF(kBaseFontSize * m_zoom);
    // The font goes in before the style sheet as well: re-polishing for the new sheet gives every styled widget
    // the application font of that moment, so with the font set only afterwards the explorer, menu bar and
    // labels kept the previous zoom's size (230% after a reset to 100%). Again after, see applyTheme.
    setFont(f);
    setStyleSheet(scaled(fullStyleSheet(Theme::byName(SettingsManager::instance().theme()))));
    setFont(f);
    const auto widgets = allWidgets();
    for (QWidget *w : widgets)
        scaleWidget(w, ratio);
    for (QWidget *w : widgets) { // wrapped labels and size hints must be recomputed for the new metrics
        if (w->layout())
            w->layout()->invalidate();
        w->updateGeometry();
        if (auto *v = qobject_cast<QAbstractItemView *>(w))
            v->doItemsLayout();
    }
}

// Buttons, tabs and combo boxes get the pointing-hand cursor when they are first polished, unless a
// widget already chose its own cursor.
bool Application::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::StyleChange && watched->isWidgetType() && !qFuzzyCompare(m_zoom, 1.0)) {
        auto *w = static_cast<QWidget *>(watched);
        if (w->styleSheet() != w->property("_zd_sheet").toString())
            scaleWidget(w);
    }
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest) {
        if (auto *dialog = qobject_cast<QDialog *>(watched); dialog && dialog->isVisible())
            fitWrappedText(dialog);
    }
    if (event->type() == QEvent::Polish && watched->isWidgetType()) {
        auto *w = static_cast<QWidget *>(watched);
        if (qstrcmp(w->metaObject()->className(), "CloseButton") == 0) // QTabBar's close button: sized by the zoomed style sheet (Theme)
            w->setProperty("qodeZoomed", true);
        if (!qFuzzyCompare(m_zoom, 1.0))
            scaleWidget(w);
        if (qstrcmp(w->metaObject()->className(), "QTipLabel") == 0) { // tooltip window: transparent corners so the stylesheet's radius shows
            w->setWindowFlags(w->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
            w->setAttribute(Qt::WA_TranslucentBackground);
            return QApplication::eventFilter(watched, event);
        }
        if (qobject_cast<QMenu *>(w) && !w->testAttribute(Qt::WA_TranslucentBackground)) { // every menu: transparent corners so the stylesheet's border radius shows
            w->setWindowFlags(w->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
            w->setAttribute(Qt::WA_TranslucentBackground);
        }
        if (auto *box = qobject_cast<QComboBox *>(w); box && qobject_cast<QDialog *>(w->window()))
            roundComboPopup(box);
        if (qobject_cast<QDialog *>(w) && w->isWindow()) { // before the layout sets its own minimum: see fitWrappedText
            roomyMargins(static_cast<QDialog *>(w));
            w->setProperty("qodeMinHeight", w->minimumHeight());
        }
        // A dialog's tree or list measures its rows when it is filled, in the constructor, before the dialog's
        // rules apply: its rows kept the old height (no min-height, no ::item padding) until the next refill.
        if (auto *view = qobject_cast<QAbstractItemView *>(w); view && qobject_cast<QDialog *>(w->window()))
            QTimer::singleShot(0, view, [view] { view->doItemsLayout(); });
        const bool clickable = qobject_cast<QAbstractButton *>(w) || qobject_cast<QTabBar *>(w) || qobject_cast<QComboBox *>(w) ||
                               qobject_cast<QMenuBar *>(w);
        if (clickable && !w->testAttribute(Qt::WA_SetCursor))
            w->setCursor(Qt::PointingHandCursor);
    }
    return QApplication::eventFilter(watched, event);
}

// A dialog whose layout kept the style's margins (about 9 px) had its buttons and text against the window's edges:
// they get 18 / 16 px, and rows at least 10 px apart. Margins a dialog chose itself are kept.
void Application::roomyMargins(QDialog *dialog)
{
    QLayout *l = dialog->layout();
    if (!l || dialog->property("qodeRoomy").toBool())
        return;
    dialog->setProperty("qodeRoomy", true);
    QStyle *style = dialog->style();
    const QMargins m = l->contentsMargins();
    if (m.left() != style->pixelMetric(QStyle::PM_LayoutLeftMargin, nullptr, dialog) ||
        m.top() != style->pixelMetric(QStyle::PM_LayoutTopMargin, nullptr, dialog))
        return;
    l->setContentsMargins(18, 16, 18, 16);
    if (l->spacing() >= 0 && l->spacing() < 10)
        l->setSpacing(10);
}

// A style-sheet combo box loses its arrow: a recoloured chevron, as a file (a style sheet cannot recolour an SVG), in
// QODE's cache.
QString Application::chevronFile(const QColor &color, bool up)
{
    const QString dir = AppPaths::cache(QStringLiteral("ui"));
    const QString file = dir + QStringLiteral("/chevron-%1%2.png").arg(up ? QStringLiteral("up-") : QString(), color.name().mid(1));
    if (!QFileInfo::exists(file) && QDir().mkpath(dir)) {
        QPixmap pm = Icons::pixmap(QStringLiteral(":/new-icons/chevron-down.svg"), color, 12, 2.0);
        if (up)
            pm = pm.transformed(QTransform().rotate(180));
        pm.save(file);
    }
    return file;
}

// The tick of a checked check box, in the same cache.
QString Application::checkFile(const QColor &color)
{
    const QString dir = AppPaths::cache(QStringLiteral("ui"));
    const QString file = dir + QStringLiteral("/tick-%1.png").arg(color.name().mid(1));
    if (!QFileInfo::exists(file) && QDir().mkpath(dir)) {
        // Drawn rather than taken from check.svg: its 2 px stroke is a hairline at 12 px. Drawn at 24 px, the
        // indicator scales it down by half.
        QPixmap pm(24, 24);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(color, 3.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF({QPointF(5, 12.5), QPointF(10, 17.5), QPointF(19.5, 7)}));
        p.end();
        pm.save(file);
    }
    return file;
}

// A dialog's combo box: its drop-down list gets transparent window corners, so the style sheet's rounded border shows,
// and a delegate that honours the ::item rules (the default one draws menu items and ignores them). A delegate the
// code set itself is kept.
void Application::roundComboPopup(QComboBox *box)
{
    if (box->property("qodeRoundPopup").toBool())
        return;
    box->setProperty("qodeRoundPopup", true);
    if (qstrcmp(box->itemDelegate()->metaObject()->className(), "QComboMenuDelegate") == 0)
        box->setItemDelegate(new QStyledItemDelegate(box));
    QWidget *popup = box->view()->window();
    if (popup == box->window())
        return;
    popup->setWindowFlags(popup->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    popup->setAttribute(Qt::WA_TranslucentBackground);
}

// Qt gives a window the minimum height of its layout at the layout's preferred width: made narrower, a dialog's
// word-wrapped labels take more lines and were drawn over the list or buttons below them. The minimum height now
// follows the width, and the content (a warning line shown later), never below the minimum the dialog set itself
// (kept in "qodeMinHeight" when it is polished).
void Application::fitWrappedText(QDialog *dialog)
{
    QLayout *l = dialog->layout();
    if (!dialog->isWindow() || !l || !l->hasHeightForWidth() || dialog->property("qodeFitting").toBool())
        return;
    if (l->sizeConstraint() == QLayout::SetFixedSize || dialog->maximumHeight() < QWIDGETSIZE_MAX) // sized by the dialog itself
        return;
    int need = qMax(dialog->property("qodeMinHeight").toInt(), l->totalMinimumHeightForWidth(dialog->width()));
    if (QScreen *screen = dialog->screen()) // never taller than the screen: the title bar must stay reachable
        need = qMin(need, screen->availableGeometry().height() - 60);
    if (need == dialog->minimumHeight())
        return;
    dialog->setProperty("qodeFitting", true);
    dialog->setMinimumHeight(need);
    if (dialog->height() < need)
        dialog->resize(dialog->width(), need);
    dialog->setProperty("qodeFitting", false);
}

// The app-wide sheet plus the dialogs' rules; applyTheme and applyZoom must set the same one.
QString Application::fullStyleSheet(const Theme &t)
{
    return t.styleSheet() + t.dialogStyleSheet(chevronFile(t.textMuted), chevronFile(t.textMuted, true), checkFile(t.onAccent()));
}

void Application::applyTheme(const QString &name)
{
    const Theme t = Theme::byName(name);
    Platform::setDarkTheme(t.dark); // Windows: dark or light title bars; first, as it makes Qt refresh its theme
    QPalette p;
    p.setColor(QPalette::Window, t.window);
    p.setColor(QPalette::WindowText, t.editorFg);
    p.setColor(QPalette::Base, t.editorBg);
    p.setColor(QPalette::AlternateBase, t.panel);
    p.setColor(QPalette::Text, t.editorFg);
    p.setColor(QPalette::Button, t.panel);
    p.setColor(QPalette::ButtonText, t.editorFg);
    p.setColor(QPalette::ToolTipBase, t.panel);
    p.setColor(QPalette::ToolTipText, t.editorFg);
    p.setColor(QPalette::Highlight, t.selection);
    p.setColor(QPalette::HighlightedText, t.editorFg);
    p.setColor(QPalette::PlaceholderText, t.textMuted);
    p.setColor(QPalette::Disabled, QPalette::Text, t.textMuted);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, t.textMuted);
    setPalette(p);
    setStyleSheet(scaled(fullStyleSheet(t)));
    // Since Qt 6.11 a new style sheet refills the per-class fonts (QLabel, QMenuBar, ...) with the desktop
    // font from the platform theme; setting the app font again clears them.
    setFont(font());
}
