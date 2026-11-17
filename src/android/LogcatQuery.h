#pragma once

#include "android/Logcat.h"

#include <QList>
#include <QRegularExpression>
#include <QString>

// The Logcat panel's filter field (Qt Core), in the spirit of Android Studio's query syntax:
//
//   tag:Foo  message:bar  package:mine  package:com.example  level:W  pid:1234  tid:1250  is:crash  is:anr  words
//
// `key:` contains (case ignored), `key=:` is exact, `key~:` a regular expression; a leading `-` excludes. Terms of the
// same key are alternatives (tag:A tag:B = either tag), different keys must all hold, exclusions always apply; plain
// words must each occur in the message or the tag. Values with spaces go in quotes (tag:"My Tag"). `msg:` is short for
// `message:`; `level:` keeps that level and the ones above it.
class LogcatQuery
{
public:
    // What the view knows about an entry beyond its own fields.
    struct Context {
        bool app = false;  // a process of the app (or a notice about it, such as its ANR)
        QString process;   // the process name, when an ActivityManager "Start proc" line named it
        bool crash = false; // AndroidRuntime's FATAL EXCEPTION
        bool anr = false;  // ActivityManager's "ANR in …"
    };

    static LogcatQuery parse(const QString &text);

    bool isEmpty() const { return m_terms.isEmpty() && m_minLevel < 0; }
    QString error() const { return m_error; } // a regular expression that does not compile; "" when fine
    int minLevel() const { return m_minLevel; } // index in "VDIWEA", -1 when none
    bool hasPackage() const { return m_hasPackage; } // then the view's "This app" switch does not apply
    bool matches(const Logcat::Entry &e, const Context &c) const;

    static int levelOf(const QString &word); // "W", "warn", "warning" → 3; -1 when not a level

private:
    enum class Key { Text, Tag, Message, Package, Pid, Tid, Is };
    enum class Op { Contains, Exact, Regex };
    struct Term {
        Key key = Key::Text;
        Op op = Op::Contains;
        bool negate = false;
        QString value;
        QRegularExpression re;
    };
    bool test(const Term &t, const Logcat::Entry &e, const Context &c) const;

    QList<Term> m_terms;
    QString m_error;
    int m_minLevel = -1;
    bool m_hasPackage = false;
};
