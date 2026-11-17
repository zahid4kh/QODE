#pragma once

#include <QStringList>
#include <QWidget>

#include <functional>

class AndroidDevices;
class QMenu;
class QToolButton;

// Toolbar strip for an Android app project, in place of the generic Run / Debug buttons: the application module (only
// when the build has several), the build variant and the device pickers, then Run (install and start, F5), Debug,
// Stop (force-stop the app), Restart (start it again without building) and the build outputs (APK / AAB files of the
// variant). It only shows choices and asks: MainWindow (MainWindowAndroid.cpp) runs everything.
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

private:
    void refresh();
    void fillDeviceMenu();
    void fillOutputsMenu();

    AndroidDevices *m_devices;
    QString m_serial, m_module, m_variant;
    QStringList m_modules, m_variants;
    std::function<QStringList()> m_outputs;
    QToolButton *m_moduleBtn, *m_variantBtn, *m_deviceBtn, *m_run, *m_debug, *m_stop, *m_restart, *m_outputsBtn;
    QMenu *m_moduleMenu, *m_variantMenu, *m_deviceMenu, *m_outputsMenu;
};
