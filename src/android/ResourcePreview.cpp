#include "android/ResourcePreview.h"

#include "filesystem/FileManager.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QXmlStreamReader>

namespace ResourcePreview {

namespace {

QString rootElement(const QString &text)
{
    QXmlStreamReader r(text);
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement())
            return r.name().toString();
    }
    return {};
}

// `image` scaled into `size`, aspect kept, centred on a transparent canvas.
QImage fitted(const QImage &image, const QSize &size)
{
    if (image.isNull())
        return {};
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const QImage scaled = image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter p(&out);
    p.drawImage((size.width() - scaled.width()) / 2, (size.height() - scaled.height()) / 2, scaled);
    return out;
}

QImage renderSvg(const QString &svg, const QSize &size)
{
    QByteArray bytes = svg.toUtf8();
    QBuffer buf(&bytes);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf, "svg");
    QSize natural = reader.size();
    if (!natural.isValid() || natural.isEmpty())
        natural = size;
    reader.setScaledSize(natural.scaled(size, Qt::KeepAspectRatio));
    return fitted(reader.read(), size);
}

} // namespace

QString kindOf(const QString &file)
{
    const QString lower = file.toLower();
    if (lower.endsWith(QLatin1String(".9.png")))
        return QStringLiteral("nine-patch");
    if (!lower.endsWith(QLatin1String(".xml")))
        return QStringLiteral("bitmap");
    QString text;
    if (!FileManager::readText(file, &text))
        return QStringLiteral("xml");
    const QString root = rootElement(text);
    if (root == QLatin1String("bitmap"))
        return QStringLiteral("bitmap-xml");
    static const QStringList known{QStringLiteral("vector"),     QStringLiteral("adaptive-icon"), QStringLiteral("animated-vector"),
                                   QStringLiteral("shape"),      QStringLiteral("selector"),      QStringLiteral("layer-list"),
                                   QStringLiteral("inset"),      QStringLiteral("ripple"),        QStringLiteral("level-list"),
                                   QStringLiteral("transition")};
    return known.contains(root) ? root : QStringLiteral("xml");
}

QImage render(const QString &file, const QList<AndroidResources::Item> &items, const QSize &size)
{
    if (!file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive)) {
        QImageReader reader(file);
        reader.setAutoTransform(true);
        const QSize natural = reader.size();
        if (natural.isValid() && !natural.isEmpty() && (natural.width() > size.width() || natural.height() > size.height()))
            reader.setScaledSize(natural.scaled(size, Qt::KeepAspectRatio));
        return fitted(reader.read(), size);
    }
    QString text;
    if (!FileManager::readText(file, &text))
        return {};
    if (rootElement(text) != QLatin1String("vector"))
        return {};
    const QString svg = AndroidResources::vectorToSvg(text, [&items](const QString &v) { return AndroidResources::resolveColor(items, v); });
    return svg.isEmpty() ? QImage() : renderSvg(svg, size);
}

QImage swatch(const QColor &color, const QSize &size)
{
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(QPointF(0, 0), QSizeF(size)).adjusted(1, 1, -1, -1);
    const qreal radius = qMax<qreal>(2, size.width() / 5.0);
    QPainterPath path;
    path.addRoundedRect(r, radius, radius);
    p.setClipPath(path);
    if (color.alpha() < 255) { // checkerboard under a transparent colour
        const int cell = qMax(2, size.width() / 4);
        for (int y = 0; y < size.height(); y += cell)
            for (int x = 0; x < size.width(); x += cell)
                p.fillRect(x, y, cell, cell, ((x / cell + y / cell) % 2) ? QColor(0xcc, 0xcc, 0xcc) : QColor(Qt::white));
    }
    p.fillRect(r, color);
    p.setClipping(false);
    p.setPen(QPen(QColor(128, 128, 128, 140), 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    return out;
}

} // namespace ResourcePreview
