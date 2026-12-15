#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// Missing translations of an Android strings table filled in by one request to the chat's model (Qt Core: the prompt and
// the checks; MainWindow sends it, ValuesTable writes the answer through ResourceXml).
//
// The model gets the default texts as plain text (what the app shows, escapes resolved) in a JSON object and answers
// the same keys in the target language. QODE escapes the answers for aapt2 itself, so the prompt asks for plain text and
// names what QODE escapes. An answer is kept only when its format placeholders (%s, %1$d, %%) are those of the default
// text; a plural's quantities may differ from the default's (the target language's own), each one checked against the
// default's "other" text, and may leave out a placeholder (as "one" often does) but not add one.
namespace StringTranslate {

struct Item {
    QString name;               // the resource name
    QStringList quantities;     // plurals: the default's quantities; empty for a string
    QHash<QString, QString> texts; // quantity ("" for a string) → the default's plain text
    bool plural() const { return !quantities.isEmpty(); }
};

struct Answer {
    QHash<QString, QString> strings;                      // name → text
    QHash<QString, QList<QPair<QString, QString>>> plurals; // name → (quantity, text) in CLDR order
    QStringList rejected;                                 // "name: why", for the user
};

// The most items sent in one request (the rest wait for the next one).
inline constexpr int kMaxItems = 150;

QString systemPrompt();
// `language`: "German", `code`: the values folder's qualifier ("de", "pt-rBR", "b+sr+Latn"). `appName`: the default
// app_name (context for the model), may be empty.
QString userPrompt(const QString &language, const QString &code, const QString &appName, const QList<Item> &items);
// The model's reply (a JSON object, maybe in a code fence). `error` is set when there is no object at all.
Answer parse(const QString &reply, const QList<Item> &items, QString *error);

// The format placeholders of a text, sorted ("%1$s", "%d"; "%%" included). For tests.
QStringList placeholders(const QString &text);

} // namespace StringTranslate
