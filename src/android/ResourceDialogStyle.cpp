#include "android/ResourceDialogStyle.h"

#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QDialog>
#include <QFormLayout>
#include <QLayout>

namespace {

void applySheet(QDialog *dialog)
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    const QColor strong = t.dark ? t.accent.lighter(115) : t.accent.darker(110);
    // %1 panel, %2 border, %3 accent, %4 muted text, %5 text on accent, %6 accent hovered
    dialog->setStyleSheet(QStringLiteral(R"(
QLabel#mutedLabel { color: %4; }
QLabel#dialogTitle { font-size: 13pt; font-weight: 700; }
QLabel#sectionLabel { color: %4; font-size: 8pt; font-weight: 600; letter-spacing: 1px; }
QFrame#card { background: %1; border: 1px solid %2; border-radius: 12px; }
QPushButton#primaryBtn { background: %3; color: %5; border-color: %3; font-weight: 600; }
QPushButton#primaryBtn:hover { background: %6; border-color: %6; }
QPushButton#primaryBtn:disabled { background: %1; color: %4; border-color: %2; font-weight: 400; }
QListWidget { border-radius: 12px; padding: 6px; }
QListWidget::item { border-radius: 8px; padding: 6px 8px; margin: 1px 0; }
QSplitter, QSplitter::handle { background: transparent; }
)")
                              .arg(t.panel.name(), t.border.name(), t.accent.name(), t.textMuted.name(), t.onAccent().name(), strong.name()));
}

} // namespace

namespace ResourceDialogStyle {

void apply(QDialog *dialog)
{
    // Room between the window's edges and its contents (the style's default, about 9 px, put buttons against the
    // edge), and between the rows.
    if (QLayout *l = dialog->layout()) {
        l->setContentsMargins(18, 16, 18, 16);
        if (l->spacing() < 12)
            l->setSpacing(12);
    }
    // Labels a little away from their fields.
    for (QFormLayout *form : dialog->findChildren<QFormLayout *>()) {
        form->setHorizontalSpacing(qMax(form->horizontalSpacing(), 14));
        form->setVerticalSpacing(qMax(form->verticalSpacing(), 10));
    }
    applySheet(dialog);
    QObject::connect(&SettingsManager::instance(), &SettingsManager::themeChanged, dialog, [dialog] { applySheet(dialog); });
}

QString spaced(const QString &text)
{
    return QStringLiteral("<div style=\"line-height: 140%;\">%1</div>").arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")));
}

} // namespace ResourceDialogStyle
