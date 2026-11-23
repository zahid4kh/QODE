#pragma once

#include <QString>

class QComboBox;
class QDialog;

// The look of the resource dialogs (drawable gallery, SVG / picture import, launcher icon, new resource): the theme's
// colours with rounder corners (8 px on fields and buttons, 12 px on lists and cards), more padding, a chevron on combo
// boxes and a rounded drop-down list that opens under the box. Object names it styles: "card" (QFrame, a raised panel),
// "dialogTitle", "sectionLabel" (small upper-case heading), "mutedLabel", "primaryBtn".
namespace ResourceDialogStyle {

// Sets the style sheet (again whenever the theme changes) and rounds the drop-down lists of the dialog's combo boxes.
// Call it at the end of the constructor, once the widgets exist.
void apply(QDialog *dialog);

// Transparent window corners for a combo box's drop-down list, so its rounded border shows, and an item delegate that
// honours the style sheet's item padding.
void roundPopup(QComboBox *box);

// Plain text (lines split at '\n') as rich text with roomier line spacing, for word-wrapped explanation labels.
QString spaced(const QString &text);

} // namespace ResourceDialogStyle
