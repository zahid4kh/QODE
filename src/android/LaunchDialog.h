#pragma once

#include "android/AndroidProject.h"
#include "android/AppLaunch.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTableWidget;

// Device menu > Launch Activity or Deep Link…: start one of the app's activities (explicitly, by class) or open a deep
// link in it, with extras, on the device in use. The form shows the am start line it sends; MainWindow runs it
// (MainWindowAndroidLaunch.cpp) and answers with setResult. Stays open for the next launch.
class LaunchDialog : public QDialog
{
    Q_OBJECT
public:
    struct Targets {
        QString appId, ns;
        QList<AndroidProject::Activity> activities;
        QStringList links; // example URIs from the intent filters, the navigation's deep links, recent ones
    };
    LaunchDialog(const Targets &targets, const AppLaunch::Request &last, QWidget *parent = nullptr);

    void setTargets(const Targets &targets); // the build changed (manifest, variant)
    void setDevice(const QString &label);   // "" = none online: Launch is off
    void setBusy(bool busy);
    void setResult(const AppLaunch::Outcome &outcome);
    AppLaunch::Request request() const;

signals:
    void launchRequested(const AppLaunch::Request &request);

private:
    void fillActivities();
    void addExtraRow(const AppLaunch::Extra &extra);
    void refresh();
    void edited(); // the form changed: the last result no longer applies

    Targets m_targets;
    QString m_device;
    bool m_busy = false;
    QLabel *m_where;
    QRadioButton *m_byActivity, *m_byLink;
    QComboBox *m_activity, *m_link;
    QLabel *m_activityNote;
    QCheckBox *m_onlyApp, *m_stopFirst;
    QTableWidget *m_extras;
    QLineEdit *m_command;
    QLabel *m_result;
    QPushButton *m_launch;
};
