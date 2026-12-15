// The deep-link launcher (device menu > Launch Activity or Deep Link…, android/LaunchDialog) and the chat's
// android_launch: one of the app's activities or a deep link started with am start on the device in use.
// See dev-docs/android.md.

#include "MainWindow.h"
#include "android/AndroidBar.h"
#include "android/AndroidDevices.h"
#include "android/AndroidProject.h"
#include "android/AppLaunch.h"
#include "android/LaunchDialog.h"
#include "android/LogcatPanel.h"
#include "project/ProjectManager.h"
#include "settings/SettingsManager.h"

#include <QJsonArray>
#include <QStatusBar>

namespace {
constexpr int kRecentLinks = 10;
} // namespace

LaunchDialog::Targets MainWindow::androidLaunchTargets() const
{
    LaunchDialog::Targets t;
    t.appId = m_androidAppId;
    if (!m_projects->hasProject())
        return t;
    const AndroidProject p = AndroidProject::detect(m_projects->root());
    const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
    if (!m)
        return t;
    t.ns = m->effectiveNamespace();
    t.activities = m->manifest.activities;
    // Recent links first, then the intent filters' examples, then the navigation's patterns.
    for (const QJsonValue &v : SettingsManager::instance().androidLaunch().value("links").toArray())
        if (!t.links.contains(v.toString()))
            t.links << v.toString();
    for (const AndroidProject::Activity &a : m->manifest.activities)
        for (const QString &uri : AppLaunch::exampleUris(a, t.appId))
            if (!t.links.contains(uri))
                t.links << uri;
    for (const QString &uri : AppLaunch::navDeepLinks(*m, t.appId))
        if (!t.links.contains(uri))
            t.links << uri;
    return t;
}

