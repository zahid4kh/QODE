#include "android/ResourceDialogStyle.h"

#include "platform/AppPaths.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QStyledItemDelegate>

namespace {

QString rgba(const QColor &c, int alpha)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}

// A style-sheet combo box loses its arrow: a recoloured chevron, as a file (the style sheet needs one) in QODE's cache.
// Same name scheme as the New Project dialog's, so both share the file.
QString chevronFile(const QColor &color)
{
    const QString dir = AppPaths::cache(QStringLiteral("ui"));
    const QString file = dir + QStringLiteral("/chevron-%1.png").arg(color.name().mid(1));
    if (!QFileInfo::exists(file) && QDir().mkpath(dir))
        Icons::pixmap(QStringLiteral(":/new-icons/chevron-down.svg"), color, 12, 2.0).save(file);
    return file;
}

void applySheet(QDialog *dialog)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    const QColor strong = t.dark ? t.accent.lighter(115) : t.accent.darker(110);
    // %1 window, %2 panel, %3 border, %4 accent, %5 selection, %6 muted text, %7 field background, %8 text,
    // %9 text on accent, %10 chevron file, %11 hover tint, %12 accent hovered
    dialog->setStyleSheet(QStringLiteral(R"(
QDialog { background: %1; }
QLabel { color: %8; background: transparent; }
QLabel#mutedLabel { color: %6; }
QLabel#dialogTitle { font-size: 13pt; font-weight: 700; }
QLabel#sectionLabel { color: %6; font-size: 8pt; font-weight: 600; letter-spacing: 1px; }
QFrame#card { background: %2; border: 1px solid %3; border-radius: 12px; }
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: %7; color: %8; border: 1px solid %3; border-radius: 8px; padding: 6px 10px; selection-background-color: %5; selection-color: %8; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QComboBox:on { border-color: %4; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover { border-color: %6; }
QComboBox { combobox-popup: 0; padding-right: 30px; }
QComboBox::drop-down { border: 0; width: 30px; subcontrol-origin: padding; subcontrol-position: center right; }
QComboBox::down-arrow { image: url("%10"); width: 12px; height: 12px; }
QComboBoxPrivateContainer { background: transparent; border: none; }
QComboBox QAbstractItemView { background: %2; color: %8; border: 1px solid %3; border-radius: 10px; padding: 5px; outline: 0; }
QComboBox QAbstractItemView::item { min-height: 30px; padding: 0 10px; border-radius: 6px; }
QComboBox QAbstractItemView::item:hover { background: %11; color: %8; }
QComboBox QAbstractItemView::item:selected { background: %4; color: %9; }
QPushButton { background: %2; color: %8; border: 1px solid %3; border-radius: 8px; padding: 7px 16px; }
QPushButton:hover { background: %11; border-color: %4; }
QPushButton:pressed { background: %5; }
QPushButton:disabled { background: %2; color: %6; border-color: %3; }
QPushButton:default, QPushButton#primaryBtn { background: %4; color: %9; border-color: %4; font-weight: 600; }
QPushButton:default:hover, QPushButton#primaryBtn:hover { background: %12; border-color: %12; }
QPushButton:default:disabled, QPushButton#primaryBtn:disabled { background: %2; color: %6; border-color: %3; font-weight: 400; }
QListWidget { background: %7; color: %8; border: 1px solid %3; border-radius: 12px; padding: 6px; outline: 0; }
QListWidget::item { border-radius: 8px; padding: 6px 8px; margin: 1px 0; }
QListWidget::item:hover { background: %11; }
QListWidget::item:selected { background: %5; color: %8; }
QCheckBox, QRadioButton { spacing: 8px; }
QSplitter::handle { background: transparent; }
QScrollArea { border: none; background: transparent; }
)")
                              .arg(t.window.name(), t.panel.name(), t.border.name(), t.accent.name(), t.selection.name(), t.textMuted.name(),
                                   t.editorBg.name(), t.editorFg.name(), t.onAccent().name())
                              .arg(chevronFile(t.textMuted), rgba(t.accent, 30), strong.name()));
}

} // namespace

namespace ResourceDialogStyle {

void apply(QDialog *dialog)
{
    applySheet(dialog);
    for (QComboBox *box : dialog->findChildren<QComboBox *>())
        roundPopup(box);
    QObject::connect(&SettingsManager::instance(), &SettingsManager::themeChanged, dialog, [dialog] { applySheet(dialog); });
}

void roundPopup(QComboBox *box)
{
    // The default combo delegate draws menu items and ignores ::item rules (padding, radius, hover).
    box->setItemDelegate(new QStyledItemDelegate(box));
    QWidget *popup = box->view()->window();
    popup->setWindowFlags(popup->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    popup->setAttribute(Qt::WA_TranslucentBackground);
}

QString spaced(const QString &text)
{
    return QStringLiteral("<div style=\"line-height: 140%;\">%1</div>").arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")));
}

} // namespace ResourceDialogStyle
