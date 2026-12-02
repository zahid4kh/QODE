#include "android/ComposePreview.h"

#include "jvm/DependencyEdit.h"
#include "jvm/JvmTools.h"
#include "project/VersionCatalog.h"

#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QVector>

#include <algorithm>

namespace ComposePreview {

namespace {

const QString kToolingId = QStringLiteral("androidx.compose.ui:ui-tooling");
const QString kPreviewId = QStringLiteral("androidx.compose.ui:ui-tooling-preview");

QString readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

int lineAt(const QString &text, int offset)
{
    return int(QStringView(text).left(qMax(0, offset)).count(QLatin1Char('\n')));
}

int skipSpace(const QString &text, int pos)
{
    while (pos < text.size() && text.at(pos).isSpace())
        ++pos;
    return pos;
}

// A run of annotations in front of a declaration: their simple names, where their arguments are (the text between the
// parentheses; {-1, -1} without) and where the declaration starts.
struct Run {
    QStringList names;
    QList<QPair<int, int>> args;
    int end = 0;
};

QVector<Run> annotationRuns(const QString &text)
{
    static const QRegularExpression ann(QStringLiteral(R"(@([\w.]+)(?:\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\))?)"));
    QVector<Run> out;
    int pos = 0;
    for (int at; (at = int(text.indexOf(QLatin1Char('@'), pos))) >= 0;) {
        Run r;
        int p = at;
        for (;;) {
            p = skipSpace(text, p);
            const QRegularExpressionMatch m = ann.match(text, p, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (!m.hasMatch())
                break;
            r.names << m.captured(1).section(QLatin1Char('.'), -1);
            const int open = int(text.indexOf(QLatin1Char('('), m.capturedEnd(1)));
            r.args << (open >= 0 && open < m.capturedEnd() ? qMakePair(open + 1, int(m.capturedEnd()) - 1) : qMakePair(-1, -1));
            p = int(m.capturedEnd());
        }
        if (r.names.isEmpty()) {
            pos = at + 1;
            continue;
        }
        r.end = skipSpace(text, p);
        out << r;
        pos = p;
    }
    return out;
}

bool isPreview(const QString &name, const QSet<QString> &multi)
{
    // @Preview and ui-tooling-preview's multipreviews (@PreviewLightDark, @PreviewScreenSizes, @PreviewFontScale,
    // @PreviewDynamicColors, Wear's @WearPreviewDevices …); @PreviewParameter marks a parameter, not a preview.
    if (name == QLatin1String("PreviewParameter"))
        return false;
    return name.startsWith(QLatin1String("Preview")) || name.endsWith(QLatin1String("Preview")) || name.contains(QLatin1String("PreviewDevices"))
        || multi.contains(name);
}

// The JVM name of a class written in the file: imported, fully qualified or in the file's package.
QString jvmClass(const QString &written, const QString &raw, const QString &pkg)
{
    const QStringList segs = written.split(QLatin1Char('.'));
    int k = 0;
    while (k < segs.size() && !segs.at(k).isEmpty() && segs.at(k).at(0).isLower())
        ++k;
    if (k >= segs.size())
        return written;
    if (k > 0)
        return segs.mid(0, k).join(QLatin1Char('.')) + QLatin1Char('.') + segs.mid(k).join(QLatin1Char('$'));
    const QString first = QRegularExpression::escape(segs.first());
    const QString rest = segs.size() > 1 ? QLatin1Char('$') + segs.mid(1).join(QLatin1Char('$')) : QString();
    const QRegularExpression imported(QStringLiteral(R"(^\s*import\s+([\w.]+\.)%1\s*$)").arg(first), QRegularExpression::MultilineOption);
    if (const QRegularExpressionMatch m = imported.match(raw); m.hasMatch())
        return m.captured(1) + segs.first() + rest;
    const QRegularExpression alias(QStringLiteral(R"(^\s*import\s+([\w.]+)\s+as\s+%1\s*$)").arg(first), QRegularExpression::MultilineOption);
    if (const QRegularExpressionMatch m = alias.match(raw); m.hasMatch())
        return m.captured(1) + rest;
    return (pkg.isEmpty() ? QString() : pkg + QLatin1Char('.')) + segs.first() + rest;
}

int matching(const QString &text, int open, QChar o, QChar c)
{
    int depth = 0;
    for (int i = open; i < text.size(); ++i) {
        if (text.at(i) == o)
            ++depth;
        else if (text.at(i) == c && --depth == 0)
            return i;
    }
    return int(text.size());
}

// Accessors (libs.<accessor>) of the catalog's entries for a library id.
QStringList accessorsOf(const QString &toml, const QString &id)
{
    QStringList out;
    if (toml.isEmpty())
        return out;
    for (const VersionCatalog::Item &it : VersionCatalog::libraries(toml))
        if (it.id == id)
            out << it.accessor;
    return out;
}

// Comment lines blanked (line numbers kept): a commented-out dependency does not count.
QStringList codeLines(const QString &text)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString &l : lines)
        if (l.trimmed().startsWith(QLatin1String("//")))
            l.clear();
    return lines;
}

bool mentions(const QString &line, const QString &id, const QStringList &accessors)
{
    const QRegularExpression coord(QRegularExpression::escape(id) + QStringLiteral(R"((?:-android)?(?=["':]))"));
    if (coord.match(line).hasMatch())
        return true;
    for (const QString &a : accessors) {
        const QRegularExpression acc(QStringLiteral(R"(\blibs\.)") + QRegularExpression::escape(a) + QStringLiteral(R"((?![\w.]))"));
        if (acc.match(line).hasMatch())
            return true;
    }
    return false;
}

// Top-level pieces of an argument list split at commas (not inside parentheses, brackets or strings).
QStringList splitArguments(const QString &args)
{
    QStringList out;
    int depth = 0, start = 0;
    bool str = false;
    for (int i = 0; i < args.size(); ++i) {
        const QChar c = args.at(i);
        if (str) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == QLatin1Char('"'))
                str = false;
        } else if (c == QLatin1Char('"')) {
            str = true;
        } else if (c == QLatin1Char('(') || c == QLatin1Char('[')) {
            ++depth;
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']')) {
            --depth;
        } else if (c == QLatin1Char(',') && depth == 0) {
            out << args.mid(start, i - start).trimmed();
            start = i + 1;
        }
    }
    if (!args.mid(start).trimmed().isEmpty())
        out << args.mid(start).trimmed();
    return out;
}

