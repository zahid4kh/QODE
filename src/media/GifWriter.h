#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>

// Animated GIF encoding (Qt reads GIFs but cannot write them). Each frame gets its own palette of up to 255 colours by
// median cut; after the first, pixels that did not change are transparent and only the rectangle that changed is
// stored, which keeps screen recordings small. Loops forever. Thread-safe.
namespace GifWriter {

// `frames` all of one size; `delays` in hundredths of a second, one per frame.
QByteArray encode(const QList<QImage> &frames, const QList<int> &delays);

} // namespace GifWriter
