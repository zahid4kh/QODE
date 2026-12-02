#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>

// The project's android.util.Log calls (Log.v / d / i / w / e / wtf) in Kotlin and Java files, indexed by tag, so a
// Logcat line can open the call that printed it. A call's tag is a string literal or a constant (`const val TAG = "X"`,
// `static final String TAG = "X"`, `X::class.java.simpleName`, `javaClass.simpleName`, `X.class.getSimpleName()`),
// looked up in the same file first, then in the project when only one file declares it. Its message is reduced to the
// literal text it contains (Kotlin templates, `+` concatenation and format specifiers are holes), and a log line is
// matched against those pieces in order. Timber and other wrappers are not read.
class LogCalls : public QObject
{
    Q_OBJECT
public:
    struct Call {
        QString path;
        int line = 0;          // 1-based
        QString tag;           // resolved tag ("" until resolved)
        QString tagRef;        // the constant's name when the tag is not a literal
        QStringList parts;     // the message's literal pieces, in order
        bool startsWithText = false, endsWithText = false;
    };
    struct FileCalls {
        QList<Call> calls;
        QHash<QString, QString> consts; // name → value (string constants and class-name tags)
    };

    explicit LogCalls(QObject *parent = nullptr);
    ~LogCalls() override;

    // Reads every .kt / .java file of `files` in the background, then emits updated().
    void rebuild(const QStringList &files);
    // A saved file: read again now (its text as saved).
    void updateFile(const QString &path, const QString &text);
    void clear();

    // The call that printed `message` with `tag`: false when none or several fit equally well with nothing to go by.
    bool find(const QString &tag, const QString &message, QString *path, int *line) const;
    bool isEmpty() const { return m_byTag.isEmpty(); }

    // Thread-safe: the calls and constants of one file.
    static FileCalls scan(const QString &path, const QString &text);

signals:
    void updated();

private:
    void reindex();

    QHash<QString, FileCalls> m_files;
    QHash<QString, QList<Call>> m_byTag;
    int m_generation = 0;
};