QString stringValue(const QString &v)
{
    const QString t = v.trimmed();
    if (t.size() >= 2 && t.startsWith(QLatin1Char('"')) && t.endsWith(QLatin1Char('"')))
        return t.mid(1, t.size() - 2).replace(QLatin1String("\\\""), QLatin1String("\""));
    return t;
}

qint64 intValue(QString v, bool *ok)
{
    v = v.trimmed().remove(QLatin1Char('_'));
    if (v.endsWith(QLatin1Char('L')) || v.endsWith(QLatin1Char('u')) || v.endsWith(QLatin1Char('U')))
        v.chop(1);
    if (v.endsWith(QLatin1Char('u')) || v.endsWith(QLatin1Char('U')))
        v.chop(1);
    if (v.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        return v.mid(2).toLongLong(ok, 16);
    return v.toLongLong(ok, 10);
}

// android.content.res.Configuration's UI_MODE_* constants (and plain numbers), joined with `or` / `|`.
int uiModeValue(const QString &v)
{
    static const QHash<QString, int> names{
        {QStringLiteral("UI_MODE_NIGHT_YES"), 0x20}, {QStringLiteral("UI_MODE_NIGHT_NO"), 0x10}, {QStringLiteral("UI_MODE_NIGHT_UNDEFINED"), 0},
        {QStringLiteral("UI_MODE_TYPE_NORMAL"), 1},  {QStringLiteral("UI_MODE_TYPE_DESK"), 2},  {QStringLiteral("UI_MODE_TYPE_CAR"), 3},
        {QStringLiteral("UI_MODE_TYPE_TELEVISION"), 4}, {QStringLiteral("UI_MODE_TYPE_APPLIANCE"), 5}, {QStringLiteral("UI_MODE_TYPE_WATCH"), 6},
        {QStringLiteral("UI_MODE_TYPE_VR_HEADSET"), 7}, {QStringLiteral("UI_MODE_TYPE_UNDEFINED"), 0}};
    int out = 0;
    static const QRegularExpression sep(QStringLiteral(R"(\s+or\s+|\|)"));
    for (const QString &part : v.split(sep, Qt::SkipEmptyParts)) {
        const QString name = part.trimmed().section(QLatin1Char('.'), -1);
        bool ok = false;
        const qint64 n = intValue(name, &ok);
        out |= ok ? int(n) : names.value(name, 0);
    }
    return out;
}

// A device: "spec:width=411dp,height=891dp,dpi=420[,orientation=landscape]", "id:pixel_5" or a Devices constant.
void applyDevice(QString device, Config &c)
{
    device = device.trimmed();
    static const QHash<QString, QString> constants{
        {QStringLiteral("PHONE"), QStringLiteral("spec:width=411dp,height=891dp")},
        {QStringLiteral("FOLDABLE"), QStringLiteral("spec:width=673dp,height=841dp")},
        {QStringLiteral("TABLET"), QStringLiteral("spec:width=1280dp,height=800dp,dpi=240")},
        {QStringLiteral("DESKTOP"), QStringLiteral("spec:width=1920dp,height=1080dp,dpi=160")},
        {QStringLiteral("AUTOMOTIVE_1024p"), QStringLiteral("spec:width=1024dp,height=768dp,dpi=160")},
        {QStringLiteral("TV_720p"), QStringLiteral("spec:width=960dp,height=540dp,dpi=213")},
        {QStringLiteral("TV_1080p"), QStringLiteral("spec:width=960dp,height=540dp,dpi=320")},
        {QStringLiteral("WEAR_OS_SMALL_ROUND"), QStringLiteral("spec:width=192dp,height=192dp,dpi=320")},
        {QStringLiteral("WEAR_OS_LARGE_ROUND"), QStringLiteral("spec:width=227dp,height=227dp,dpi=320")},
        {QStringLiteral("WEAR_OS_SQUARE"), QStringLiteral("spec:width=180dp,height=180dp,dpi=320")},
        {QStringLiteral("WEAR_OS_RECT"), QStringLiteral("spec:width=201dp,height=238dp,dpi=320")},
    };
    // Device ids of Android Studio's catalog: screen size in dp and density (the common ones; others: a phone).
    static const QHash<QString, QString> ids{
        {QStringLiteral("pixel"), QStringLiteral("spec:width=411dp,height=731dp,dpi=420")},
        {QStringLiteral("pixel_2"), QStringLiteral("spec:width=411dp,height=731dp,dpi=420")},
        {QStringLiteral("pixel_3"), QStringLiteral("spec:width=393dp,height=786dp,dpi=440")},
        {QStringLiteral("pixel_4"), QStringLiteral("spec:width=393dp,height=829dp,dpi=440")},
        {QStringLiteral("pixel_5"), QStringLiteral("spec:width=393dp,height=851dp,dpi=440")},
        {QStringLiteral("pixel_6"), QStringLiteral("spec:width=411dp,height=914dp,dpi=420")},
        {QStringLiteral("pixel_7"), QStringLiteral("spec:width=411dp,height=914dp,dpi=420")},
        {QStringLiteral("pixel_8"), QStringLiteral("spec:width=411dp,height=914dp,dpi=420")},
        {QStringLiteral("pixel_9"), QStringLiteral("spec:width=411dp,height=923dp,dpi=420")},
        {QStringLiteral("pixel_6_pro"), QStringLiteral("spec:width=411dp,height=891dp,dpi=560")},
        {QStringLiteral("pixel_7_pro"), QStringLiteral("spec:width=411dp,height=891dp,dpi=560")},
        {QStringLiteral("pixel_8_pro"), QStringLiteral("spec:width=411dp,height=891dp,dpi=560")},
        {QStringLiteral("pixel_fold"), QStringLiteral("spec:width=673dp,height=841dp,dpi=420")},
        {QStringLiteral("pixel_tablet"), QStringLiteral("spec:width=1280dp,height=800dp,dpi=320")},
        {QStringLiteral("pixel_c"), QStringLiteral("spec:width=1280dp,height=900dp,dpi=320")},
        {QStringLiteral("wearos_small_round"), QStringLiteral("spec:width=192dp,height=192dp,dpi=320")},
        {QStringLiteral("wearos_large_round"), QStringLiteral("spec:width=227dp,height=227dp,dpi=320")},
    };
    const QString last = device.section(QLatin1Char('.'), -1);
    if (!device.startsWith(QLatin1Char('"')) && constants.contains(last))
        device = constants.value(last);
    else if (!device.startsWith(QLatin1Char('"')) && last.startsWith(QLatin1String("PIXEL")))
        device = QStringLiteral("id:") + last.toLower();
    else
        device = stringValue(device);
    if (device.startsWith(QLatin1String("id:")))
        device = ids.value(device.mid(3), QStringLiteral("spec:width=411dp,height=891dp"));
    if (!device.startsWith(QLatin1String("spec:")))
        return;
    int width = -1, height = -1, dpi = c.dpi;
    bool px = false, landscape = false;
    for (const QString &kv : device.mid(5).split(QLatin1Char(','))) {
        const QString key = kv.section(QLatin1Char('='), 0, 0).trimmed();
        QString val = kv.section(QLatin1Char('='), 1).trimmed();
        if (key == QLatin1String("unit")) {
            px = val == QLatin1String("px");
            continue;
        }
        if (key == QLatin1String("orientation")) {
            landscape = val == QLatin1String("landscape");
            continue;
        }
        if (val.endsWith(QLatin1String("dp")))
            val.chop(2);
        else if (val.endsWith(QLatin1String("px"))) {
            val.chop(2);
            if (key != QLatin1String("dpi"))
                px = true;
        }
        const int n = int(val.toDouble());
        if (key == QLatin1String("width"))
            width = n;
        else if (key == QLatin1String("height"))
            height = n;
        else if (key == QLatin1String("dpi") && n > 0)
            dpi = n;
    }
    if (width <= 0 || height <= 0)
        return;
    if (px) {
        width = width * 160 / dpi;
        height = height * 160 / dpi;
    }
    if (landscape != (width > height))
        std::swap(width, height);
    c.screenWidthDp = width;
    c.screenHeightDp = height;
    c.dpi = dpi;
}

// The renderings of ui-tooling-preview's multipreview annotations.
QList<Config> builtInMultipreview(const QString &name)
{
    QList<Config> out;
    auto named = [](const QString &label) {
        Config c;
        c.name = label;
        return c;
    };
    if (name == QLatin1String("PreviewLightDark")) {
        Config light = named(QStringLiteral("Light")), dark = named(QStringLiteral("Dark"));
        light.uiMode = 0x11;
        dark.uiMode = 0x21;
        out << light << dark;
    } else if (name == QLatin1String("PreviewFontScale")) {
        for (const double f : {0.85, 1.0, 1.15, 1.3, 1.5, 1.8, 2.0}) {
            Config c = named(QStringLiteral("%1%").arg(qRound(f * 100)));
            c.fontScale = f;
            out << c;
        }
    } else if (name == QLatin1String("PreviewScreenSizes")) {
        const QList<QPair<QString, QString>> devices{
            {QStringLiteral("Phone"), QStringLiteral("spec:width=411dp,height=891dp")},
            {QStringLiteral("Phone - Landscape"), QStringLiteral("spec:width=411dp,height=891dp,orientation=landscape")},
            {QStringLiteral("Unfolded Foldable"), QStringLiteral("spec:width=673dp,height=841dp")},
            {QStringLiteral("Tablet"), QStringLiteral("spec:width=1280dp,height=800dp,dpi=240")},
            {QStringLiteral("Desktop"), QStringLiteral("spec:width=1920dp,height=1080dp,dpi=160")}};
        for (const auto &d : devices) {
            Config c = named(d.first);
            applyDevice(QLatin1Char('"') + d.second + QLatin1Char('"'), c);
            c.fill = true;
            out << c;
        }
    } else if (name == QLatin1String("PreviewDynamicColors")) {
        out << named(QStringLiteral("Dynamic colours")); // the wallpaper colours are not simulated
    } else if (name.startsWith(QLatin1String("Wear"))) {
        for (const QString &d : {QStringLiteral("WEAR_OS_SMALL_ROUND"), QStringLiteral("WEAR_OS_LARGE_ROUND")}) {
            Config c = named(d == QLatin1String("WEAR_OS_SMALL_ROUND") ? QStringLiteral("Small round") : QStringLiteral("Large round"));
            applyDevice(d, c);
            c.fill = true;
            c.showBackground = true;
            c.background = QStringLiteral("#ff000000");
            out << c;
        }
    }
    return out;
}

} // namespace

