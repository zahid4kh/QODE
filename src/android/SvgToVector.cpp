#include "android/SvgToVector.h"

#include <QColor>
#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

#include <cmath>

namespace SvgToVector {

namespace {

QString num(double v)
{
    if (std::abs(v) < 1e-9)
        return QStringLiteral("0");
    QString s = QString::number(v, 'f', 4);
    while (s.contains(QLatin1Char('.')) && (s.endsWith(QLatin1Char('0')) || s.endsWith(QLatin1Char('.'))))
        s.chop(1);
    return s;
}

double length(const QString &value, double fallback = 0)
{
    static const QRegularExpression re(QStringLiteral("^\\s*([-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?)\\s*(px|pt|mm|cm|in)?\\s*$"));
    const QRegularExpressionMatch m = re.match(value);
    if (!m.hasMatch())
        return fallback;
    double v = m.captured(1).toDouble();
    const QString unit = m.captured(2);
    if (unit == QLatin1String("pt"))
        v *= 96.0 / 72.0;
    else if (unit == QLatin1String("mm"))
        v *= 96.0 / 25.4;
    else if (unit == QLatin1String("cm"))
        v *= 96.0 / 2.54;
    else if (unit == QLatin1String("in"))
        v *= 96.0;
    return v;
}

QList<double> numbers(const QString &text)
{
    static const QRegularExpression re(QStringLiteral("[-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?"));
    QList<double> out;
    for (auto it = re.globalMatch(text); it.hasNext();)
        out << it.next().captured(0).toDouble();
    return out;
}

// A colour value: "none" → invalid with *none = true; url(#id) → *url = id.
QColor parseColor(QString v, bool *none, QString *url, bool *current)
{
    v = v.trimmed();
    *none = false;
    url->clear();
    if (current)
        *current = false;
    if (v.isEmpty())
        return {};
    if (v == QLatin1String("none") || v == QLatin1String("transparent")) {
        *none = true;
        return {};
    }
    static const QRegularExpression urlRe(QStringLiteral("^url\\(\\s*['\"]?#([^)'\"]+)['\"]?\\s*\\)"));
    if (const QRegularExpressionMatch m = urlRe.match(v); m.hasMatch()) {
        *url = m.captured(1);
        return {};
    }
    if (v == QLatin1String("currentColor")) {
        if (current)
            *current = true;
        return QColor(Qt::black);
    }
    static const QRegularExpression rgb(QStringLiteral("^rgba?\\(([^)]*)\\)$"));
    if (const QRegularExpressionMatch m = rgb.match(v); m.hasMatch()) {
        const QStringList parts = m.captured(1).split(QRegularExpression(QStringLiteral("[,\\s/]+")), Qt::SkipEmptyParts);
        auto channel = [](const QString &p) {
            return p.endsWith(QLatin1Char('%')) ? qBound(0, qRound(p.chopped(1).toDouble() * 2.55), 255) : qBound(0, qRound(p.toDouble()), 255);
        };
        if (parts.size() >= 3) {
            QColor c(channel(parts[0]), channel(parts[1]), channel(parts[2]));
            if (parts.size() > 3)
                c.setAlphaF(float(qBound(0.0, parts[3].endsWith(QLatin1Char('%')) ? parts[3].chopped(1).toDouble() / 100 : parts[3].toDouble(), 1.0)));
            return c;
        }
        return {};
    }
    QColor c(v); // #rgb, #rrggbb, named colours
    return c;
}

QString colorText(const QColor &c)
{
    if (c.alpha() < 255)
        return QStringLiteral("#%1%2%3%4").arg(c.alpha(), 2, 16, QLatin1Char('0')).arg(c.red(), 2, 16, QLatin1Char('0'))
            .arg(c.green(), 2, 16, QLatin1Char('0')).arg(c.blue(), 2, 16, QLatin1Char('0')).toUpper();
    return QStringLiteral("#%1%2%3").arg(c.red(), 2, 16, QLatin1Char('0')).arg(c.green(), 2, 16, QLatin1Char('0')).arg(c.blue(), 2, 16, QLatin1Char('0')).toUpper();
}

// The presentation attributes of an element: its attributes, then style="a: b; …" over them.
QHash<QString, QString> styleOf(const QXmlStreamAttributes &attrs)
{
    static const QStringList props{QStringLiteral("fill"), QStringLiteral("fill-opacity"), QStringLiteral("fill-rule"), QStringLiteral("stroke"),
                                   QStringLiteral("stroke-width"), QStringLiteral("stroke-opacity"), QStringLiteral("stroke-linecap"),
                                   QStringLiteral("stroke-linejoin"), QStringLiteral("stroke-miterlimit"), QStringLiteral("opacity"),
                                   QStringLiteral("display"), QStringLiteral("visibility"), QStringLiteral("clip-path"), QStringLiteral("color"),
                                   QStringLiteral("stop-color"), QStringLiteral("stop-opacity"), QStringLiteral("mask"), QStringLiteral("filter")};
    QHash<QString, QString> out;
    for (const QXmlStreamAttribute &a : attrs)
        if (props.contains(a.name().toString()))
            out.insert(a.name().toString(), a.value().toString().trimmed());
    for (const QString &decl : attrs.value(QLatin1String("style")).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const int colon = int(decl.indexOf(QLatin1Char(':')));
        if (colon > 0)
            out.insert(decl.left(colon).trimmed(), decl.mid(colon + 1).trimmed().remove(QStringLiteral("!important")).trimmed());
    }
    return out;
}

struct Style {
    QString fill = QStringLiteral("#000000"), stroke = QStringLiteral("none"), fillRule = QStringLiteral("nonzero");
    QString lineCap, lineJoin, color = QStringLiteral("#000000");
    double fillOpacity = 1, strokeOpacity = 1, strokeWidth = 1, miter = 4, opacity = 1;
    void inherit(const QHash<QString, QString> &s)
    {
        auto take = [&s](const char *name, QString &field) {
            const QString v = s.value(QLatin1String(name));
            if (!v.isEmpty() && v != QLatin1String("inherit"))
                field = v;
        };
        auto takeNum = [&s](const char *name, double &field) {
            const QString v = s.value(QLatin1String(name));
            if (!v.isEmpty() && v != QLatin1String("inherit"))
                field = v.endsWith(QLatin1Char('%')) ? v.chopped(1).toDouble() / 100.0 : length(v, field);
        };
        take("fill", fill);
        take("stroke", stroke);
        take("fill-rule", fillRule);
        take("stroke-linecap", lineCap);
        take("stroke-linejoin", lineJoin);
        take("color", color);
        takeNum("fill-opacity", fillOpacity);
        takeNum("stroke-opacity", strokeOpacity);
        takeNum("stroke-width", strokeWidth);
        takeNum("stroke-miterlimit", miter);
        double o = 1;
        takeNum("opacity", o); // not inherited by CSS rules, but a group's opacity multiplies into what it holds
        opacity *= o;
    }
};

struct Gradient {
    bool radial = false;
    bool userSpace = false;
    double x1 = 0, y1 = 0, x2 = 1, y2 = 0, cx = 0.5, cy = 0.5, r = 0.5;
    bool hasX1 = false, hasY1 = false, hasX2 = false, hasY2 = false, hasCx = false, hasCy = false, hasR = false;
    QList<QPair<double, QColor>> stops;
    QString href;
    bool transformed = false;
};

double fraction(const QString &v, double ref)
{
    return v.endsWith(QLatin1Char('%')) ? v.chopped(1).toDouble() / 100.0 * ref : length(v);
}

QString rectPath(double x, double y, double w, double h, double rx, double ry)
{
    if (rx <= 0 && ry <= 0)
        return QStringLiteral("M%1,%2h%3v%4h%5z").arg(num(x), num(y), num(w), num(h), num(-w));
    if (rx <= 0)
        rx = ry;
    if (ry <= 0)
        ry = rx;
    rx = qMin(rx, w / 2);
    ry = qMin(ry, h / 2);
    return QStringLiteral("M%1,%2h%3a%4,%5 0 0 1 %4,%5v%6a%4,%5 0 0 1 %7,%5h%8a%4,%5 0 0 1 %7,%9v%10a%4,%5 0 0 1 %4,%9z")
        .arg(num(x + rx), num(y), num(w - 2 * rx), num(rx), num(ry), num(h - 2 * ry), num(-rx), num(-(w - 2 * rx)), num(-ry))
        .arg(num(-(h - 2 * ry)));
}

QString ellipsePath(double cx, double cy, double rx, double ry)
{
    return QStringLiteral("M%1,%2a%3,%4 0 1 0 %5,0a%3,%4 0 1 0 %6,0z").arg(num(cx - rx), num(cy), num(rx), num(ry), num(2 * rx), num(-2 * rx));
}

// The path data of a basic shape element; "" when it is not one.
QString shapePath(const QString &tag, const QXmlStreamAttributes &a)
{
    auto v = [&a](const char *n) { return length(a.value(QLatin1String(n)).toString()); };
    if (tag == QLatin1String("path"))
        return a.value(QLatin1String("d")).toString().simplified();
    if (tag == QLatin1String("rect"))
        return v("width") > 0 && v("height") > 0 ? rectPath(v("x"), v("y"), v("width"), v("height"), v("rx"), v("ry")) : QString();
    if (tag == QLatin1String("circle"))
        return v("r") > 0 ? ellipsePath(v("cx"), v("cy"), v("r"), v("r")) : QString();
    if (tag == QLatin1String("ellipse"))
        return v("rx") > 0 && v("ry") > 0 ? ellipsePath(v("cx"), v("cy"), v("rx"), v("ry")) : QString();
    if (tag == QLatin1String("line"))
        return QStringLiteral("M%1,%2L%3,%4").arg(num(v("x1")), num(v("y1")), num(v("x2")), num(v("y2")));
    if (tag == QLatin1String("polyline") || tag == QLatin1String("polygon")) {
        const QList<double> pts = numbers(a.value(QLatin1String("points")).toString());
        if (pts.size() < 4)
            return {};
        QString d = QStringLiteral("M%1,%2").arg(num(pts[0]), num(pts[1]));
        for (int i = 2; i + 1 < pts.size(); i += 2)
            d += QStringLiteral("L%1,%2").arg(num(pts[i]), num(pts[i + 1]));
        if (tag == QLatin1String("polygon"))
            d += QLatin1Char('z');
        return d;
    }
    return {};
}

// The <group> attributes for a transform list, outermost first (SVG applies the last one first, so it is innermost).
QList<QStringList> transformGroups(const QString &transform, QSet<QString> *warnings)
{
    QList<QStringList> out;
    static const QRegularExpression re(QStringLiteral("(matrix|translate|scale|rotate|skewX|skewY)\\s*\\(([^)]*)\\)"));
    for (auto it = re.globalMatch(transform); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const QString op = m.captured(1);
        const QList<double> n = numbers(m.captured(2));
        if (op == QLatin1String("translate") && !n.isEmpty()) {
            out << QStringList{QStringLiteral("android:translateX=\"%1\"").arg(num(n[0])), QStringLiteral("android:translateY=\"%1\"").arg(num(n.value(1)))};
        } else if (op == QLatin1String("scale") && !n.isEmpty()) {
            out << QStringList{QStringLiteral("android:scaleX=\"%1\"").arg(num(n[0])), QStringLiteral("android:scaleY=\"%1\"").arg(num(n.value(1, n[0])))};
        } else if (op == QLatin1String("rotate") && !n.isEmpty()) {
            QStringList g{QStringLiteral("android:rotation=\"%1\"").arg(num(n[0]))};
            if (n.size() >= 3)
                g << QStringLiteral("android:pivotX=\"%1\"").arg(num(n[1])) << QStringLiteral("android:pivotY=\"%1\"").arg(num(n[2]));
            out << g;
        } else if (op == QLatin1String("matrix") && n.size() >= 6) {
            const double a = n[0], b = n[1], c = n[2], d = n[3], e = n[4], f = n[5];
            const double sx = std::sqrt(a * a + b * b);
            if (sx < 1e-12)
                continue;
            const double angle = std::atan2(b, a) * 180.0 / M_PI;
            const double sy = (a * d - b * c) / sx;
            if (std::abs(a * c + b * d) > 1e-6 * qMax(1.0, sx * std::abs(sy)))
                warnings->insert(QObject::tr("A skewed transform was drawn without its skew."));
            if (std::abs(e) > 1e-9 || std::abs(f) > 1e-9)
                out << QStringList{QStringLiteral("android:translateX=\"%1\"").arg(num(e)), QStringLiteral("android:translateY=\"%1\"").arg(num(f))};
            if (std::abs(angle) > 1e-9)
                out << QStringList{QStringLiteral("android:rotation=\"%1\"").arg(num(angle))};
            if (std::abs(sx - 1) > 1e-9 || std::abs(sy - 1) > 1e-9)
                out << QStringList{QStringLiteral("android:scaleX=\"%1\"").arg(num(sx)), QStringLiteral("android:scaleY=\"%1\"").arg(num(sy))};
        } else {
            warnings->insert(QObject::tr("skewX / skewY transforms are not supported by VectorDrawable and were left out."));
        }
    }
    return out;
}

} // namespace

QSizeF naturalSize(const QString &svg)
{
    QXmlStreamReader r(svg);
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        if (r.name() != QLatin1String("svg"))
            return {};
        const QList<double> vb = numbers(r.attributes().value(QLatin1String("viewBox")).toString());
        const double w = length(r.attributes().value(QLatin1String("width")).toString());
        const double h = length(r.attributes().value(QLatin1String("height")).toString());
        if (w > 0 && h > 0)
            return {w, h};
        if (vb.size() == 4 && vb[2] > 0 && vb[3] > 0)
            return w > 0 ? QSizeF(w, w * vb[3] / vb[2]) : QSizeF(vb[2], vb[3]);
        return {};
    }
    return {};
}

