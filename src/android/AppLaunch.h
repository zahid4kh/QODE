#pragma once

#include "android/AndroidProject.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// Starting one of the app's activities, or a deep link, on a device with `am start` (the deep-link launcher, the chat's
// android_launch). Pure: no processes, no widgets.
namespace AppLaunch {

struct Extra {
    QString key;
    QString type; // string, int, long, float, boolean
    QString value;
};

struct Request {
    QString activity; // fully qualified class (or an <activity-alias>); empty for a URI
    QString uri;      // a deep link (myapp://item/42, https://example.com/x)
    QString action;   // the intent's action; empty: VIEW for a URI, none for an activity
    QString appId;    // the installed package: the component's package, and the one a URI is limited to
    bool onlyApp = true;     // a URI goes to this app only (am start … <package>), not to whichever app Android picks
    bool stopFirst = false;  // -S: force-stop the app first (a cold start)
    QList<Extra> extras;

    QJsonObject toJson() const;
    static Request fromJson(const QJsonObject &o);
};

struct Outcome {
    bool ok = false;
    QString message;   // "Started com.x/.MainActivity in 412 ms", or am's error
    QString activity;  // the activity that came up (am start -W's Activity:)
    int totalMs = -1;  // TotalTime
};

const QStringList &extraTypes(); // the types an Extra can have, in the order the form lists them
// "name=value" (the chat's form) as an extra: true / false a boolean, a whole number an int (a long past int's range), a
// decimal a float, anything else (or a value in double quotes) a string. False without a name.
bool parseExtra(const QString &text, Extra *out);
// "" when the request can be sent, else why not (no target, a {placeholder} left in the URI, a bad number …).
QString validate(const Request &r);
// The command line am runs on the device, quoted for its shell: "am start -W -a android.intent.action.VIEW -d '…' pkg".
QString shellCommand(const Request &r);
// The output of `am start -W`: Status: ok / Error: … / Permission Denial / Warning: … brought to the front.
Outcome parse(int exitCode, const QString &output);

// Example URIs that an activity's intent filters accept (VIEW filters with a scheme): scheme://host/path, a pathPrefix
// as is, a pathPattern with its wildcards dropped; ${applicationId} filled in. At most `max`.
QStringList exampleUris(const AndroidProject::Activity &a, const QString &appId, int max = 8);
// Deep-link patterns the module's navigation declares: <deepLink app:uri="…"> in res/navigation and Compose's
// navDeepLink { uriPattern = "…" } / navDeepLink<T>(basePath = "…") in its Kotlin sources ({id} placeholders kept).
QStringList navDeepLinks(const AndroidProject::Module &m, const QString &appId);

// The activity's name relative to the namespace (".ui.DetailActivity"), or as is outside it.
QString shortName(const QString &activity, const QString &ns);

} // namespace AppLaunch