void MainWindow::showAndroidLaunch()
{
    auto deviceLabel = [this] {
        const QString serial = androidDeviceSerial();
        const AndroidDevices::Device *d = serial.isEmpty() ? nullptr : m_androidDevices->find(serial);
        return d ? d->label() : QString();
    };
    if (auto *open = qobject_cast<LaunchDialog *>(m_androidLaunchDialog.data())) {
        open->setTargets(androidLaunchTargets());
        open->setDevice(deviceLabel());
        open->show();
        open->raise();
        open->activateWindow();
        return;
    }
    const QJsonObject state = SettingsManager::instance().androidLaunch();
    auto *dlg = new LaunchDialog(androidLaunchTargets(), AppLaunch::Request::fromJson(state.value("last").toObject()), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    m_androidLaunchDialog = dlg;
    dlg->setDevice(deviceLabel());
    auto refreshDevice = [dlg, deviceLabel] { dlg->setDevice(deviceLabel()); };
    connect(m_androidDevices, &AndroidDevices::changed, dlg, refreshDevice);
    connect(m_androidBar, &AndroidBar::deviceChosen, dlg, refreshDevice);
    connect(dlg, &LaunchDialog::launchRequested, this, [this, dlg](const AppLaunch::Request &r) {
        // Remembered for the next time (the project's QODE settings, nothing in the project).
        QJsonObject state = SettingsManager::instance().androidLaunch();
        state.insert("last", r.toJson());
        if (!r.uri.isEmpty()) {
            QJsonArray links{r.uri};
            for (const QJsonValue &v : state.value("links").toArray())
                if (v.toString() != r.uri && links.size() < kRecentLinks)
                    links.append(v);
            state.insert("links", links);
        }
        SettingsManager::instance().setAndroidLaunch(state);
        dlg->setBusy(true);
        QPointer<LaunchDialog> guard(dlg);
        launchAndroid(r, [guard](const AppLaunch::Outcome &o) {
            if (guard)
                guard->setResult(o);
        });
    });
    dlg->show();
}

void MainWindow::launchAndroid(const AppLaunch::Request &request, const std::function<void(const AppLaunch::Outcome &)> &done)
{
    const QString serial = androidDeviceSerial();
    if (serial.isEmpty() || !m_androidDevices) {
        done(AppLaunch::Outcome{false, tr("No device is online"), {}, -1});
        return;
    }
    AppLaunch::Request r = request;
    if (r.appId.isEmpty())
        r.appId = m_androidAppId;
    const QString why = AppLaunch::validate(r);
    if (!why.isEmpty()) {
        done(AppLaunch::Outcome{false, why, {}, -1});
        return;
    }
    // One word after "shell": adb hands it to the device's sh, which reads the quoting shellCommand wrote.
    AndroidDevices::run(
        this, m_androidDevices->adb(), {QStringLiteral("-s"), serial, QStringLiteral("shell"), AppLaunch::shellCommand(r)},
        [this, done](int code, const QString &out) {
            const AppLaunch::Outcome o = AppLaunch::parse(code, out);
            statusBar()->showMessage(o.message, o.ok ? 6000 : 15000);
            pollAndroidApp(); // the bar's Stop / Restart, the log's pid
            done(o);
        },
        60000);
}

QJsonObject MainWindow::ideAndroidLaunch(const QJsonObject &args)
{
    if (args.value("state").toBool()) {
        if (m_androidLaunchRun.running)
            return QJsonObject{{"running", true}};
        QJsonObject o = m_androidLaunchRun.result;
        o.insert("running", false);
        // A crash in the app's log since the launch (the tool asks again for a few seconds after a good start).
        const LogcatView *view = m_logcatPanel ? m_logcatPanel->logcat() : nullptr;
        const bool crashed = view && m_androidLaunchRun.logSeq >= 0 && view->crashedAfter(m_androidLaunchRun.logSeq);
        o.insert("crashed", crashed);
        if (crashed && args.value("log").toBool()) {
            const QStringList trace = view->recent(QStringLiteral("is:crash"), 1, m_androidLaunchRun.logSeq, nullptr);
            if (!trace.isEmpty())
                o.insert("crash", trace.first());
            o.insert("summary", QStringLiteral("started, then crashed"));
        }
        return o;
    }
    if (m_androidLaunchRun.running)
        return QJsonObject{{"error", QStringLiteral("a launch is still going")}};
    AppLaunch::Request r;
    r.appId = m_androidAppId;
    r.activity = args.value("activity").toString().trimmed();
    r.uri = args.value("uri").toString().trimmed();
    r.action = args.value("intent_action").toString().trimmed();
    r.onlyApp = args.value("only_app").toBool(true);
    r.stopFirst = args.value("stop_first").toBool();
    if (!r.activity.isEmpty() && !r.uri.isEmpty())
        return QJsonObject{{"error", QStringLiteral("give activity or uri, not both")}};
    if (!r.activity.isEmpty()) {
        // ".DetailActivity" / "DetailActivity" / a full name: matched against the manifest's activities.
        const AndroidProject p = AndroidProject::detect(m_projects->root());
        const AndroidProject::Module *m = p.appModule(SettingsManager::instance().androidModule());
        QString found;
        if (m) {
            const QString ns = m->effectiveNamespace();
            for (const AndroidProject::Activity &a : m->manifest.activities) {
                const QString shortName = AppLaunch::shortName(a.name, ns);
                if (a.name == r.activity || shortName == r.activity || shortName == QLatin1Char('.') + r.activity
                    || a.name.section(QLatin1Char('.'), -1) == r.activity) {
                    found = a.name;
                    if (!a.isExported())
                        return QJsonObject{{"error", QStringLiteral("%1 is not exported: Android lets only the app itself start it").arg(a.name)}};
                    break;
                }
            }
        }
        if (found.isEmpty())
            return QJsonObject{{"error", QStringLiteral("no activity %1 in the manifest (android_status lists them)").arg(r.activity)}};
        r.activity = found;
    }
    for (const QJsonValue &v : args.value("extras").toArray()) {
        AppLaunch::Extra e;
        if (!AppLaunch::parseExtra(v.toString(), &e))
            return QJsonObject{{"error", QStringLiteral("an extra is name=value: %1").arg(v.toString())}};
        r.extras << e;
    }
    const QString why = AppLaunch::validate(r);
    if (!why.isEmpty())
        return QJsonObject{{"error", why}};
    if (androidDeviceSerial().isEmpty())
        return QJsonObject{{"error", QStringLiteral("no device in use (android_status lists them)")}};
    m_androidLaunchRun.running = true;
    m_androidLaunchRun.result = {};
    m_androidLaunchRun.logSeq = logcatPanel() && logcatPanel()->logcat() ? logcatPanel()->logcat()->lastSeq() : -1;
    const QString command = AppLaunch::shellCommand(r);
    launchAndroid(r, [this, command](const AppLaunch::Outcome &o) {
        m_androidLaunchRun.running = false;
        QJsonObject res{{"command", QStringLiteral("am ") + command.section(QLatin1Char(' '), 1)}, {"summary", o.message}};
        if (!o.ok)
            res.insert("error", o.message);
        if (!o.activity.isEmpty())
            res.insert("activity", o.activity);
        if (o.totalMs >= 0)
            res.insert("total_ms", o.totalMs);
        m_androidLaunchRun.result = res;
    });
    return QJsonObject{{"started", true}};
}