QString convert(const QString &svg, double widthDp, double heightDp, QStringList *warningsOut, QString *error)
{
    QSet<QString> warnings;
    // First pass: gradients and clip paths by id (they may be defined after their use).
    QHash<QString, Gradient> gradients;
    QHash<QString, QStringList> clips; // id → path data of its shapes
    {
        QXmlStreamReader r(svg);
        QString gradientId, clipId;
        while (!r.atEnd()) {
            r.readNext();
            if (r.isEndElement()) {
                if (r.name() == QLatin1String("linearGradient") || r.name() == QLatin1String("radialGradient"))
                    gradientId.clear();
                else if (r.name() == QLatin1String("clipPath"))
                    clipId.clear();
                continue;
            }
            if (!r.isStartElement())
                continue;
            const QString tag = r.name().toString();
            const QXmlStreamAttributes a = r.attributes();
            if (tag == QLatin1String("linearGradient") || tag == QLatin1String("radialGradient")) {
                gradientId = a.value(QLatin1String("id")).toString();
                Gradient g;
                g.radial = tag == QLatin1String("radialGradient");
                g.userSpace = a.value(QLatin1String("gradientUnits")) == QLatin1String("userSpaceOnUse");
                g.transformed = a.hasAttribute(QLatin1String("gradientTransform"));
                auto read = [&a](const char *n, double &field, bool &has, double ref) {
                    if (a.hasAttribute(QLatin1String(n))) {
                        field = fraction(a.value(QLatin1String(n)).toString(), ref);
                        has = true;
                    }
                };
                const double ref = g.userSpace ? 1 : 1;
                read("x1", g.x1, g.hasX1, ref);
                read("y1", g.y1, g.hasY1, ref);
                read("x2", g.x2, g.hasX2, ref);
                read("y2", g.y2, g.hasY2, ref);
                read("cx", g.cx, g.hasCx, ref);
                read("cy", g.cy, g.hasCy, ref);
                read("r", g.r, g.hasR, ref);
                g.href = a.value(QLatin1String("xlink:href")).toString();
                if (g.href.isEmpty())
                    g.href = a.value(QLatin1String("href")).toString();
                g.href.remove(0, g.href.startsWith(QLatin1Char('#')) ? 1 : 0);
                gradients.insert(gradientId, g);
            } else if (tag == QLatin1String("stop") && !gradientId.isEmpty()) {
                const QHash<QString, QString> s = styleOf(a);
                bool none = false, current = false;
                QString url;
                QColor c = parseColor(s.value(QStringLiteral("stop-color"), QStringLiteral("#000000")), &none, &url, &current);
                if (!c.isValid())
                    c = QColor(Qt::black);
                const QString op = s.value(QStringLiteral("stop-opacity"));
                if (!op.isEmpty())
                    c.setAlphaF(float(c.alphaF() * qBound(0.0, op.toDouble(), 1.0)));
                const QString off = a.value(QLatin1String("offset")).toString();
                const double offset = qBound(0.0, off.endsWith(QLatin1Char('%')) ? off.chopped(1).toDouble() / 100 : off.toDouble(), 1.0);
                gradients[gradientId].stops << qMakePair(offset, c);
            } else if (tag == QLatin1String("clipPath")) {
                clipId = a.value(QLatin1String("id")).toString();
                clips.insert(clipId, {});
            } else if (!clipId.isEmpty()) {
                const QString d = shapePath(tag, a);
                if (!d.isEmpty())
                    clips[clipId] << d;
                if (a.hasAttribute(QLatin1String("transform")))
                    warnings.insert(QObject::tr("A transform inside a clip path was left out."));
            }
        }
        // Stops (and missing coordinates) from the gradient a gradient refers to.
        for (auto it = gradients.begin(); it != gradients.end(); ++it) {
            QString href = it->href;
            for (int guard = 0; !href.isEmpty() && guard < 8 && gradients.contains(href); ++guard) {
                const Gradient &base = gradients[href];
                if (it->stops.isEmpty())
                    it->stops = base.stops;
                href = base.href;
            }
        }
    }

    QXmlStreamReader r(svg);
    double vbX = 0, vbY = 0, vbW = 0, vbH = 0;
    bool root = false;
    QStringList body;
    bool usesAapt = false;
    struct Frame {
        Style style;
        int groups = 0; // <group> elements this element opened
        bool skip = false;
    };
    QList<Frame> stack;
    int depth = 1; // indentation of the next line inside <vector>
    auto line = [&](const QString &text) { body << QString(depth * 4, QLatin1Char(' ')) + text; };
    static const QSet<QString> unsupported{QStringLiteral("text"), QStringLiteral("image"), QStringLiteral("use"), QStringLiteral("pattern"),
                                           QStringLiteral("mask"), QStringLiteral("filter"), QStringLiteral("symbol"), QStringLiteral("foreignObject"),
                                           QStringLiteral("switch"), QStringLiteral("marker")};
    static const QSet<QString> ignored{QStringLiteral("defs"), QStringLiteral("title"), QStringLiteral("desc"), QStringLiteral("metadata"),
                                       QStringLiteral("linearGradient"), QStringLiteral("radialGradient"), QStringLiteral("clipPath"),
                                       QStringLiteral("style"), QStringLiteral("namedview")};
    while (!r.atEnd()) {
        r.readNext();
        if (r.isEndElement()) {
            if (stack.isEmpty())
                continue;
            const Frame f = stack.takeLast();
            for (int g = 0; g < f.groups; ++g) {
                --depth;
                line(QStringLiteral("</group>"));
            }
            continue;
        }
        if (!r.isStartElement())
            continue;
        const QString tag = r.name().toString();
        const QXmlStreamAttributes a = r.attributes();
        Frame frame;
        frame.style = stack.isEmpty() ? Style() : stack.last().style;
        frame.skip = !stack.isEmpty() && stack.last().skip;
        if (!root) {
            if (tag != QLatin1String("svg")) {
                if (error)
                    *error = QObject::tr("The file is not an SVG (its root element is <%1>).").arg(tag);
                return {};
            }
            root = true;
            const QList<double> vb = numbers(a.value(QLatin1String("viewBox")).toString());
            if (vb.size() == 4 && vb[2] > 0 && vb[3] > 0) {
                vbX = vb[0];
                vbY = vb[1];
                vbW = vb[2];
                vbH = vb[3];
            } else {
                vbW = length(a.value(QLatin1String("width")).toString(), 24);
                vbH = length(a.value(QLatin1String("height")).toString(), 24);
            }
            frame.style.inherit(styleOf(a));
            if (std::abs(vbX) > 1e-9 || std::abs(vbY) > 1e-9) {
                line(QStringLiteral("<group android:translateX=\"%1\" android:translateY=\"%2\">").arg(num(-vbX), num(-vbY)));
                ++depth;
                ++frame.groups;
            }
            stack << frame;
            continue;
        }
        if (tag == QLatin1String("style")) { // readElementText consumes the end element: no frame
            if (!r.readElementText().trimmed().isEmpty() && !frame.skip)
                warnings.insert(QObject::tr("CSS in a <style> element was not applied (only style=\"…\" attributes are)."));
            continue;
        }
        if (frame.skip || ignored.contains(tag)) {
            frame.skip = true;
            stack << frame;
            continue;
        }
        if (unsupported.contains(tag) || tag == QLatin1String("svg")) {
            warnings.insert(QObject::tr("<%1> is not supported by VectorDrawable and was left out.").arg(tag));
            frame.skip = true;
            stack << frame;
            continue;
        }
        const QHash<QString, QString> s = styleOf(a);
        if (s.value(QStringLiteral("display")) == QLatin1String("none") || s.value(QStringLiteral("visibility")) == QLatin1String("hidden")) {
            frame.skip = true;
            stack << frame;
            continue;
        }
        if (!s.value(QStringLiteral("mask")).isEmpty() || !s.value(QStringLiteral("filter")).isEmpty())
            warnings.insert(QObject::tr("Masks and filters were left out."));
        frame.style.inherit(s);
        // Transforms, then a clip path, as groups around the element (and, for <g>, its children).
        const QList<QStringList> groups = transformGroups(a.value(QLatin1String("transform")).toString(), &warnings);
        for (const QStringList &g : groups) {
            line(QStringLiteral("<group %1>").arg(g.join(QLatin1Char(' '))));
            ++depth;
            ++frame.groups;
        }
        const QString clip = s.value(QStringLiteral("clip-path"));
        static const QRegularExpression urlRe(QStringLiteral("url\\(\\s*['\"]?#([^)'\"]+)"));
        if (const QRegularExpressionMatch m = urlRe.match(clip); m.hasMatch()) {
            if (clips.contains(m.captured(1)) && !clips.value(m.captured(1)).isEmpty()) {
                line(QStringLiteral("<group>"));
                ++depth;
                ++frame.groups;
                line(QStringLiteral("<clip-path android:pathData=\"%1\"/>").arg(clips.value(m.captured(1)).join(QLatin1Char(' '))));
            } else {
                warnings.insert(QObject::tr("A clip path that could not be read was left out."));
            }
        }
        if (tag == QLatin1String("g") || tag == QLatin1String("a")) {
            stack << frame;
            continue;
        }
        const QString d = shapePath(tag, a);
        if (d.isEmpty()) {
            if (tag != QLatin1String("path") && tag != QLatin1String("rect") && tag != QLatin1String("circle") && tag != QLatin1String("ellipse") &&
                tag != QLatin1String("line") && tag != QLatin1String("polyline") && tag != QLatin1String("polygon"))
                warnings.insert(QObject::tr("<%1> was left out.").arg(tag));
            stack << frame;
            continue;
        }
        const Style &st = frame.style;
        QStringList attrs{QStringLiteral("android:pathData=\"%1\"").arg(d.toHtmlEscaped())};
        QStringList aaptBlocks;
        auto paint = [&](const QString &value, double opacity, const char *colorAttr, const char *alphaAttr) -> bool {
            bool none = false, current = false;
            QString url;
            QString v = value;
            QColor c = parseColor(v, &none, &url, &current);
            if (current) {
                bool n2 = false;
                QString u2;
                const QColor cc = parseColor(st.color, &n2, &u2, nullptr);
                c = cc.isValid() ? cc : QColor(Qt::black);
            }
            if (none)
                return false;
            if (!url.isEmpty()) {
                if (!gradients.contains(url) || gradients.value(url).stops.isEmpty()) {
                    warnings.insert(QObject::tr("A fill or stroke that is not a colour or gradient (a pattern) was drawn black."));
                    c = QColor(Qt::black);
                } else {
                    const Gradient &g = gradients[url];
                    if (!g.userSpace)
                        warnings.insert(QObject::tr("Gradients relative to their shape were placed on the whole viewport: check them."));
                    if (g.transformed)
                        warnings.insert(QObject::tr("A gradient transform was left out."));
                    auto ux = [&](double v) { return g.userSpace ? v : vbX + v * vbW; };
                    auto uy = [&](double v) { return g.userSpace ? v : vbY + v * vbH; };
                    QStringList lines;
                    lines << QStringLiteral("<aapt:attr name=\"android:%1\">").arg(QLatin1String(colorAttr));
                    if (g.radial)
                        lines << QStringLiteral("    <gradient android:type=\"radial\" android:centerX=\"%1\" android:centerY=\"%2\" android:gradientRadius=\"%3\">")
                                     .arg(num(ux(g.cx)), num(uy(g.cy)), num(g.userSpace ? g.r : g.r * qMax(vbW, vbH)));
                    else
                        lines << QStringLiteral("    <gradient android:type=\"linear\" android:startX=\"%1\" android:startY=\"%2\" android:endX=\"%3\" android:endY=\"%4\">")
                                     .arg(num(ux(g.x1)), num(uy(g.y1)), num(ux(g.x2)), num(uy(g.y2)));
                    for (const auto &stop : g.stops) {
                        QColor sc = stop.second;
                        sc.setAlphaF(float(sc.alphaF() * opacity));
                        lines << QStringLiteral("        <item android:offset=\"%1\" android:color=\"%2\"/>")
                                     .arg(num(stop.first), QStringLiteral("#%1%2%3%4").arg(sc.alpha(), 2, 16, QLatin1Char('0')).arg(sc.red(), 2, 16, QLatin1Char('0'))
                                                                .arg(sc.green(), 2, 16, QLatin1Char('0')).arg(sc.blue(), 2, 16, QLatin1Char('0')).toUpper());
                    }
                    lines << QStringLiteral("    </gradient>") << QStringLiteral("</aapt:attr>");
                    aaptBlocks << lines.join(QLatin1Char('\n'));
                    usesAapt = true;
                    return true;
                }
            }
            if (!c.isValid())
                c = QColor(Qt::black);
            attrs << QStringLiteral("android:%1=\"%2\"").arg(QLatin1String(colorAttr), colorText(QColor(c.red(), c.green(), c.blue(), c.alpha())));
            if (opacity < 0.999)
                attrs << QStringLiteral("android:%1=\"%2\"").arg(QLatin1String(alphaAttr), num(opacity));
            return true;
        };
        paint(st.fill, st.fillOpacity * st.opacity, "fillColor", "fillAlpha");
        if (paint(st.stroke, st.strokeOpacity * st.opacity, "strokeColor", "strokeAlpha")) {
            attrs << QStringLiteral("android:strokeWidth=\"%1\"").arg(num(st.strokeWidth));
            if (st.lineCap == QLatin1String("round") || st.lineCap == QLatin1String("square"))
                attrs << QStringLiteral("android:strokeLineCap=\"%1\"").arg(st.lineCap);
            if (st.lineJoin == QLatin1String("round") || st.lineJoin == QLatin1String("bevel"))
                attrs << QStringLiteral("android:strokeLineJoin=\"%1\"").arg(st.lineJoin);
            if (std::abs(st.miter - 4) > 1e-9)
                attrs << QStringLiteral("android:strokeMiterLimit=\"%1\"").arg(num(st.miter));
        }
        if (st.fillRule == QLatin1String("evenodd"))
            attrs << QStringLiteral("android:fillType=\"evenOdd\"");
        if (aaptBlocks.isEmpty()) {
            line(QStringLiteral("<path"));
            for (int n = 0; n < attrs.size(); ++n)
                line(QStringLiteral("    ") + attrs[n] + (n == attrs.size() - 1 ? QStringLiteral("/>") : QString()));
        } else {
            line(QStringLiteral("<path"));
            for (int n = 0; n < attrs.size(); ++n)
                line(QStringLiteral("    ") + attrs[n] + (n == attrs.size() - 1 ? QStringLiteral(">") : QString()));
            ++depth;
            for (const QString &block : std::as_const(aaptBlocks))
                for (const QString &l : block.split(QLatin1Char('\n')))
                    line(l);
            --depth;
            line(QStringLiteral("</path>"));
        }
        stack << frame;
    }
    if (r.hasError() && !root) {
        if (error)
            *error = QObject::tr("The SVG could not be read: %1").arg(r.errorString());
        return {};
    }
    if (!root) {
        if (error)
            *error = QObject::tr("The file is not an SVG.");
        return {};
    }
    if (r.hasError())
        warnings.insert(QObject::tr("The SVG has an error near line %1 (%2): what came after it is missing.").arg(r.lineNumber()).arg(r.errorString()));
    QString out = QStringLiteral("<vector xmlns:android=\"http://schemas.android.com/apk/res/android\"");
    if (usesAapt)
        out += QStringLiteral("\n    xmlns:aapt=\"http://schemas.android.com/aapt\"");
    out += QStringLiteral("\n    android:width=\"%1dp\"\n    android:height=\"%2dp\"\n    android:viewportWidth=\"%3\"\n    android:viewportHeight=\"%4\">\n")
               .arg(num(widthDp), num(heightDp), num(vbW), num(vbH));
    out += body.join(QLatin1Char('\n'));
    if (!body.isEmpty())
        out += QLatin1Char('\n');
    out += QStringLiteral("</vector>\n");
    if (warningsOut) {
        *warningsOut = warnings.values();
        warningsOut->sort();
    }
    if (body.isEmpty() && error)
        *error = QObject::tr("The SVG has nothing VectorDrawable can draw.");
    return out;
}

} // namespace SvgToVector
