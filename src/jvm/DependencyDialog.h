#pragma once

#include "jvm/ArtifactSearch.h"
#include "jvm/DependencyEdit.h"
#include "jvm/GradleDeps.h"

#include <QDialog>
#include <QHash>
#include <QSet>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

// The dependency manager. Add: search libraries and Gradle plugins in Maven Central, Google's Maven repository,
// JitPack and the Gradle Plugin Portal, pick a version (published ones only; known vulnerabilities marked), and add it
// the way the build declares things (version catalog or coordinates), together with what it needs: plugins (KSP, Hilt,
// Kotlin serialization, Google services), companions (code generators under ksp) and the repository. Installed: the
// module's libraries and plugins with their resolved versions (BOM-managed ones too) and known vulnerabilities; Remove
// takes the catalog entry, version key and root plugin declaration that only it used. Updates: newer versions of
// everything the build declares with a version. For a Kotlin script it adds @file:DependsOn lines and checks those.
// The window writes the files.
class DependencyDialog : public QDialog
{
    Q_OBJECT
public:
    // `currentFile` picks the module preselected (the one containing it).
    DependencyDialog(const QString &root, const QString &currentFile, QWidget *parent = nullptr);
    // Script mode: the dependencies are the script's @file:DependsOn lines.
    void setScript(const QString &path, const QString &text);
    void showUpdates(); // opens on the Updates tab and starts the check
    void setStatus(const QString &text, bool error = false);
    // The window wrote (or refused) the files of the last changesRequested.
    void changesApplied(bool ok, const QString &message, const QString &details = QString());

signals:
    // Maven (pom.xml) target.
    void addRequested(const QString &buildFile, const QString &group, const QString &artifact, const QString &version, const QString &scope,
                      bool useCatalog);
    void dependsOnRequested(const QString &coordinate); // script mode
    void updatesRequested(const QList<QPair<DependencyEdit::Declared, QString>> &updates);
    // Gradle: the new texts of the files to write, what was done and what the user still has to do.
    // `headline`: one line for the status; `summary`: every edit, one per line.
    void changesRequested(const QList<QPair<QString, QString>> &writes, const QString &headline, const QStringList &summary,
                          const QStringList &notes);
    void openRequested(const QString &file, int line);

private:
    QWidget *buildAddTab();
    QWidget *buildInstalledTab();
    QWidget *buildUpdatesTab();
    QString moduleFile() const;
    bool gradleModule() const;
    void moduleChanged();
    void search();
    void selectResult();
    void fillVersions();
    void showVersionState();
    void fillExtras();
    void add();
    void addGradle();
    void refreshInstalled();
    void removeSelected();
    void checkUpdates();
    void nextVersionLookup();
    void lookupVulnerabilities(const QString &group, const QString &artifact);
    void showInstalledSecurity(QTreeWidgetItem *item);
    QString kotlinVersion() const;
    QString preferredVersion(const QString &pluginId, const QStringList &versions) const;

    QString m_root;
    QString m_script;   // script mode: its path
    QString m_scriptText;
    ArtifactSearch *m_search;
    QComboBox *m_module;
    QLabel *m_moduleNote;
    QTabWidget *m_tabs;
    QLabel *m_status;

    // Add
    QLineEdit *m_query;
    QTreeWidget *m_results;
    QLabel *m_detail;
    QComboBox *m_version;
    QCheckBox *m_preRelease;
    QLabel *m_security;
    QComboBox *m_scope;
    QCheckBox *m_catalog;
    QWidget *m_extrasBox;
    QVBoxLayout *m_extras;
    QPushButton *m_addBtn;
    QList<ArtifactSearch::Hit> m_hits;
    ArtifactSearch::Hit m_hit;     // the selected one (a classpath artifact already turned into its plugin)
    QStringList m_versions;        // of the selected one, newest first; empty when unknown
    bool m_versionsKnown = false;
    QString m_bomVersion, m_bomName; // the module's BOM manages the selected library
    DependencyRecipes::Recipe m_recipe;
    QHash<QString, QString> m_pluginNewest; // plugin id → version to use
    int m_searchToken = 0, m_selectToken = 0;

    // Installed
    QTreeWidget *m_installed;
    QPushButton *m_removeBtn, *m_openBtn;
    QLabel *m_installedState;
    QList<GradleDeps::Entry> m_entries;
    QHash<QString, QHash<QString, QString>> m_boms; // "g:a:v" of a BOM → its managed versions
    int m_installedToken = 0;

    // Vulnerabilities by "g:a" (shared by the tabs); requests in flight.
    QHash<QString, QList<ArtifactSearch::Vulnerability>> m_vulns;
    QHash<QString, QString> m_vulnErrors;
    QSet<QString> m_vulnPending;

    // Updates
    QTreeWidget *m_updates;
    QPushButton *m_checkBtn, *m_applyBtn;
    QLabel *m_updatesState;
    QList<DependencyEdit::Declared> m_declared;
    int m_lookupNext = 0, m_lookupBusy = 0, m_found = 0, m_lookupFailed = 0;
};
