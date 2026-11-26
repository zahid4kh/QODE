#include "android/Keystore.h"

#include "jvm/JdkScanner.h"
#include "platform/AppPaths.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>

namespace {

const QString kPassEnv = QStringLiteral("QODE_KEYSTORE_PASSWORD");

QString escapeRdn(const QString &value)
{
    QString out;
    const QString v = value.trimmed();
    for (int i = 0; i < v.size(); ++i) {
        const QChar c = v.at(i);
        if (QStringLiteral(",+\"\\<>;=").contains(c) || (i == 0 && (c == QLatin1Char('#') || c == QLatin1Char(' '))))
            out += QLatin1Char('\\');
        out += c;
    }
    return out;
}

// keytool's own messages: "keytool error: java.io.IOException: keystore password was incorrect" → the part after the
// last exception class.
QString keytoolError(const QString &output, int exitCode)
{
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QString l = line.trimmed();
        if (!l.startsWith(QLatin1String("keytool error:")))
            continue;
        QString msg = l.mid(14).trimmed();
        static const QRegularExpression exc(QStringLiteral(R"(^(?:[\w$]+\.)+[\w$]*(?:Exception|Error):\s*)"));
        msg.remove(exc);
        return msg.isEmpty() ? l : msg;
    }
    const QString t = output.trimmed();
    return t.isEmpty() ? QObject::tr("keytool ended with exit code %1").arg(exitCode) : t.section(QLatin1Char('\n'), -3);
}

void runKeytool(QObject *context, const QString &keytoolPath, const QStringList &args, const QString &password,
                const std::function<void(int code, const QString &output)> &done)
{
    auto *p = new QProcess(context);
    p->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(kPassEnv, password);
    p->setProcessEnvironment(env);
    QObject::connect(p, &QProcess::finished, p, [p, done](int code, QProcess::ExitStatus status) {
        const QString out = Platform::decodeOutput(p->readAll());
        p->deleteLater();
        done(status == QProcess::NormalExit ? code : -1, out);
    });
    QObject::connect(p, &QProcess::errorOccurred, p, [p, done, keytoolPath](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        done(-1, QObject::tr("keytool error: Could not run %1").arg(keytoolPath));
    });
    // English messages, so the alias list and the errors read the same everywhere.
    QStringList all{QStringLiteral("-J-Duser.language=en"), QStringLiteral("-J-Duser.country=US")};
    all << args;
    Platform::setCommand(p, keytoolPath, all);
    p->start();
}

} // namespace

