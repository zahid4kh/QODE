#include "android/ResourcePreview.h"

#include "filesystem/FileManager.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QXmlStreamReader>

#include <cmath>

namespace ResourcePreview {

namespace {

const QString kAndroidNs = QStringLiteral("http://schemas.android.com/apk/res/android");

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

// `image` scaled to fill `size` exactly (layers of an adaptive icon, a layer list).
QImage stretched(const QImage &image, const QSize &size)
{
    if (image.isNull())
        return {};
    return image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QImage renderSvg(const QString &svg, const QSize &size, bool fill = false)
{
    QByteArray bytes = svg.toUtf8();
    QBuffer buf(&bytes);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf, "svg");
    QSize natural = reader.size();
    if (!natural.isValid() || natural.isEmpty())
        natural = size;
    reader.setScaledSize(fill ? size : natural.scaled(size, Qt::KeepAspectRatio));
    const QImage img = reader.read();
    return fill ? stretched(img, size) : fitted(img, size);
}

// "16dp", "8px", "2sp" → the number (units are not converted: callers scale dp to the picture).
double dimension(const QString &value, double fallback = 0)
{
    QString v = value.trimmed();
    int end = 0;
    while (end < v.size() && (v.at(end).isDigit() || v.at(end) == QLatin1Char('.') || v.at(end) == QLatin1Char('-')))
        ++end;
    bool ok = false;
    const double d = v.left(end).toDouble(&ok);
    return ok ? d : fallback;
}

QString attr(const QXmlStreamReader &r, const char *name)
{
    QString v = r.attributes().value(kAndroidNs, QLatin1String(name)).toString();
    if (v.isEmpty()) // files without the namespace declared, or written with another prefix
        for (const QXmlStreamAttribute &a : r.attributes())
            if (a.name() == QLatin1String(name))
                return a.value().toString();
    return v;
}

struct Context {
    const QList<AndroidResources::Item> &items;
    int depth = 0;
};

QImage renderFile(const QString &file, Context &c, const QSize &size, bool fill);

// The file of @drawable/x or @mipmap/x: a vector or other XML first, else the densest bitmap.
QString drawableFile(const QList<AndroidResources::Item> &items, const QString &ref)
{
    if (!ref.startsWith(QLatin1Char('@')) || ref.startsWith(QLatin1String("@android:")))
        return {};
    const QString type = ref.mid(1).section(QLatin1Char('/'), 0, 0);
    const QString name = ref.section(QLatin1Char('/'), 1);
    if (type != QLatin1String("drawable") && type != QLatin1String("mipmap"))
        return {};
    static const QStringList order{QStringLiteral("xxxhdpi"), QStringLiteral("xxhdpi"), QStringLiteral("xhdpi"), QStringLiteral("hdpi"),
                                   QStringLiteral("mdpi"), QStringLiteral("ldpi")};
    QString best;
    int bestRank = 1000;
    for (const AndroidResources::Item &i : AndroidResources::find(items, type, name)) {
        if (i.folder.startsWith(QLatin1String("values")))
            continue;
        const QStringList parts = i.folder.split(QLatin1Char('-'));
        if (parts.contains(QLatin1String("night")))
            continue;
        int rank = 500;
        if (i.file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
            rank = 0;
        else
            for (int n = 0; n < order.size(); ++n)
                if (parts.contains(order[n]))
                    rank = n + 1;
        if (rank < bestRank) {
            bestRank = rank;
            best = i.file;
        }
    }
    return best;
}

// A drawable reference or a colour: drawn into `size`.
QImage renderRef(const QString &ref, Context &c, const QSize &size, bool fill)
{
    if (ref.isEmpty())
        return {};
    const QColor color = AndroidResources::resolveColor(c.items, ref);
    if (color.isValid()) {
        QImage out(size, QImage::Format_ARGB32_Premultiplied);
        out.fill(color);
        return out;
    }
    const QString file = drawableFile(c.items, ref);
    return file.isEmpty() ? QImage() : renderFile(file, c, size, fill);
}

// <shape>: rectangle (corners), oval, line, ring drawn with its solid / gradient fill and stroke.
QImage renderShape(const QString &text, Context &c, const QSize &size)
{
    QXmlStreamReader r(text);
    QString shape = QStringLiteral("rectangle");
    QColor solid, strokeColor, start, center, end;
    double strokeWidth = 0, radius = 0, angle = 0, sizeW = 0, sizeH = 0, gradientRadius = 0;
    QString gradientType;
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        const QString tag = r.name().toString();
        if (tag == QLatin1String("shape")) {
            if (!attr(r, "shape").isEmpty())
                shape = attr(r, "shape");
        } else if (tag == QLatin1String("solid")) {
            solid = AndroidResources::resolveColor(c.items, attr(r, "color"));
        } else if (tag == QLatin1String("stroke")) {
            strokeColor = AndroidResources::resolveColor(c.items, attr(r, "color"));
            strokeWidth = dimension(attr(r, "width"), 1);
        } else if (tag == QLatin1String("corners")) {
            radius = dimension(attr(r, "radius"));
            if (radius == 0)
                radius = dimension(attr(r, "topLeftRadius"));
        } else if (tag == QLatin1String("gradient")) {
            start = AndroidResources::resolveColor(c.items, attr(r, "startColor"));
            center = AndroidResources::resolveColor(c.items, attr(r, "centerColor"));
            end = AndroidResources::resolveColor(c.items, attr(r, "endColor"));
            angle = dimension(attr(r, "angle"));
            gradientType = attr(r, "type");
            gradientRadius = dimension(attr(r, "gradientRadius"));
        } else if (tag == QLatin1String("size")) {
            sizeW = dimension(attr(r, "width"));
            sizeH = dimension(attr(r, "height"));
        }
    }
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    // dp → pixels: the shape's own size if it has one, else as if it were 48dp.
    const double scale = size.width() / qMax(48.0, qMax(sizeW, sizeH));
    const QRectF rect = QRectF(QPointF(0, 0), QSizeF(size)).adjusted(strokeWidth * scale / 2, strokeWidth * scale / 2, -strokeWidth * scale / 2,
                                                                       -strokeWidth * scale / 2);
    QBrush brush = solid.isValid() ? QBrush(solid) : QBrush(Qt::NoBrush);
    if (start.isValid() && end.isValid()) {
        QGradientStops stops{{0, start}, {1, end}};
        if (center.isValid())
            stops.insert(1, {0.5, center});
        if (gradientType == QLatin1String("radial")) {
            QRadialGradient g(rect.center(), gradientRadius > 0 ? gradientRadius * scale : rect.width() / 2);
            g.setStops(stops);
            brush = QBrush(g);
        } else {
            const double a = angle * M_PI / 180.0; // 0 = left to right, 90 = bottom to top
            const QPointF dir(std::cos(a) * rect.width() / 2, -std::sin(a) * rect.height() / 2);
            QLinearGradient g(rect.center() - dir, rect.center() + dir);
            g.setStops(stops);
            brush = QBrush(g);
        }
    }
    p.setBrush(brush);
    p.setPen(strokeColor.isValid() && strokeWidth > 0 ? QPen(strokeColor, strokeWidth * scale) : QPen(Qt::NoPen));
    if (shape == QLatin1String("oval"))
        p.drawEllipse(rect);
    else if (shape == QLatin1String("line"))
        p.drawLine(QPointF(rect.left(), rect.center().y()), QPointF(rect.right(), rect.center().y()));
    else if (shape == QLatin1String("ring"))
        p.drawEllipse(rect);
    else
        p.drawRoundedRect(rect, radius * scale, radius * scale);
    return out;
}

// An adaptive icon: background and foreground on the 108dp canvas, cropped to the 72dp the launcher shows and masked.
QImage renderAdaptive(const QString &text, Context &c, const QSize &size, const QString &mask)
{
    QXmlStreamReader r(text);
    QString background, foreground;
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        if (r.name() == QLatin1String("background"))
            background = attr(r, "drawable");
        else if (r.name() == QLatin1String("foreground"))
            foreground = attr(r, "drawable");
    }
    const int edge = qMin(size.width(), size.height());
    const QSize layer(qRound(edge * 1.5), qRound(edge * 1.5)); // 108 / 72
    QImage canvas(layer, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    {
        QPainter p(&canvas);
        const QImage bg = renderRef(background, c, layer, true);
        if (!bg.isNull())
            p.drawImage(0, 0, bg);
        const QImage fg = renderRef(foreground, c, layer, true);
        if (!fg.isNull())
            p.drawImage(0, 0, fg);
    }
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF target((size.width() - edge) / 2.0, (size.height() - edge) / 2.0, edge, edge);
    QPainterPath path;
    if (mask == QLatin1String("square"))
        path.addRect(target);
    else if (mask == QLatin1String("rounded"))
        path.addRoundedRect(target, edge * 0.18, edge * 0.18);
    else if (mask == QLatin1String("squircle")) {
        path.addRoundedRect(target, edge * 0.36, edge * 0.36);
    } else
        path.addEllipse(target);
    p.setClipPath(path);
    p.drawImage(target.topLeft() - QPointF((layer.width() - edge) / 2.0, (layer.height() - edge) / 2.0), canvas);
    return out;
}

// layer-list, inset, selector, level-list, bitmap, animated-vector, transition: the drawables they point at.
QImage renderWrapper(const QString &root, const QString &text, Context &c, const QSize &size)
{
    QXmlStreamReader r(text);
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    bool drew = false;
    const double scale = size.width() / 48.0;
    QString lastStateless; // selector: the item without states is the default one
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        const QString tag = r.name().toString();
        QString ref = tag == QLatin1String("bitmap") || tag == QLatin1String("nine-patch") ? attr(r, "src") : attr(r, "drawable");
        if (ref.isEmpty())
            continue;
        if (root == QLatin1String("selector") || root == QLatin1String("level-list")) {
            bool stateful = false;
            for (const QXmlStreamAttribute &a : r.attributes())
                stateful = stateful || a.name().startsWith(QLatin1String("state_"));
            if (!stateful)
                lastStateless = ref;
            else if (lastStateless.isEmpty() && !drew) {
                lastStateless = ref; // the first one, until a stateless one comes
                drew = true;
            }
            continue;
        }
        QRectF area(QPointF(0, 0), QSizeF(size));
        if (tag == QLatin1String("item") || tag == QLatin1String("inset")) {
            const double inset = dimension(attr(r, "inset"));
            area.adjust((dimension(attr(r, tag == QLatin1String("inset") ? "insetLeft" : "left")) + inset) * scale,
                        (dimension(attr(r, tag == QLatin1String("inset") ? "insetTop" : "top")) + inset) * scale,
                        -(dimension(attr(r, tag == QLatin1String("inset") ? "insetRight" : "right")) + inset) * scale,
                        -(dimension(attr(r, tag == QLatin1String("inset") ? "insetBottom" : "bottom")) + inset) * scale);
        }
        const QSize s = area.size().toSize().expandedTo(QSize(1, 1));
        const QImage img = renderRef(ref, c, s, root == QLatin1String("layer-list"));
        if (!img.isNull()) {
            p.drawImage(area.topLeft(), img);
            drew = true;
        }
        if (root != QLatin1String("layer-list"))
            break; // one drawable is enough for the others
    }
    if ((root == QLatin1String("selector") || root == QLatin1String("level-list")) && !lastStateless.isEmpty()) {
        const QImage img = renderRef(lastStateless, c, size, false);
        if (!img.isNull()) {
            p.drawImage(0, 0, img);
            return out;
        }
        return {};
    }
    return drew ? out : QImage();
}

QImage renderFile(const QString &file, Context &c, const QSize &size, bool fill)
{
    if (++c.depth > 8) { // references going round in circles
        --c.depth;
        return {};
    }
    QImage out;
    if (!file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive)) {
        QImageReader reader(file);
        reader.setAutoTransform(true);
        const QSize natural = reader.size();
        if (natural.isValid() && !natural.isEmpty() && (natural.width() > size.width() || natural.height() > size.height()))
            reader.setScaledSize(fill ? size : natural.scaled(size, Qt::KeepAspectRatio));
        const QImage img = reader.read();
        out = fill ? stretched(img, size) : fitted(img, size);
    } else {
        QString text;
        if (FileManager::readText(file, &text)) {
            const QString root = rootElement(text);
            if (root == QLatin1String("vector")) {
                const QString svg = AndroidResources::vectorToSvg(text, [&c](const QString &v) { return AndroidResources::resolveColor(c.items, v); });
                if (!svg.isEmpty())
                    out = renderSvg(svg, size, fill);
            } else if (root == QLatin1String("adaptive-icon")) {
                out = renderAdaptive(text, c, size, QStringLiteral("circle"));
            } else if (root == QLatin1String("shape")) {
                out = renderShape(text, c, size);
            } else {
                static const QStringList wrappers{QStringLiteral("layer-list"),      QStringLiteral("inset"),     QStringLiteral("selector"),
                                                  QStringLiteral("level-list"),      QStringLiteral("bitmap"),    QStringLiteral("nine-patch"),
                                                  QStringLiteral("animated-vector"), QStringLiteral("transition"), QStringLiteral("ripple"),
                                                  QStringLiteral("animated-selector"), QStringLiteral("rotate"),  QStringLiteral("scale"),
                                                  QStringLiteral("clip")};
                if (wrappers.contains(root))
                    out = renderWrapper(root, text, c, size);
            }
        }
    }
    --c.depth;
    return out;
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
    Context c{items};
    return renderFile(file, c, size, false);
}

