#pragma once

#include <QStringList>
#include <QWidget>

#include <functional>

class AndroidDevices;
class AndroidEmulators;
class QLabel;
class QMenu;
class QToolButton;

// Toolbar strip for an Android app project, in place of the generic Run / Debug buttons: the application module (only
// when the build has several), the build variant and the device pickers, then Run (build, install and start, F5),
// Debug, the live reload switch, Stop and Restart (only while the app runs, or for Stop a Run / live reload build),
// what the Run is doing ("Building…", "Live"), the Logcat panel and the build outputs (APK / AAB files of the variant).
// The device menu also starts the SDK's emulators and has the actions for the device in use (install an APK, uninstall
// the app, clear its data, screenshot, shell, reboot, stop an emulator).
// It only shows choices and asks: MainWindow (MainWindowAndroid*.cpp) runs everything.
class AndroidBar : public QWidget
{
    Q_OBJECT
public:
    enum class DeviceAction { Launch, InstallApk, Uninstall, ClearData, AppData, Screenshot, Shell, Reboot, StopEmulator, Disconnect, RecordScreen };

    AndroidBar(AndroidDevices *devices, AndroidEmulators *emulators, QWidget *parent = nullptr);

    void setTargets(const QStringList &modules, const QString &module, const QStringList &variants, const QString &variant);
    void setDevice(const QString &serial); // the chosen one ("" = none chosen)
    void chooseDevice(const QString &serial) { emit deviceChosen(serial); } // as if picked in the menu
    // A screen recording of `serial` runs ("" = none): the bar shows a stop button with `elapsed`; `saving` while the
    // file is pulled.
    void setRecording(const QString &serial, const QString &elapsed, bool saving);
    void setSdkFound(bool found);          // false: the device button says "No SDK" and its menu offers to set one up
    QString device() const { return m_serial; }
    void showDeviceMenu();
    // The files the outputs menu lists (newest first), asked each time it opens.
    void setOutputs(const std::function<QStringList()> &list) { m_outputs = list; }
    void setDebugging(bool on); // Debug shows as checked while a session for the app runs
    void setAppRunning(bool on);  // the app has a process on the device: Stop and Restart show
    bool appRunning() const { return m_appRunning; }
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
    void sizeReportRequested(const QString &path); // an output's Size Report
    void sdkRequested();
    void liveToggled(bool on);
    void deviceActionRequested(AndroidBar::DeviceAction action, const QString &serial);
    void emulatorRequested(const QString &avd);
    void logcatRequested();
    void lintRequested();
    void wirelessRequested(); // Pair Devices Using Wi-Fi…
    void emulatorsRequested(bool create); // Manage Emulators… / New Emulator…
    void recordStopRequested();

private:
    void refresh();
    void fillDeviceMenu();
    void fillOutputsMenu();

    QString currentSerial() const; // the chosen device, else the only one online
    void fillDeviceActions(const QString &serial);
    void fillEmulatorMenu();

    AndroidDevices *m_devices;
    AndroidEmulators *m_emulators;
    QString m_serial, m_module, m_variant;
    QString m_recordingSerial;
    QStringList m_modules, m_variants;
    std::function<QStringList()> m_outputs;
    bool m_appRunning = false, m_runActive = false;
    bool m_sdkFound = true;
    QToolButton *m_moduleBtn, *m_variantBtn, *m_deviceBtn, *m_run, *m_debug, *m_live, *m_stop, *m_restart, *m_logcat, *m_lint, *m_outputsBtn, *m_record;
    QLabel *m_state;
    QMenu *m_moduleMenu, *m_variantMenu, *m_deviceMenu, *m_outputsMenu, *m_emulatorMenu;
};
