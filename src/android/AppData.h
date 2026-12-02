#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>

// The app's private data on a device (Qt Core), read and written through `run-as <appId>`, which runs a command as the
// app: works for debuggable builds (debug variants), on any device, without root. The App Data window
// (AppDataDialog) shows it: SharedPreferences, Preferences DataStore files, SQLite / Room databases (SqliteReader)
// and other files.
//
//  - list: `run-as <app> find . -type f -exec stat -c '%s %Y %n' {} +` in the app's data folder.
//  - read: `adb exec-out run-as <app> cat <file>` (binary-safe).
//  - write: the bytes pushed to /data/local/tmp, copied into place by the app's user (`run-as <app> sh -c 'cat … >
//    <file>'`, which keeps the file's owner and SELinux label), the temporary file removed; as Android Studio's Device
//    Explorer uploads.
// An app keeps its preferences in memory and writes them back on its next change, so a value written under a running
// app would be lost: writing stops the app first and starts it again afterwards when it was running.
namespace AppData {

struct File {
    QString path;      // relative to the data folder: "shared_prefs/settings.xml"
    qint64 size = 0;
    qint64 modified = 0; // seconds since the epoch
};

enum class Kind { SharedPreferences, PreferencesDataStore, ProtoDataStore, Database, DatabaseSidecar, Text, Image, Binary };
Kind kindOf(const QString &path, const QByteArray &head = QByteArray());

// `find … stat` output → files (sorted by path); `error` set (and nothing listed) for run-as's refusals.
QList<File> parseListing(const QString &output, const QString &appId, QString *error);
// run-as's message ("run-as: package not debuggable: com.app") → what to do about it.
QString explain(const QString &runAsMessage, const QString &appId);

// A preference of a SharedPreferences file or a Preferences DataStore.
struct Pref {
    QString key;
    QString type;   // string, int, long, float, boolean, set (string set), double, bytes, null
    QVariant value; // set: QStringList; bytes: QByteArray
};
QStringList prefTypes(bool dataStore);

QList<Pref> parseSharedPreferences(const QByteArray &xml, QString *error);
QByteArray writeSharedPreferences(const QList<Pref> &prefs); // as Android writes them (XmlUtils)

// androidx.datastore.preferences PreferenceMap: map<string, Value> with Value a oneof (boolean 1, float 2, integer 3,
// long 4, string 5, string_set 6, double 7, bytes 8).
QList<Pref> parseDataStore(const QByteArray &pb, QString *error);
QByteArray writeDataStore(const QList<Pref> &prefs);
// Any protobuf message as indented "field: value" lines (Proto DataStore files, whose schema QODE does not know).
QString protobufText(const QByteArray &pb);

// A value as shown and edited: a set as a JSON array (["a", "b"]), bytes as hex.
QString valueText(const Pref &p);
// Parses `text` for `type` into `p`; false with `error` when it does not fit ("12x" for an int).
bool setValue(Pref &p, const QString &type, const QString &text, QString *error);

// Runs on the device through adb (the process belongs to `owner`). Callbacks get "" as error on success.
void list(QObject *owner, const QString &adb, const QString &serial, const QString &appId,
          const std::function<void(const QList<File> &, const QString &error)> &done);
void read(QObject *owner, const QString &adb, const QString &serial, const QString &appId, const QString &path,
          const std::function<void(const QByteArray &, const QString &error)> &done);
// Stops the app when it runs, writes, then starts it again when it ran; `restarted` says whether it did.
void write(QObject *owner, const QString &adb, const QString &serial, const QString &appId, const QString &path, const QByteArray &data,
           const std::function<void(const QString &error, bool restarted)> &done);
void remove(QObject *owner, const QString &adb, const QString &serial, const QString &appId, const QString &path,
            const std::function<void(const QString &error)> &done);

// 'text' quoted for the device's sh.
QString shQuote(const QString &text);

} // namespace AppData
