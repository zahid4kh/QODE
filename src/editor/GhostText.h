#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QVector>
#include <functional>

class CodeEditor;
class Document;
class InlineClient;
class QTimer;

// Suggested next lines (ghost text): sends what an editor's ghostTextWanted() asks for to a small fast model and
// streams the answer back into it with setGhostText(). One request at a time, for the editor the user types in; the
// next keystroke cancels it. Off unless SettingsManager::ghostText() is on.
//
// The model is the fast one of the inline edit model's provider (Gemini 3.5 Flash-Lite or Claude Haiku 5.5), else of
// the other provider when only its key is set. A request carries the file's project-relative path, its language and
// up to 60 lines before and 20 after the caret; never for a secret file (AiEnv::isSensitive). At most kHourlyCap
// requests an hour.
class GhostText : public QObject
{
    Q_OBJECT
public:
    static constexpr int kHourlyCap = 120;

    explicit GhostText(QObject *parent = nullptr);

    // The project root, for keys from a project .env and relative paths ("" = none).
    void setRootProvider(std::function<QString()> root) { m_root = std::move(root); }
    void attach(CodeEditor *editor, Document *doc);

    struct Status {
        bool on = false;
        QString model;          // "" = no key for either provider
        int lastHour = 0;       // requests sent in the last hour
        QDateTime capUntil;     // valid while the hourly cap is reached
        int lastMs = -1;        // time to the first text of the last answer
        QString error;          // last failure (a rejected key, …)
    };
    Status status() const;

signals:
    void statusChanged();

private:
    void request(CodeEditor *editor, Document *doc, int id, int position);
    void cancel();
    QString pickModel(QString *key) const;
    static QString clean(const QString &answer, const QString &linePrefix, const QString &lineRest);

    InlineClient *m_client;
    QTimer *m_deadline;
    std::function<QString()> m_root;
    QPointer<CodeEditor> m_editor;
    int m_id = 0;
    QString m_answer, m_prefix, m_rest;
    QElapsedTimer m_clock;
    bool m_firstText = false;
    QVector<qint64> m_sent; // ms since epoch, the last hour
    int m_lastMs = -1;
    QString m_error;
};
