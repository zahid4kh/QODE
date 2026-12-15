#include "android/StringTranslate.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace StringTranslate {

namespace {

const QStringList &cldrQuantities()
{
    static const QStringList q{QStringLiteral("zero"), QStringLiteral("one"), QStringLiteral("two"),
                               QStringLiteral("few"), QStringLiteral("many"), QStringLiteral("other")};
    return q;
}

bool subset(QStringList part, QStringList whole)
{
    for (const QString &p : std::as_const(part)) {
        const int at = int(whole.indexOf(p));
        if (at < 0)
            return false;
        whole.removeAt(at);
    }
    return true;
}

} // namespace

QStringList placeholders(const QString &text)
{
    // java.util.Formatter's: %[index$][flags][width][.precision]conversion, and %n / %%.
    static const QRegularExpression re(QStringLiteral(R"(%(?:\d+\$)?[-#+ 0,(<]*\d*(?:\.\d+)?(?:[tT][a-zA-Z]|[a-zA-Z%]))"));
    QStringList out;
    auto it = re.globalMatch(text);
    while (it.hasNext())
        out << it.next().captured(0);
    std::sort(out.begin(), out.end());
    return out;
}

QString systemPrompt()
{
    return QStringLiteral(
        "You translate the user-visible texts of an Android app. Answer with one JSON object and nothing else.\n"
        "- Keep every format placeholder exactly as written (%s, %d, %1$s, %2$d, %.1f, %%): the app fills them in. Move "
        "them where the sentence needs them, never translate, drop or add one.\n"
        "- Write plain text as the user reads it. Do not escape anything for Android or XML (no \\', no &amp;, no "
        "quotes around the text): the editor escapes apostrophes, quotes, a leading @ or ?, & and < itself. A line "
        "break is a real newline in the JSON string (\\n).\n"
        "- Keep the tone and length of the original: these are button labels, titles and messages on a phone screen. "
        "Keep product names, brand names and code identifiers as they are.\n"
        "- A key name#quantity is one form of a plural. Give the forms the target language uses (CLDR plural "
        "categories: zero, one, two, few, many, other; \"other\" always), each as its own key name#quantity, built from "
        "the original forms.");
}

QString userPrompt(const QString &language, const QString &code, const QString &appName, const QList<Item> &items)
{
    QJsonObject source;
    for (const Item &it : items) {
        if (it.plural()) {
            for (const QString &q : it.quantities)
                source.insert(it.name + QLatin1Char('#') + q, it.texts.value(q));
        } else {
            source.insert(it.name, it.texts.value(QString()));
        }
    }
    QString text = QStringLiteral("Translate these texts into %1 (Android resource qualifier %2).").arg(language, code);
    if (!appName.isEmpty())
        text += QStringLiteral(" They belong to the app \"%1\".").arg(appName);
    text += QStringLiteral(" The keys are resource names that hint at where a text is shown. Answer with the same keys "
                           "(for plurals: the target language's forms).\n\n");
    text += QString::fromUtf8(QJsonDocument(source).toJson(QJsonDocument::Indented));
    return text;
}

Answer parse(const QString &reply, const QList<Item> &items, QString *error)
{
    Answer out;
    const int open = int(reply.indexOf(QLatin1Char('{')));
    const int close = int(reply.lastIndexOf(QLatin1Char('}')));
    if (open < 0 || close <= open) {
        *error = QStringLiteral("The answer held no JSON object.");
        return out;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.mid(open, close - open + 1).toUtf8(), &pe);
    if (!doc.isObject()) {
        *error = QStringLiteral("The answer was not valid JSON (%1).").arg(pe.errorString());
        return out;
    }
    const QJsonObject o = doc.object();
    QHash<QString, const Item *> byName;
    for (const Item &it : items)
        byName.insert(it.name, &it);
    QHash<QString, QHash<QString, QString>> plural; // name → quantity → text
    for (auto it = o.begin(); it != o.end(); ++it) {
        const QString key = it.key();
        const QString text = it.value().toString();
        const QString name = key.section(QLatin1Char('#'), 0, 0);
        const QString quantity = key.contains(QLatin1Char('#')) ? key.section(QLatin1Char('#'), 1) : QString();
        const Item *item = byName.value(name);
        if (!item || item->plural() != !quantity.isEmpty())
            continue; // not asked for
        if (text.trimmed().isEmpty()) {
            out.rejected << QStringLiteral("%1: empty").arg(key);
            continue;
        }
        if (item->plural()) {
            if (!cldrQuantities().contains(quantity))
                continue;
            plural[name].insert(quantity, text);
            continue;
        }
        if (placeholders(text) != placeholders(item->texts.value(QString()))) {
            out.rejected << QStringLiteral("%1: the placeholders changed (%2 → %3)")
                                .arg(key, placeholders(item->texts.value(QString())).join(QLatin1Char(' ')), placeholders(text).join(QLatin1Char(' ')));
            continue;
        }
        out.strings.insert(name, text);
    }
    for (auto it = plural.begin(); it != plural.end(); ++it) {
        const Item *item = byName.value(it.key());
        const QString other = item->texts.value(QStringLiteral("other"), item->texts.value(item->quantities.value(0)));
        const QStringList allowed = placeholders(other);
        if (!it.value().contains(QStringLiteral("other"))) {
            out.rejected << QStringLiteral("%1: no \"other\" form").arg(it.key());
            continue;
        }
        QString bad;
        QList<QPair<QString, QString>> forms;
        for (const QString &q : cldrQuantities()) {
            if (!it.value().contains(q))
                continue;
            const QString &text = it.value().value(q);
            const QStringList found = placeholders(text);
            // "other" keeps every placeholder; another form may leave one out ("One file") but adds none.
            if (q == QLatin1String("other") ? found != allowed : !subset(found, allowed)) {
                bad = QStringLiteral("%1#%2: the placeholders changed (%3 → %4)").arg(it.key(), q, allowed.join(QLatin1Char(' ')), found.join(QLatin1Char(' ')));
                break;
            }
            forms.append({q, text});
        }
        if (!bad.isEmpty()) {
            out.rejected << bad;
            continue;
        }
        out.plurals.insert(it.key(), forms);
    }
    return out;
}

} // namespace StringTranslate
