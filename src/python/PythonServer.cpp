#include "python/PythonServer.h"

void PythonServer::adjustEnvironment(QProcessEnvironment &env)
{
    env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
    env.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    env.remove(QStringLiteral("PORT")); // none of the three reads it; the port is a flag
}

void PythonServer::scan(const QString &line)
{
    if (m_state == State::Starting && (line.contains(QLatin1String("Address already in use")) || line.contains(QLatin1String("already in use"))))
        m_error = tr("The port is already in use (another server runs there)");
    else if (m_state == State::Starting && line.contains(QLatin1String("No module named")))
        m_error = line.trimmed();
    DevServer::scan(line);
}
