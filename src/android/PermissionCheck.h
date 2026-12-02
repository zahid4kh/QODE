#pragma once

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

// The permission helper (Qt Core): calls in Kotlin / Java that need a permission the manifest does not declare, and the
// edits that fix it. Lint's MissingPermission only reports these; QODE offers (Alt+Enter) to add the
// `<uses-permission>` lines and, for a permission the user must grant at run time, the code that asks for it:
// - in a @Composable: a remembered "has…Permission" state and a rememberLauncherForActivityResult launcher, launched once;
// - in an Activity / Fragment: a registerForActivityResult launcher property and a check before the statement.
// Detection is by known API names (a table, not type analysis): openCamera, AudioRecord, requestLocationUpdates,
// OkHttpClient … Comments and string contents are skipped.
namespace PermissionCheck {

struct Use {
    int start = 0, length = 0; // the matched API in the text
    QString api;               // as written ("openCamera")
    QString name;              // what it is for, in variable names ("camera", "location")
    QStringList permissions;   // short names: "CAMERA", "ACCESS_FINE_LOCATION"
    bool runtime = false;      // dangerous: granted by the user at run time
    int minApi = 0;            // asked at run time from this API level on (POST_NOTIFICATIONS: 33)
};

struct Insert {
    int position = 0;
    QString text;
};

// The text with comments and string contents blanked (same offsets, line breaks and quotes kept).
QString masked(const QString &text, bool kotlin);
// Every use of a known API in the text (`kotlin` false: Java).
QList<Use> find(const QString &text, bool kotlin);
// The permissions a manifest declares (short names; uses-permission and uses-permission-sdk-23, also tools:node="remove").
QSet<QString> declared(const QString &manifestText);
// The uses-permission lines for `permissions` (short names) the manifest lacks: one insert before <application>
// (else before </manifest>), indented as the manifest is. Empty when nothing is missing or there is no <manifest>.
QList<Insert> manifestInserts(const QString &manifestText, const QStringList &permissions);

enum class Context { None, Composable, Activity, Fragment };
// Where the code at `offset` is: inside a @Composable function, an Activity's or a Fragment's member (Kotlin / Java).
Context contextAt(const QString &text, int offset, bool kotlin);
// The run-time request for `use` at its place (`contextAt` not None), with the imports it needs; sorted by position.
QList<Insert> runtimeInserts(const QString &text, const Use &use, bool kotlin);
// `import` lines for `imports` (qualified names) the text does not have yet, after the last import (else the package).
QList<Insert> importInserts(const QString &text, const QStringList &imports, bool kotlin);

} // namespace PermissionCheck
