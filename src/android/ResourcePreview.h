#pragma once

#include "android/AndroidResources.h"

#include <QImage>
#include <QSize>
#include <QString>

class QPainter;

// Pictures of Android resources (Qt Gui): thumbnails in the resource browser and the drawable gallery.
namespace ResourcePreview {

// What a drawable / mipmap file is: "vector", "bitmap", "nine-patch", "adaptive-icon", "animated-vector", "shape",
// "selector", "layer-list", "inset", "ripple", "bitmap-xml", "level-list", "transition", "xml" (another root element).
QString kindOf(const QString &file);
// The file drawn into `size` (device pixels), its aspect ratio kept and centred; a null image when it cannot be drawn
// (a ripple without layers, a missing image plugin). Vectors, bitmaps, adaptive icons (circle mask), shapes (solid /
// gradient fill, stroke, corners), layer lists, insets, selectors and level lists (their default item), <bitmap> and
// animated vectors (their static vector). `items` resolve @color/, @drawable/ and @mipmap/ references.
QImage render(const QString &file, const QList<AndroidResources::Item> &items, const QSize &size);
// An adaptive icon's layers (background colour / drawable, foreground) on the 108dp canvas, cropped to the 72dp a
// launcher shows and masked: "circle", "squircle", "rounded", "square". Null when `file` is not an <adaptive-icon>.
QImage renderAdaptiveIcon(const QString &file, const QList<AndroidResources::Item> &items, const QSize &size, const QString &mask);
// One line about a drawable file: "vector · 24dp × 24dp", "PNG · 192 × 192 px", "shape" …
QString describe(const QString &file);
// A rounded colour square with a checkerboard under transparent colours.
QImage swatch(const QColor &color, const QSize &size);
// The transparency pattern behind pictures.
void checkerboard(QPainter *p, const QRect &area, int cell);

} // namespace ResourcePreview
