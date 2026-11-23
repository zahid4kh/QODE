#pragma once

#include "android/AndroidResources.h"

#include <QImage>
#include <QSize>
#include <QString>

// Pictures of Android resources (Qt Gui): thumbnails in the resource browser and the drawable gallery.
namespace ResourcePreview {

// What a drawable / mipmap file is: "vector", "bitmap", "nine-patch", "adaptive-icon", "animated-vector", "shape",
// "selector", "layer-list", "inset", "ripple", "bitmap-xml", "level-list", "transition", "xml" (another root element).
QString kindOf(const QString &file);
// The file drawn into `size` (device pixels), its aspect ratio kept and centred; a null image when it cannot be drawn
// (a selector, a shape, a missing image plugin). `items` resolve @color/ and @drawable/ references.
QImage render(const QString &file, const QList<AndroidResources::Item> &items, const QSize &size);
// A rounded colour square with a checkerboard under transparent colours.
QImage swatch(const QColor &color, const QSize &size);

} // namespace ResourcePreview
