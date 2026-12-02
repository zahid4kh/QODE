#pragma once

#include <QString>
#include <QStringList>

#include <functional>

class QObject;

// Signing keys for Android release builds, through the JDK's keytool (Qt Core). Passwords never go on a command line:
// keytool reads them from an environment variable of its own process (`-storepass:env`), so `ps` and shell history
// never show them.
namespace Keystore {

// The certificate's subject. At least one field must be set.
struct Subject {
    QString name, unit, organization, city, state, country; // CN, OU, O, L, ST, C (country: two letters)
    bool isEmpty() const;
    // "CN=Jane Doe, O=Example\, Inc., C=DE": RFC 2253 escaping of , + " \ < > ; = and a leading # or space.
    QString distinguishedName() const;
};

struct NewKey {
    QString path;     // the keystore file to create (must not exist)
    QString password; // store and key password (PKCS12 keystores have one password for both)
    QString alias;
    int years = 25;   // Google Play asks for a key valid until at least 2033
    Subject subject;
};

// <jdk>/bin/keytool(.exe) of the JDK the project's Gradle runs on, else of any installed JDK; "" when none has one.
QString keytool(const QString &projectRoot);

// Runs keytool -genkeypair (RSA 2048, PKCS12). `done(error)` gets "" on success, else keytool's message. `context`
// owns the process: when it is destroyed first, `done` is not called.
void create(QObject *context, const QString &keytoolPath, const NewKey &key, const std::function<void(const QString &error)> &done);

// The key aliases of a keystore (keytool -list). `done(aliases, error)`: error "" on success (a wrong password gives
// keytool's "keystore password was incorrect").
void aliases(QObject *context, const QString &keytoolPath, const QString &path, const QString &password,
             const std::function<void(const QStringList &aliases, const QString &error)> &done);

// keytool -list -v's "Alias name: x" lines (the tool runs with English messages).
QStringList parseAliases(const QString &output);

// Passwords the user chose to remember ("Remember passwords" in the signed build dialog), per keystore file, in
// AppPaths::config("android-signing.json") (mode 0600, like the API keys). Nothing is stored unless asked.
struct Remembered {
    QString storePassword;
    QString keyPassword; // of `alias`
    bool isEmpty() const { return storePassword.isEmpty(); }
};
Remembered remembered(const QString &keystore, const QString &alias);
bool remember(const QString &keystore, const QString &alias, const QString &storePassword, const QString &keyPassword);
void forget(const QString &keystore);
QString rememberedFile();

} // namespace Keystore
