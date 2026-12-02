#include "android/KeepRuleCheck.h"

#include "android/PermissionCheck.h"

#include <QRegularExpression>
#include <QSet>

namespace KeepRuleCheck {
namespace {

const QSet<QString> &stdTypes()
{
    static const QSet<QString> s = {
        QStringLiteral("List"), QStringLiteral("MutableList"), QStringLiteral("ArrayList"), QStringLiteral("LinkedList"),
        QStringLiteral("Map"), QStringLiteral("MutableMap"), QStringLiteral("HashMap"), QStringLiteral("LinkedHashMap"),
        QStringLiteral("TreeMap"), QStringLiteral("Set"), QStringLiteral("MutableSet"), QStringLiteral("HashSet"),
        QStringLiteral("LinkedHashSet"), QStringLiteral("Collection"), QStringLiteral("Iterable"), QStringLiteral("Array"),
        QStringLiteral("String"), QStringLiteral("CharSequence"), QStringLiteral("Int"), QStringLiteral("Integer"),
        QStringLiteral("Long"), QStringLiteral("Short"), QStringLiteral("Byte"), QStringLiteral("Double"),
        QStringLiteral("Float"), QStringLiteral("Boolean"), QStringLiteral("Char"), QStringLiteral("Character"),
        QStringLiteral("Number"), QStringLiteral("Any"), QStringLiteral("Object"), QStringLiteral("Unit"),
        QStringLiteral("Pair"), QStringLiteral("Triple"), QStringLiteral("JsonObject"), QStringLiteral("JsonArray"),
        QStringLiteral("JsonElement"), QStringLiteral("BigDecimal"), QStringLiteral("BigInteger"), QStringLiteral("Date"),
        QStringLiteral("IntArray"), QStringLiteral("LongArray"), QStringLiteral("DoubleArray"), QStringLiteral("FloatArray"),
        QStringLiteral("BooleanArray"), QStringLiteral("ByteArray"), QStringLiteral("CharArray"), QStringLiteral("ShortArray"),
        QStringLiteral("Void"), QStringLiteral("T"), QStringLiteral("DataSnapshot"), QStringLiteral("DocumentSnapshot")};
    return s;
}

// The '(' at `open` → the offset after its ')' (nested parentheses counted; text already masked).
int closeParen(const QString &m, int open)
{
    int depth = 0;
    for (int i = open; i < m.size(); ++i) {
        if (m.at(i) == QLatin1Char('('))
            ++depth;
        else if (m.at(i) == QLatin1Char(')') && --depth == 0)
            return i + 1;
    }
    return int(m.size());
}

// Type names inside generic arguments "List<User>, Map<String, Item>" → User, Item (offsets in the text).
void typeNames(const QString &m, int from, int to, const Use &base, QList<Use> *out)
{
    static const QRegularExpression ident(QStringLiteral(R"(\b([A-Z]\w*(?:\.[A-Z]\w*)*|(?:[a-z_]\w*\.)+[A-Z]\w*)\b)"));
    auto it = ident.globalMatch(m.mid(from, to - from));
    while (it.hasNext()) {
        const auto x = it.next();
        const QString name = x.captured(1);
        const QString simple = name.section(QLatin1Char('.'), -1);
        if (stdTypes().contains(simple) || stdTypes().contains(name))
            continue;
        Use u = base;
        u.start = from + int(x.capturedStart(1));
        u.length = int(name.size());
        u.className = name;
        out->append(u);
    }
}

// The class literal arguments of a call: X::class.java (Kotlin), X.class (Java).
void classLiterals(const QString &m, int from, int to, const Use &base, QList<Use> *out)
{
    static const QRegularExpression lit(QStringLiteral(R"(([A-Za-z_][\w.]*)\s*(?:::\s*class\s*\.\s*java|\.\s*class)\b)"));
    auto it = lit.globalMatch(m.mid(from, to - from));
    while (it.hasNext()) {
        const auto x = it.next();
        const QString name = x.captured(1);
        if (stdTypes().contains(name.section(QLatin1Char('.'), -1)) || !name.section(QLatin1Char('.'), -1).at(0).isUpper())
            continue;
        Use u = base;
        u.start = from + int(x.capturedStart(1));
        u.length = int(name.size());
        u.className = name;
        out->append(u);
    }
}

// Calls of `names` → the class literals in their arguments and the type arguments before them (fromJson<User>(…)).
void calls(const QString &m, const QString &names, const Use &base, QList<Use> *out)
{
    const QRegularExpression re(QStringLiteral(R"(\.\s*(?:%1)\s*(<[^()\n;]*>)?\s*\()").arg(names));
    auto it = re.globalMatch(m);
    while (it.hasNext()) {
        const auto x = it.next();
        if (x.capturedLength(1) > 0)
            typeNames(m, int(x.capturedStart(1)) + 1, int(x.capturedEnd(1)) - 1, base, out);
        const int open = int(x.capturedEnd()) - 1;
        classLiterals(m, open, closeParen(m, open), base, out);
    }
}

} // namespace

QList<Use> find(const QString &text, bool kotlin)
{
    QList<Use> out;
    const QString m = PermissionCheck::masked(text, kotlin);
    if (text.contains(QLatin1String("com.google.gson"))) {
        Use base;
        base.library = QStringLiteral("Gson");
        calls(m, QStringLiteral("fromJson"), base, &out);
        static const QRegularExpression token(QStringLiteral(R"(\bTypeToken\s*<)"));
        auto it = token.globalMatch(m);
        while (it.hasNext()) {
            const auto x = it.next();
            int depth = 1, i = int(x.capturedEnd());
            for (; i < m.size() && depth > 0; ++i)
                depth += m.at(i) == QLatin1Char('<') ? 1 : m.at(i) == QLatin1Char('>') ? -1 : 0;
            typeNames(m, int(x.capturedEnd()), i - 1, base, &out);
        }
    }
    if (text.contains(QLatin1String("com.squareup.moshi"))) {
        Use base;
        base.library = QStringLiteral("Moshi");
        calls(m, QStringLiteral("adapter"), base, &out);
    }
    if (text.contains(QLatin1String("firebase"))) {
        Use base;
        base.library = QStringLiteral("Firebase");
        base.kind = Kind::Members;
        calls(m, QStringLiteral("getValue|toObject|toObjects"), base, &out);
    }
    std::sort(out.begin(), out.end(), [](const Use &a, const Use &b) { return a.start < b.start; });
    return out;
}

QString qualify(const QString &text, const QString &name)
{
    const QStringList parts = name.split(QLatin1Char('.'));
    // Already qualified: a lowercase package segment first.
    if (parts.size() > 1 && parts.first().at(0).isLower()) {
        // com.app.Outer.Inner → com.app.Outer$Inner
        int firstClass = 0;
        while (firstClass < parts.size() && !parts.at(firstClass).at(0).isUpper())
            ++firstClass;
        if (firstClass >= parts.size() - 1)
            return name;
        return parts.mid(0, firstClass + 1).join(QLatin1Char('.')) + QLatin1Char('$') + parts.mid(firstClass + 1).join(QLatin1Char('$'));
    }
    const QString outer = parts.first();
    QString base;
    const QRegularExpression imp(QStringLiteral(R"(^\s*import\s+([\w.]+)\.%1\s*;?\s*$)").arg(QRegularExpression::escape(outer)),
                                 QRegularExpression::MultilineOption);
    const auto im = imp.match(text);
    if (im.hasMatch()) {
        base = im.captured(1) + QLatin1Char('.') + outer;
    } else {
        static const QRegularExpression pkg(QStringLiteral(R"(^\s*package\s+([\w.]+))"), QRegularExpression::MultilineOption);
        const auto pm = pkg.match(text);
        base = pm.hasMatch() ? pm.captured(1) + QLatin1Char('.') + outer : outer;
    }
    for (int i = 1; i < parts.size(); ++i)
        base += QLatin1Char('$') + parts.at(i);
    return base;
}

QString rule(const Use &use, const QString &q)
{
    switch (use.kind) {
    case Kind::Fields:
        return QStringLiteral("-keep class %1 { <init>(...); <fields>; }").arg(q);
    case Kind::Members:
        return QStringLiteral("-keep class %1 { *; }").arg(q);
    case Kind::Class:
        return QStringLiteral("-keep class %1 { <init>(...); }").arg(q);
    case Kind::Method:
        return QStringLiteral("-keepclassmembers class %1 { *** %2(...); }").arg(q, use.member);
    case Kind::Field:
        return QStringLiteral("-keepclassmembers class %1 { *** %2; }").arg(q, use.member);
    }
    return QString();
}

QStringList keptPatterns(const QString &line)
{
    QString l = line.trimmed();
    const int hash = int(l.indexOf(QLatin1Char('#')));
    if (hash >= 0)
        l = l.left(hash).trimmed();
    if (!l.startsWith(QLatin1String("-keep")) || l.startsWith(QLatin1String("-keepattributes"))
        || l.startsWith(QLatin1String("-keeppackagenames")) || l.startsWith(QLatin1String("-keepdirectories")))
        return {};
    // "-keep[,modifiers] [@Annotation] [public|final|abstract]* (class|interface|enum|@interface) names [extends X] { … }"
    static const QRegularExpression spec(QStringLiteral(R"(\b(?:class|interface|enum)\s+([^\s{]+(?:\s*,\s*[^\s{,]+)*))"));
    const auto m = spec.match(l);
    if (!m.hasMatch())
        return {};
    QStringList out;
    for (QString p : m.captured(1).split(QLatin1Char(','))) {
        p = p.trimmed();
        if (p.isEmpty() || p.startsWith(QLatin1Char('!')) || p == QLatin1String("extends") || p == QLatin1String("implements"))
            continue;
        out << p;
    }
    return out;
}

bool matches(const QString &pattern, const QString &qualified)
{
    QString re;
    for (int i = 0; i < pattern.size(); ++i) {
        const QChar c = pattern.at(i);
        if (c == QLatin1Char('*') && i + 1 < pattern.size() && pattern.at(i + 1) == QLatin1Char('*')) {
            re += QStringLiteral(".*");
            ++i;
        } else if (c == QLatin1Char('*')) {
            re += QStringLiteral("[^.]*");
        } else if (c == QLatin1Char('?')) {
            re += QStringLiteral("[^.]");
        } else {
            re += QRegularExpression::escape(QString(c));
        }
    }
    return QRegularExpression(QRegularExpression::anchoredPattern(re)).match(qualified).hasMatch();
}

bool covered(const QString &rulesText, const QString &qualified)
{
    // A class kept for one use counts for all: rules here are about names R8 must not change.
    for (const QString &line : rulesText.split(QLatin1Char('\n')))
        for (const QString &p : keptPatterns(line))
            if (matches(p, qualified))
                return true;
    return false;
}

QList<BroadRule> broadRules(const QString &t, const QStringList &appClasses)
{
    QList<BroadRule> out;
    int pos = 0;
    for (const QString &raw : t.split(QLatin1Char('\n'))) {
        const int lineStart = pos;
        pos += int(raw.size()) + 1;
        QString line = raw;
        const int hash = int(line.indexOf(QLatin1Char('#')));
        if (hash >= 0)
            line = line.left(hash);
        const QString s = line.trimmed();
        if (s.isEmpty())
            continue;
        BroadRule b;
        b.start = lineStart + int(raw.indexOf(s.at(0)));
        b.length = int(s.size());
        const QString option = s.section(QLatin1Char(' '), 0, 0);
        if (option == QLatin1String("-dontshrink"))
            b.message = QObject::tr("-dontshrink keeps every unused class and member of the app and its libraries in the release build");
        else if (option == QLatin1String("-dontobfuscate"))
            b.message = QObject::tr("-dontobfuscate turns renaming off for the whole app: a bigger release build, with readable code");
        else if (option == QLatin1String("-dontoptimize"))
            b.message = QObject::tr("-dontoptimize turns R8's optimizations off for the whole app (AGP 9 already drops it from libraries' rules)");
        else if (option == QLatin1String("-ignorewarnings"))
            b.message = QObject::tr("-ignorewarnings lets R8 build with missing classes: the app then fails at run time instead. Add the "
                                    "-dontwarn lines R8 suggests (missing_rules.txt) for the classes you know are not needed");
        if (!b.message.isEmpty()) {
            out << b;
            continue;
        }
        if (!s.startsWith(QLatin1String("-keep")) || s.startsWith(QLatin1String("-keepnames")) || s.startsWith(QLatin1String("-keepclassmembernames"))
            || s.startsWith(QLatin1String("-keepclasseswithmembernames")) || s.contains(QLatin1String("allowobfuscation"))
            || s.contains(QLatin1String("allowshrinking")))
            continue;
        // Whole classes: every member ({ *; }) or only the class (no member list keeps the class and its name).
        const int brace = int(s.indexOf(QLatin1Char('{')));
        const QString members = brace >= 0 ? s.mid(brace) : QString();
        const bool whole = brace < 0 || QRegularExpression(QStringLiteral(R"(^\{\s*\*\s*;\s*\}?)")).match(members).hasMatch();
        // Class specs that name a supertype or an annotation ("class * extends Fragment", "@Keep class *") are targeted.
        if (!whole || s.contains(QLatin1String(" extends ")) || s.contains(QLatin1String(" implements ")) || s.contains(QLatin1Char('@')))
            continue;
        for (const QString &p : keptPatterns(s)) {
            if (!p.contains(QLatin1Char('*')))
                continue;
            int kept = 0;
            for (const QString &c : appClasses)
                if (matches(p, c))
                    ++kept;
            const QString prefix = p.section(QLatin1Char('*'), 0, 0);
            const int segments = int(prefix.count(QLatin1Char('.')));
            if (p == QLatin1String("*") || p == QLatin1String("**")) {
                b.message = QObject::tr("Keeps every class of the app and its libraries whole: R8 can remove and rename nothing");
            } else if (kept >= 5) {
                b.message = QObject::tr("Keeps %1 of the app's classes whole (%2): R8 cannot remove or rename them. Keep only the classes "
                                        "found by name: QODE marks Gson, Moshi and Firebase models in the code")
                                .arg(kept)
                                .arg(p);
            } else if (kept == 0 && segments <= 2) {
                b.message = QObject::tr("Keeps every class under %1 whole, so R8 cannot shrink that library. Libraries ship the rules they "
                                        "need: this is rarely necessary")
                                .arg(prefix.endsWith(QLatin1Char('.')) ? prefix.chopped(1) : prefix);
            } else {
                continue;
            }
            b.kept = kept;
            out << b;
            break;
        }
    }
    return out;
}

bool keptByAnnotation(const QString &text, const QString &simpleName, const QString &library)
{
    const QRegularExpression decl(QStringLiteral(R"(\b(?:class|object|interface|record)\s+%1\b)").arg(QRegularExpression::escape(simpleName)));
    const auto m = decl.match(text);
    if (!m.hasMatch())
        return false;
    // The annotations sit between the previous declaration's end and this one: look back over a few lines.
    const int from = qMax(0, int(text.lastIndexOf(QLatin1Char('}'), m.capturedStart())) + 1);
    const QString head = text.mid(from, m.capturedStart() - from);
    if (QRegularExpression(QStringLiteral(R"(@(?:androidx\.annotation\.)?Keep\b)")).match(head).hasMatch())
        return true;
    if (library == QLatin1String("Moshi") && QRegularExpression(QStringLiteral(R"(@JsonClass\s*\(\s*generateAdapter\s*=\s*true)")).match(head).hasMatch())
        return true;
    return false;
}

} // namespace KeepRuleCheck
