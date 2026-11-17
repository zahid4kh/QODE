#pragma once

#include <QStringList>
#include <QWidget>

#include <functional>

class AndroidDevices;
class QLabel;
class QMenu;
class QToolButton;

// Toolbar strip for an Android app project, in place of the generic Run / Debug buttons: the application module (only
// when the build has several), the build variant and the device pickers, then Run (build, install and start, F5),
// Debug, the live reload switch, Stop and Restart (only while the app runs, or for Stop a Run / live reload build),
// what the Run is doing ("Building…", "Live"), the Logcat panel and the build outputs (APK / AAB files of the variant).
// It only shows choices and asks: MainWindow (MainWindowAndroid.cpp) runs everything.
class AndroidBar : public QWidget
{
    Q_OBJECT
public:
    explicit AndroidBar(AndroidDevices *devices, QWidget *parent = nullptr);

    void setTargets(const QStringList &modules, const QString &module, const QStringList &variants, const QString &variant);
    void setDevice(const QString &serial); // the chosen one ("" = none chosen)
    QString device() const { return m_serial; }
    void showDeviceMenu();
    // The files the outputs menu lists (newest first), asked each time it opens.
    void setOutputs(const std::function<QStringList()> &list) { m_outputs = list; }
    void setDebugging(bool on); // Debug shows as checked while a session for the app runs
    void setAppRunning(bool on);  // the app has a process on the device: Stop and Restart show
    void setRunActive(bool on);   // a Run / live reload build is going: Stop shows
    void setLive(bool on);        // the live reload switch
    bool isLive() const;
    void setRunState(const QString &text, const QString &tip = QString()); // "Building…", "Live"; "" hides it

signals:
    void runRequested();
    void debugRequested();
    void stopRequested();
    void restartRequested();
    void moduleChosen(const QString &path);
    void variantChosen(const QString &variant);
    void deviceChosen(const QString &serial);
    void revealRequested(const QString &path);
    void sdkRequested();
    void liveToggled(bool on);
    void logcatRequested();

private:
    void refresh();
    void fillDeviceMenu();
    void fillOutputsMenu();

    AndroidDevices *m_devices;
    QString m_serial, m_module, m_variant;
    QStringList m_modules, m_variants;
    std::function<QStringList()> m_outputs;
    bool m_appRunning = false, m_runActive = false;
    QToolButton *m_moduleBtn, *m_variantBtn, *m_deviceBtn, *m_run, *m_debug, *m_live, *m_stop, *m_restart, *m_logcat, *m_outputsBtn;
    QLabel *m_state;
    QMenu *m_moduleMenu, *m_variantMenu, *m_deviceMenu, *m_outputsMenu;
};
