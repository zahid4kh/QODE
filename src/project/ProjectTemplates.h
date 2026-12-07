#pragma once

#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>

// Starter projects for File > New Project. A template is a file tree embedded in the binary (resources/templates/<id>/files)
// plus a manifest (template.json) naming the options the dialog asks for. Shared trees ("mixins", e.g. the Gradle wrapper)
// live in resources/templates/_shared and dependency versions in _shared/versions.json.
//
// Text files are rendered with {{key}} placeholders; a line holding only {{#if key}} / {{#if !key}} ... {{/if}} includes the
// lines between it and its end marker only when the value is set (non-empty, not "false"). File and folder names may hold
// __key__ (e.g. __packagePath__) and a leading "dot_" becomes ".". Needs Qt Gui for the icon conversion, nothing else.
class ProjectTemplates
{
public:
    struct Option {
        QString key;
        QString label;
        QString type;  // text | package | version | port | choice | bool | image
        QString def;   // may hold placeholders ({{nameId}}, {{gitIdentity}} ...)
        QString hint;
        QStringList choices;
        QStringList choiceLabels; // shown in place of the value at the same index ("choices": [{"value", "label"}]), "" = the value
        QString placeholder;      // grey text of an empty text / image field ("placeholder"), "" = the dialog's own
        QString fallback;         // image: picture used when the field is empty (a resource such as ":/icons/qode-512.png"),
                                  // "" = a placeholder lettered with the app name
        bool required = false;
    };

    struct ImageOutput {
        QString path;   // relative to the project; may hold placeholders and {ext} (the source's extension)
        QString format; // png | ico | copy
        int size = 0;   // png: edge in pixels
        QList<int> sizes; // ico: one frame per edge
        QString when;   // written only when this condition holds ("icon": an image was chosen), "" = always
        QString shape;  // png: "circle" masks the square to a circle, "" = square
        double inset = 0; // png: empty margin on each side as a fraction of the edge (Android adaptive icons: 1/6)
    };

    struct Template {
        QString id;
        QString category;
        QString name;
        QString description;
        QString icon; // a file in resources/new-icons shown in the template list, empty = none
        QString attribution; // copyright / trademark notice behind the info button beside the title, empty = no button
        int order = 0;
        QStringList mixins;
        // Tools the project needs, checked by the dialog (a warning, never a block): "jdk17" = a Java runtime of at least that
        // major version, "tool:<exe>" = an executable on PATH (<exe> may hold {{placeholders}}), "qt6" = Qt 6 development files.
        // A "?key=value" suffix applies the entry only while that option has that value.
        QStringList needs;
        QStringList executable; // files that get the executable bit
        QStringList openFiles;  // opened after creation (relative, may hold placeholders); those not created are skipped
        // Stored as the project's run command: the first whose condition ("" = always, "key", "!key", "key=value", several
        // separated by commas) holds for the chosen options. None = leave it to the detectors.
        QList<QPair<QString, QString>> runCommands;
        // A bool option that asks for a Python virtual environment in .venv: the caller creates it after instantiate
        // (Result::createVenv), since that runs a program and may take seconds.
        QString venvOption;
        // Typed into the terminal in the new project once it is open (the first whose condition holds, like runCommands):
        // a dependency install such as "npm install". None = nothing runs.
        QList<QPair<QString, QString>> setupCommands;
        // Written to the new project's settings under "webServer" (values may hold placeholders): the dev server's package
        // manager before a lockfile exists.
        QMap<QString, QString> webServer;
        // Language servers the project wants ("languageServers": servers, title, text, details): after creation QODE
        // offers to set up those that are not installed.
        QStringList languageServers;
        QString languageServersTitle, languageServersText, languageServersDetails;
        QMap<QString, QString> when; // file or folder (relative, rendered) -> option key, "!key" = only when unset
        QList<Option> options;
        // Options of another OS ("os": "!win" in the manifest, e.g. mold on Windows): not shown, but their files may still
        // test them, so they get a fixed value ("false" for a bool, else the default).
        QMap<QString, QString> hiddenValues;
        QMap<QString, QList<ImageOutput>> imageOutputs; // by the key of an image option
    };

    using Values = QMap<QString, QString>;

    struct Result {
        bool ok = false;
        QString error;
        QStringList openFiles; // absolute paths
        QString runCommand;
        bool createVenv = false; // the caller makes <project>/.venv (and falls back to runCommand(t, venv off) if it fails)
        QString setupCommand;    // for the terminal, in the project folder; "" = none
        QMap<QString, QString> webServer; // rendered Template::webServer
    };

    static const QList<Template> &all();
    static const Template *find(const QString &id);

    // The value an option starts with for the project `name`, given what the other options hold now.
    static QString defaultValue(const Template &t, const Option &o, const Values &current);
    // The text of `text` with every {{key}} replaced from the template's built-in values and `values`.
    static QString expand(const Template &t, const QString &text, const Values &values);

    // The run command for these option values (see Template::runCommands); empty when there is none.
    static QString runCommand(const Template &t, const Values &values);

    // An empty string when `values` (the project "name" plus one entry per option) can create a project, else why not.
    static QString validate(const Template &t, const Values &values);

    // Writes the project into `destDir` (absent or an empty folder). A failure leaves nothing behind.
    static Result instantiate(const Template &t, const Values &values, const QString &destDir);

    // Lower-case letters and digits of `text` ("My App 2" -> "myapp2"); never empty, never starts with a digit.
    static QString identifier(const QString &text);
    // "Name <email>" from the global git configuration, or an empty string.
    static QString gitIdentity();
};
