#pragma once

#include <QString>

class QDialog;

// Extras for the resource dialogs (drawable gallery, SVG / picture import, launcher icon, new resource) on top of the
// rounded dialog look every dialog gets from Theme::dialogStyleSheet: object names "card" (QFrame, a raised panel),
// "dialogTitle", "sectionLabel" (small upper-case heading), "mutedLabel", "primaryBtn" (an accent-filled button that
// is not the default one), and roomier lists.
namespace ResourceDialogStyle {

// Sets the style sheet, again whenever the theme changes, and gives the dialog's top layout roomy margins (18 / 16 px)
// and spacing (at least 12 px), its form layouts 14 px between label and field. Call it at the end of the constructor.
void apply(QDialog *dialog);

// Plain text (lines split at '\n') as rich text with roomier line spacing, for word-wrapped explanation labels.
QString spaced(const QString &text);

} // namespace ResourceDialogStyle
