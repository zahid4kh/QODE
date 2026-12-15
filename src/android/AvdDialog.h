#pragma once

#include <QDialog>
#include <QStringList>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;

// Project > Android > Emulators… and the device menu's New Emulator… (see dev-docs/android.md): the SDK's Android
// Virtual Devices with Start, Wipe Data and Delete, and the form that creates one with avdmanager.
struct AvdTools {
    QString sdk, avdmanager, emulator, javaHome;
    std::function<bool(const QString &avd)> running; // the AVD's emulator runs (or is starting)
};

class AvdDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AvdDialog(const AvdTools &tools, QWidget *parent = nullptr);
    void refresh(); // the AVD list again (from the AVD folder)
    void showNew(); // opens the New Emulator form

signals:
    void startRequested(const QString &avd, bool wipeData);
    void changed();                         // an AVD was created or deleted
    void runCommand(const QString &shLine); // sdkmanager installing a system image, in the terminal
    void sdkRequested();

protected:
    void changeEvent(QEvent *event) override;

private:
    void updateButtons();
    void deleteSelected();
    QString selected() const;

    AvdTools m_tools;
    QTreeWidget *m_list;
    QLabel *m_status;
    QPushButton *m_start, *m_wipe, *m_delete, *m_new;
};

class NewAvdDialog : public QDialog
{
    Q_OBJECT
public:
    NewAvdDialog(const AvdTools &tools, const QStringList &taken, QWidget *parent = nullptr);

signals:
    void created(const QString &avd, bool start);
    void runCommand(const QString &shLine);
    void sdkRequested();

protected:
    void changeEvent(QEvent *event) override;

private:
    void fillImages();
    void suggestName();
    void validate();
    void create();
    void installImage();

    AvdTools m_tools;
    QStringList m_taken;
    QComboBox *m_device, *m_image;
    QLineEdit *m_name;
    QSpinBox *m_ram, *m_storage;
    QCheckBox *m_startAfter;
    QLabel *m_status;
    QPushButton *m_create, *m_install;
    QString m_imageToInstall;
    bool m_nameEdited = false, m_busy = false, m_devicesListed = false;
};