QString Config::label() const
{
    QStringList parts;
    if (!name.isEmpty())
        parts << name;
    if ((uiMode & 0x30) == 0x20 && !name.contains(QLatin1String("Dark")))
        parts << QStringLiteral("Dark");
    if (!qFuzzyCompare(fontScale, 1.0) && !name.endsWith(QLatin1Char('%')))
        parts << QStringLiteral("%1%").arg(qRound(fontScale * 100));
    if (!locale.isEmpty())
        parts << locale;
    if (widthDp > 0 || heightDp > 0)
        parts << QStringLiteral("%1×%2 dp").arg(widthDp > 0 ? QString::number(widthDp) : QStringLiteral("…"),
                                                heightDp > 0 ? QString::number(heightDp) : QStringLiteral("…"));
    return parts.join(QStringLiteral(" · "));
}

bool Config::operator==(const Config &o) const
{
    return name == o.name && group == o.group && widthDp == o.widthDp && heightDp == o.heightDp && screenWidthDp == o.screenWidthDp
        && screenHeightDp == o.screenHeightDp && dpi == o.dpi && fill == o.fill && showBackground == o.showBackground
        && background == o.background && uiMode == o.uiMode && qFuzzyCompare(fontScale, o.fontScale) && locale == o.locale;
}

Config parseConfig(const QString &arguments, Config c)
{
    const QStringList args = splitArguments(arguments);
    for (int i = 0; i < args.size(); ++i) {
        const QString a = args.at(i);
        static const QRegularExpression kv(QStringLiteral(R"(^(\w+)\s*=\s*(.*)$)"), QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpressionMatch m = kv.match(a);
        const QString key = m.hasMatch() ? m.captured(1) : (i == 0 ? QStringLiteral("name") : QString());
        const QString val = m.hasMatch() ? m.captured(2).trimmed() : a;
        bool ok = false;
        if (key == QLatin1String("name"))
            c.name = stringValue(val);
        else if (key == QLatin1String("group"))
            c.group = stringValue(val);
        else if (key == QLatin1String("widthDp")) {
            const qint64 n = intValue(val, &ok);
            if (ok && n > 0)
                c.widthDp = int(n);
        } else if (key == QLatin1String("heightDp")) {
            const qint64 n = intValue(val, &ok);
            if (ok && n > 0)
                c.heightDp = int(n);
        } else if (key == QLatin1String("showBackground"))
            c.showBackground = val == QLatin1String("true");
        else if (key == QLatin1String("showSystemUi"))
            c.fill = val == QLatin1String("true");
        else if (key == QLatin1String("backgroundColor")) {
            const qint64 n = intValue(val, &ok);
            if (ok)
                c.background = QStringLiteral("#%1").arg(quint32(n & 0xffffffffLL), 8, 16, QLatin1Char('0'));
        } else if (key == QLatin1String("uiMode"))
            c.uiMode = uiModeValue(val);
        else if (key == QLatin1String("fontScale")) {
            QString f = val;
            if (f.endsWith(QLatin1Char('f')) || f.endsWith(QLatin1Char('F')))
                f.chop(1);
            const double d = f.toDouble(&ok);
            if (ok && d > 0)
                c.fontScale = d;
        } else if (key == QLatin1String("locale"))
            c.locale = stringValue(val);
        else if (key == QLatin1String("device"))
            applyDevice(val, c);
    }
    return c;
}

QList<Entry> find(const QString &path, const QString &raw)
{
    QList<Entry> out;
    if (!path.endsWith(QLatin1String(".kt")) || !raw.contains(QLatin1String("Preview")))
        return out;
    const QString text = JvmTools::codeOnly(raw);
    const QString pkg = JvmTools::declaredPackage(raw);
    const QVector<Run> runs = annotationRuns(text);

    static const QRegularExpression annotationClass(QStringLiteral(R"((?:(?:public|internal|private)\s+)*annotation\s+class\s+(\w+))"));
    static const QRegularExpression fun(QStringLiteral(
        R"((?:(?:public|internal|private|protected|open|override|suspend|inline)\s+)*fun\s+(?:`([^`]+)`|(\w+))\s*\()"));

    // Multipreview annotations declared in the file (an annotation class annotated with @Preview, or with another one),
    // with the renderings they stand for.
    QSet<QString> multi;
    QHash<QString, QList<Config>> multiConfigs;
    auto configsOf = [&raw, &multiConfigs](const Run &r) {
        QList<Config> out;
        for (int i = 0; i < r.names.size(); ++i) {
            const QString &n = r.names.at(i);
            const QPair<int, int> a = r.args.at(i);
            if (n == QLatin1String("Preview"))
                out << parseConfig(a.first >= 0 ? raw.mid(a.first, a.second - a.first) : QString());
            else if (multiConfigs.contains(n))
                out << multiConfigs.value(n);
            else if (const QList<Config> b = builtInMultipreview(n); !b.isEmpty())
                out << b;
        }
        return out;
    };
    for (int round = 0; round < 3; ++round)
        for (const Run &r : runs) {
            const QRegularExpressionMatch m = annotationClass.match(text, r.end, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (m.hasMatch() && std::any_of(r.names.cbegin(), r.names.cend(), [&multi](const QString &n) { return isPreview(n, multi); })) {
                multi.insert(m.captured(1));
                multiConfigs.insert(m.captured(1), configsOf(r));
            }
        }

    // Classes and objects with a body, for previews declared inside one.
    struct Cls {
        QString name;
        int open = 0, close = 0;
    };
    QVector<Cls> classes;
    static const QRegularExpression classRe(QStringLiteral(R"(\b(?:class|object|interface)\s+(\w+)|\bcompanion\s+object\b)"));
    static const QRegularExpression declRe(QStringLiteral(R"(\b(?:class|fun|object|interface)\b|;)"));
    for (QRegularExpressionMatchIterator it = classRe.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        if (m.capturedStart() >= 2 && text.mid(m.capturedStart() - 2, 2) == QLatin1String("::"))
            continue;
        const int open = int(text.indexOf(QLatin1Char('{'), m.capturedEnd()));
        if (open < 0 || declRe.match(text.mid(m.capturedEnd(), open - m.capturedEnd())).hasMatch())
            continue;
        classes.append({m.captured(1).isEmpty() ? QStringLiteral("Companion") : m.captured(1), open, matching(text, open, QLatin1Char('{'), QLatin1Char('}'))});
    }

    QSet<int> seen;
    static const QRegularExpression providerRe(QStringLiteral(R"(@PreviewParameter\s*\(\s*(?:provider\s*=\s*)?([\w.]+)\s*::\s*class)"));
    for (const Run &r : runs) {
        if (!std::any_of(r.names.cbegin(), r.names.cend(), [&multi](const QString &n) { return isPreview(n, multi); }))
            continue;
        const QRegularExpressionMatch d = fun.match(text, r.end, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
        if (!d.hasMatch() || seen.contains(int(d.capturedStart())))
            continue;
        seen.insert(int(d.capturedStart()));
        Entry e;
        e.line = lineAt(text, int(d.capturedStart()));
        e.function = d.captured(1).isEmpty() ? d.captured(2) : d.captured(1);
        QStringList chain;
        for (const Cls &c : std::as_const(classes))
            if (c.open < d.capturedStart() && d.capturedStart() < c.close)
                chain << c.name;
        const QString holder = chain.isEmpty() ? JvmTools::fileFacade(path, raw) : chain.join(QLatin1Char('$'));
        e.cls = pkg.isEmpty() ? holder : pkg + QLatin1Char('.') + holder;
        const int open = int(d.capturedEnd()) - 1;
        const int close = matching(text, open, QLatin1Char('('), QLatin1Char(')'));
        // The parameter list as written (annotations and class literals are not inside strings).
        if (const QRegularExpressionMatch p = providerRe.match(text.mid(open, close - open)); p.hasMatch())
            e.provider = jvmClass(p.captured(1), raw, pkg);
        e.configs = configsOf(r);
        if (e.configs.isEmpty()) // a multipreview declared in another file: one plain rendering
            e.configs << Config();
        out << e;
    }
    std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.line < b.line; });
    return out;
}

bool Tooling::inBuildType(const QString &buildType) const
{
    if (!declared)
        return false;
    for (const char *plain : {"implementation", "api", "runtimeOnly"})
        if (configuration == QLatin1String(plain))
            return true;
    for (const char *suffix : {"Implementation", "Api", "RuntimeOnly"})
        if (configuration.endsWith(QLatin1String(suffix))) {
            const QString prefix = configuration.left(configuration.size() - int(qstrlen(suffix)));
            // debugImplementation; a flavor's freeDebugImplementation also ends with the build type
            return prefix == buildType || prefix.endsWith(buildType.left(1).toUpper() + buildType.mid(1));
        }
    return false;
}

Tooling tooling(const QString &root, const QString &buildFile)
{
    Tooling out;
    const QStringList accessors = accessorsOf(VersionCatalog::fileFor(root), kToolingId);
    static const QRegularExpression config(QStringLiteral(R"(^\s*(\w+)\b)"));
    for (const QString &line : codeLines(readFile(buildFile))) {
        if (!mentions(line, kToolingId, accessors))
            continue;
        const QString c = config.match(line).captured(1);
        if (c.isEmpty())
            continue;
        if (!out.declared || c == QLatin1String("implementation") || c == QLatin1String("api")) {
            out.declared = true;
            out.configuration = c;
        }
    }
    return out;
}

Addition addTooling(const QString &root, const QString &buildFile)
{
    Addition a;
    const QString text = readFile(buildFile);
    const bool kts = buildFile.endsWith(QLatin1String(".kts"));
    const QString tomlPath = VersionCatalog::fileFor(root);
    const QString toml = tomlPath.isEmpty() ? QString() : readFile(tomlPath);
    const bool bom = text.contains(QLatin1String("compose-bom")) || text.contains(QLatin1String("compose.bom"));

    // The dependencies block at the top level of the build file.
    static const QRegularExpression depsRe(QStringLiteral(R"(^dependencies\s*\{)"), QRegularExpression::MultilineOption);
    QRegularExpressionMatch dm;
    for (QRegularExpressionMatchIterator it = depsRe.globalMatch(text); it.hasNext();)
        dm = it.next();
    if (!dm.hasMatch()) {
        a.error = QStringLiteral("no dependencies { } block in %1").arg(buildFile.section(QLatin1Char('/'), -1));
        return a;
    }
    const int open = int(dm.capturedEnd()) - 1;
    const int close = matching(text, open, QLatin1Char('{'), QLatin1Char('}'));

    // What the line refers to: a catalog entry (an existing one, or one made from the ui-tooling-preview entry), else
    // the coordinates.
    QString ref;
    if (!toml.isEmpty() && DependencyEdit::buildUsesCatalog(buildFile)) {
        const QStringList have = accessorsOf(tomlPath, kToolingId);
        if (!have.isEmpty()) {
            ref = QStringLiteral("libs.") + have.first();
        } else {
            QStringList lines = toml.split(QLatin1Char('\n'));
            int previewLine = 0;
            for (const VersionCatalog::Item &it : VersionCatalog::libraries(tomlPath))
                if (it.id == kPreviewId)
                    previewLine = it.line;
            QString entry;
            if (previewLine > 0 && previewLine <= lines.size()) {
                // androidx-compose-ui-tooling-preview = { group = "androidx.compose.ui", name = "ui-tooling-preview" … }
                const QString src = lines.at(previewLine - 1);
                QString key = src.section(QLatin1Char('='), 0, 0).trimmed();
                QString body = src.section(QLatin1Char('='), 1);
                body.replace(QLatin1String("ui-tooling-preview"), QLatin1String("ui-tooling"));
                key = key.endsWith(QLatin1String("-preview")) ? key.chopped(8) : key.endsWith(QLatin1String("Preview")) ? key.chopped(7) : key + QStringLiteral("-full");
                entry = key + QStringLiteral(" =") + body;
                lines.insert(previewLine, entry);
            } else if (bom) {
                entry = QStringLiteral("androidx-compose-ui-tooling = { group = \"androidx.compose.ui\", name = \"ui-tooling\" }");
                const int libs = int(lines.indexOf(QStringLiteral("[libraries]")));
                if (libs < 0) {
                    a.error = QStringLiteral("no [libraries] section in the version catalog");
                    return a;
                }
                lines.insert(libs + 1, entry);
            }
            if (!entry.isEmpty()) {
                QString key = entry.section(QLatin1Char('='), 0, 0).trimmed();
                key.replace(QLatin1Char('-'), QLatin1Char('.')).replace(QLatin1Char('_'), QLatin1Char('.'));
                ref = QStringLiteral("libs.") + key;
                a.catalogText = lines.join(QLatin1Char('\n'));
            }
        }
    }
    if (ref.isEmpty()) {
        QString version;
        static const QRegularExpression previewVersion(QStringLiteral(R"(androidx\.compose\.ui:ui-tooling-preview:([\w.\-]+))"));
        if (const QRegularExpressionMatch m = previewVersion.match(text); m.hasMatch())
            version = m.captured(1);
        if (version.isEmpty() && !bom) {
            a.error = QStringLiteral("no Compose BOM or ui-tooling-preview version to take the version from");
            return a;
        }
        const QString coord = version.isEmpty() ? kToolingId : kToolingId + QLatin1Char(':') + version;
        ref = kts ? QStringLiteral("\"%1\"").arg(coord) : QStringLiteral("'%1'").arg(coord);
    }
    a.line = kts ? QStringLiteral("debugImplementation(%1)").arg(ref) : QStringLiteral("debugImplementation %1").arg(ref);

    // After the ui-tooling-preview line when there is one, else at the end of the block; indented like the block.
    const QString block = text.mid(open + 1, close - open - 1);
    static const QRegularExpression indentRe(QStringLiteral(R"(\n([ \t]+)\S)"));
    const QString indent = indentRe.match(block).hasMatch() ? indentRe.match(block).captured(1) : QStringLiteral("    ");
    int at = close;
    const QStringList previewAcc = accessorsOf(tomlPath, kPreviewId);
    int lineStart = open + 1;
    for (const QString &l : block.split(QLatin1Char('\n'))) {
        const int lineEnd = lineStart + int(l.size());
        if (!l.trimmed().startsWith(QLatin1String("//")) && mentions(l, kPreviewId, previewAcc))
            at = lineEnd + 1;
        lineStart = lineEnd + 1;
    }
    if (at == close) {
        // before the closing brace's line
        const int nl = int(text.lastIndexOf(QLatin1Char('\n'), close));
        at = nl > open ? nl + 1 : close;
        a.buildText = text.left(at) + indent + a.line + QLatin1Char('\n') + text.mid(at);
        if (nl <= open) // dependencies { } on one line
            a.buildText = text.left(close) + QLatin1Char('\n') + indent + a.line + QLatin1Char('\n') + text.mid(close);
    } else {
        a.buildText = text.left(at) + indent + a.line + QLatin1Char('\n') + text.mid(at);
    }
    return a;
}

} // namespace ComposePreview
