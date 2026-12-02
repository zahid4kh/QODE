#pragma once

#include <QSizeF>
#include <QString>
#include <QStringList>

// SVG to an Android VectorDrawable (Qt Core), for importing icons. The SVG's viewBox becomes the viewport; paths keep
// their path data (VectorDrawable reads the same syntax), rect / circle / ellipse / line / polyline / polygon become path
// data, <g> and transforms become nested <group>s (translate, scale, rotate, and matrices without skew), and fill /
// stroke / opacity / fill-rule / line caps and joins carry over, from attributes or style="…". Linear and radial
// gradients become aapt:attr gradients. What VectorDrawable cannot hold (text, images, filters, masks, patterns, <use>,
// skews, CSS classes) is left out and listed in `warnings`.
namespace SvgToVector {

// The size the SVG asks for (width / height, else the viewBox), in CSS pixels; invalid when there is none.
QSizeF naturalSize(const QString &svg);
// The VectorDrawable XML at `widthDp` × `heightDp`; empty with `error` set when the text is not an SVG.
QString convert(const QString &svg, double widthDp, double heightDp, QStringList *warnings, QString *error);

} // namespace SvgToVector