namespace Keystore {

bool Subject::isEmpty() const
{
    return name.trimmed().isEmpty() && unit.trimmed().isEmpty() && organization.trimmed().isEmpty() && city.trimmed().isEmpty()
           && state.trimmed().isEmpty() && country.trimmed().isEmpty();
}

QString Subject::distinguishedName() const
{
    QStringList parts;
    const std::pair<const char *, const QString *> fields[] = {{"CN", &name}, {"OU", &unit}, {"O", &organization},
                                                               {"L", &city},  {"ST", &state}, {"C", &country}};
    for (const auto &[key, value] : fields)
        if (!value->trimmed().isEmpty())
            parts << QLatin1String(key) + QLatin1Char('=') + escapeRdn(*value);
    return parts.join(QStringLiteral(", "));
}

QString keytool(const QString &projectRoot)
{
    const QList<JdkScanner::Jdk> all = JdkScanner::scan();
    auto toolOf = [](const JdkScanner::Jdk &j) {
        const QString t = j.home + QStringLiteral("/bin/keytool") + Platform::exeSuffix();
        return QFileInfo(t).isFile() ? t : QString();
    };
    if (!projectRoot.isEmpty()) {
        const JdkScanner::Needs n = JdkScanner::needsOf(projectRoot, all, SettingsManager::instance().projectJdk());
        if (n.runner.isValid()) {
            const QString t = toolOf(n.runner);
            if (!t.isEmpty())
                return t;
        }
    }
    const JdkScanner::Jdk def = JdkScanner::defaultJdk(all);
    if (def.isValid() && !toolOf(def).isEmpty())
        return toolOf(def);
    for (const JdkScanner::Jdk &j : all)
        if (!toolOf(j).isEmpty())
            return toolOf(j);
    return QString();
}

void create(QObject *context, const QString &keytoolPath, const NewKey &key, const std::function<void(const QString &)> &done)
{
    const QStringList args{QStringLiteral("-genkeypair"), QStringLiteral("-noprompt"),
                           QStringLiteral("-keystore"), key.path,
                           QStringLiteral("-storetype"), QStringLiteral("PKCS12"),
                           QStringLiteral("-alias"), key.alias,
                           QStringLiteral("-keyalg"), QStringLiteral("RSA"),
                           QStringLiteral("-keysize"), QStringLiteral("2048"),
                           QStringLiteral("-validity"), QString::number(qMax(1, key.years) * 365 + key.years / 4),
                           QStringLiteral("-dname"), key.subject.distinguishedName(),
                           QStringLiteral("-storepass:env"), kPassEnv,
                           QStringLiteral("-keypass:env"), kPassEnv};
    runKeytool(context, keytoolPath, args, key.password, [done, path = key.path](int code, const QString &out) {
        if (code == 0 && QFileInfo(path).isFile())
            done(QString());
        else
            done(keytoolError(out, code));
    });
}

void aliases(QObject *context, const QString &keytoolPath, const QString &path, const QString &password,
             const std::function<void(const QStringList &, const QString &)> &done)
{
    const QStringList args{QStringLiteral("-list"), QStringLiteral("-v"), QStringLiteral("-keystore"), path,
                           QStringLiteral("-storepass:env"), kPassEnv};
    runKeytool(context, keytoolPath, args, password, [done](int code, const QString &out) {
        if (code == 0)
            done(parseAliases(out), QString());
        else
            done({}, keytoolError(out, code));
    });
}

QStringList parseAliases(const QString &output)
{
    QStringList out;
    static const QRegularExpression re(QStringLiteral(R"(^Alias name:\s*(.+?)\s*$)"), QRegularExpression::MultilineOption);
    auto it = re.globalMatch(output);
    while (it.hasNext())
        out << it.next().captured(1);
    return out;
}

QString rememberedFile()
{
    return AppPaths::config(QStringLiteral("android-signing.json"));
}

namespace {
QJsonObject readRemembered()
{
    QFile f(rememberedFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

bool writeRemembered(const QJsonObject &all)
{
    const QString path = rememberedFile();
    if (all.isEmpty())
        return !QFileInfo::exists(path) || QFile::remove(path);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    f.setDirectWriteFallback(false);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(all).toJson(QJsonDocument::Indented));
    if (!f.commit())
        return false;
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QString keyOf(const QString &keystore)
{
    return QDir::cleanPath(QFileInfo(keystore).absoluteFilePath());
}
} // namespace

Remembered remembered(const QString &keystore, const QString &alias)
{
    const QJsonObject e = readRemembered().value(keyOf(keystore)).toObject();
    Remembered r;
    r.storePassword = e.value(QStringLiteral("store")).toString();
    r.keyPassword = e.value(QStringLiteral("keys")).toObject().value(alias).toString();
    return r;
}

bool remember(const QString &keystore, const QString &alias, const QString &storePassword, const QString &keyPassword)
{
    QJsonObject all = readRemembered();
    QJsonObject e = all.value(keyOf(keystore)).toObject();
    e.insert(QStringLiteral("store"), storePassword);
    QJsonObject keys = e.value(QStringLiteral("keys")).toObject();
    keys.insert(alias, keyPassword);
    e.insert(QStringLiteral("keys"), keys);
    all.insert(keyOf(keystore), e);
    return writeRemembered(all);
}

void forget(const QString &keystore)
{
    QJsonObject all = readRemembered();
    if (all.contains(keyOf(keystore))) {
        all.remove(keyOf(keystore));
        writeRemembered(all);
    }
}

} // namespace Keystore
