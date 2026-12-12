#pragma once

#include <QString>
#include <QStringList>

namespace agent {

// Which run_command lines the QODE chat runs without asking. The user grants command prefixes ("npm test",
// "./gradlew test", "python -m pytest", "ls"), for the chat or always (per project / every project); a line runs
// without asking only when every part of it (between && || ; | & and line breaks) starts with a granted prefix and
// none with an "always ask" one. Lines with command substitution, redirection into files, eval or a secret file
// always ask. The deny list (commandDenied) is checked by run_command itself and wins over every grant.
// See dev-docs/agent.md ("Command permissions").
namespace CommandRules {

// The parts of a command line between && || ; | & and line breaks (quotes respected, empty parts dropped).
QStringList parts(const QString &line);
// The prefix a grant for this part would use ("" = the part cannot be granted: it starts with an assignment or a
// shell symbol). The first word, plus the subcommand for tools that have them (npm test, git status, cargo build,
// npm run build, python -m pytest).
QString prefix(const QString &part);
// The part starts with the prefix's words.
bool matches(const QString &part, const QString &prefix);
// Why no grant covers this line ("" = one can): $( ), backticks, process substitution, eval / source, redirection into
// a file, a secret file named in it.
QString notGrantable(const QString &line);

struct Verdict {
    bool allowed = false;  // runs without asking
    QStringList offer;     // prefixes to offer as grants on the card ("" entries never; empty = offer nothing)
    QString why;           // why nothing is offered (notGrantable, or an "always ask" match)
};
Verdict check(const QString &line, const QStringList &allow, const QStringList &ask);

// Read-only commands the Command Permissions dialog suggests (never on until the user adds them).
QStringList suggested();

} // namespace CommandRules
} // namespace agent