QImage renderAdaptiveIcon(const QString &file, const QList<AndroidResources::Item> &items, const QSize &size, const QString &mask)
{
    QString text;
    if (!FileManager::readText(file, &text) || rootElement(text) != QLatin1String("adaptive-icon"))
        return {};
    Context c{items};
    return renderAdaptive(text, c, size, mask);
}

QString describe(const QString &file)
{
    if (file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive)) {
        QString text;
        if (!FileManager::readText(file, &text))
            return {};
        QXmlStreamReader r(text);
        while (!r.atEnd()) {
            r.readNext();
            if (!r.isStartElement())
                continue;
            if (r.name() == QLatin1String("vector"))
                return QStringLiteral("vector · %1 × %2").arg(attr(r, "width"), attr(r, "height"));
            return r.name().toString();
        }
        return {};
    }
    const QImageReader reader(file);
    const QSize s = reader.size();
    const QString format = QString::fromLatin1(reader.format()).toUpper();
    return s.isValid() ? QStringLiteral("%1 · %2 × %3 px").arg(format.isEmpty() ? QFileInfo(file).suffix().toUpper() : format).arg(s.width()).arg(s.height())
                       : QFileInfo(file).suffix().toUpper();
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
    if (color.alpha() < 255)
        checkerboard(&p, QRect(QPoint(0, 0), size), qMax(2, size.width() / 4));
    p.fillRect(r, color);
    p.setClipping(false);
    p.setPen(QPen(QColor(128, 128, 128, 140), 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    return out;
}

void checkerboard(QPainter *p, const QRect &area, int cell)
{
    // The usual transparency pattern: light and mid grey, the same in every theme (it stands for "nothing here").
    const QColor light(0xee, 0xee, 0xee), dark(0xc8, 0xc8, 0xc8);
    for (int y = area.top(); y < area.bottom(); y += cell)
        for (int x = area.left(); x < area.right(); x += cell)
            p->fillRect(x, y, cell, cell, (((x - area.left()) / cell + (y - area.top()) / cell) % 2) ? dark : light);
}

} // namespace ResourcePreview
