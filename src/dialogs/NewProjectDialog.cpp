#include "NewProjectDialog.h"

#include "android/AndroidSdk.h"
#include "dialogs/FileDialogs.h"
#include "filesystem/FileManager.h"
#include "lsp/LspServers.h"
#include "platform/Platform.h"
#include "project/CargoProject.h"
#include "project/PythonProject.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace {
const int kIdRole = Qt::UserRole;

QString mutedStyle()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    return QStringLiteral("color: %1;").arg(t.textMuted.name());
}
} // namespace

NewProjectDialog::NewProjectDialog(const QString &defaultLocation, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("New Project"));
    setMinimumSize(860, 600);
    resize(900, 660);
    applyStyle();

    m_list = new QListWidget(this);
    m_list->setFixedWidth(220);
    m_list->setObjectName(QStringLiteral("templateList"));
    m_list->setIconSize(QSize(16, 16));

    auto addHeader = [&](const QString &text) {
        auto *h = new QListWidgetItem(text.toUpper(), m_list);
        h->setFlags(Qt::NoItemFlags);
        QFont f = h->font();
        f.setBold(true);
        f.setPointSizeF(qMax(7.0, f.pointSizeF() - 1.5));
        f.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
        h->setFont(f);
    };
    const QColor iconColour = Theme::byName(SettingsManager::instance().theme()).textMuted;
    auto icon = [&](const QString &file) { return Icons::tinted(QStringLiteral(":/new-icons/") + file, iconColour); };
    auto *empty = new QListWidgetItem(icon(QStringLiteral("folder.svg")), tr("Empty Project"), m_list);
    empty->setData(kIdRole, QString());
    QString category;
    for (const ProjectTemplates::Template &t : ProjectTemplates::all()) {
        if (t.category != category) {
            category = t.category;
            addHeader(category);
        }
        auto *item = new QListWidgetItem(t.icon.isEmpty() ? QIcon() : icon(t.icon), t.name, m_list);
        item->setData(kIdRole, t.id);
        item->setToolTip(t.description);
    }

    m_title = new QLabel(this);
    m_title->setObjectName(QStringLiteral("dialogTitle"));
    QFont tf = m_title->font();
    tf.setBold(true);
    tf.setPointSizeF(tf.pointSizeF() + 3);
    m_title->setFont(tf);
    // Templates built on someone else's product carry their copyright / trademark notice here.
    m_info = new QToolButton(this);
    m_info->setAutoRaise(true);
    m_info->setIcon(icon(QStringLiteral("info.svg")));
    m_info->setIconSize(QSize(16, 16));
    m_info->setVisible(false);
    connect(m_info, &QToolButton::clicked, this, [this] { QMessageBox::information(this, m_title->text(), m_info->toolTip()); });
    m_description = new QLabel(this);
    m_description->setWordWrap(true);
    m_description->setStyleSheet(mutedStyle());

    m_name = new QLineEdit(this);
    m_name->setPlaceholderText(tr("MyProject"));
    // Shown with native separators (D:\ on Windows, as typed there); location() hands Qt's '/' form back.
    m_location = new QLineEdit(QDir::toNativeSeparators(defaultLocation.isEmpty() ? QDir::homePath() : defaultLocation), this);
    auto *browseBtn = new QPushButton(tr("Browse…"), this);
    browseBtn->setAutoDefault(false);
    auto *locRow = new QHBoxLayout;
    locRow->setContentsMargins(0, 0, 0, 0);
    locRow->addWidget(m_location, 1);
    locRow->addWidget(browseBtn);

    m_form = new QFormLayout;
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_form->addRow(tr("Project Name:"), m_name);
    m_form->addRow(tr("Location:"), locRow);
    m_staticRows = m_form->rowCount();

    m_found = new QLabel(this);
    m_found->setWordWrap(true);
    m_found->setStyleSheet(mutedStyle());
    m_found->setVisible(false);
    m_requirement = new QLabel(this);
    m_requirement->setWordWrap(true);
    m_requirement->setVisible(false);
    m_git = new QCheckBox(tr("Initialize a Git repository"), this);
    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    m_create->setDefault(true);

    auto *right = new QVBoxLayout;
    right->setSpacing(8);
    auto *titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);
    titleRow->addWidget(m_title);
    titleRow->addWidget(m_info);
    titleRow->addStretch(1);
    right->addLayout(titleRow);
    right->addWidget(m_description);
    right->addSpacing(8);
    // The options sit in a scroll area: long hints keep their height instead of being squeezed together.
    auto *formHost = new QWidget;
    formHost->setObjectName(QStringLiteral("formHost"));
    auto *formBox = new QVBoxLayout(formHost);
    formBox->setContentsMargins(0, 0, 8, 0);
    formBox->addLayout(m_form);
    formBox->addWidget(m_found);
    formBox->addWidget(m_requirement);
    formBox->addWidget(m_git);
    formBox->addStretch(1);
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("formScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(formHost);
    right->addWidget(scroll, 1);
    right->addWidget(m_hint);
    right->addWidget(buttons);

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(18, 18, 18, 16);
    root->setSpacing(18);
    root->addWidget(m_list);
    root->addLayout(right, 1);

    connect(browseBtn, &QPushButton::clicked, this, &NewProjectDialog::browse);
    connect(m_name, &QLineEdit::textChanged, this, [this] {
        refreshDefaults();
        validate();
    });
    connect(m_location, &QLineEdit::textChanged, this, &NewProjectDialog::validate);
    connect(m_list, &QListWidget::currentItemChanged, this, &NewProjectDialog::templateChosen);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_list->setCurrentRow(0);
    m_name->setFocus();
}

// A visible frame (the dialog sits on a window of the same colour) and a tinted template list; fields, drop-downs and
// buttons come from Theme::dialogStyleSheet.
void NewProjectDialog::applyStyle()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QColor frame = t.border;
    frame.setRed((t.border.red() + t.textMuted.red()) / 2);
    frame.setGreen((t.border.green() + t.textMuted.green()) / 2);
    frame.setBlue((t.border.blue() + t.textMuted.blue()) / 2);
    setStyleSheet(QStringLiteral(
                      "NewProjectDialog { background: %1; border: 2px solid %2; }"
                      "QLabel#dialogTitle { color: %3; }"
                      "QScrollArea#formScroll, QWidget#formHost { background: transparent; }"
                      "QListWidget#templateList { background: %4; border: 1px solid %5; border-radius: 8px; padding: 6px; outline: 0; }"
                      "QListWidget#templateList::item { padding: 6px 10px; border-radius: 6px; color: %3; }"
                      "QListWidget#templateList::item:hover { background: %6; }"
                      "QListWidget#templateList::item:selected { background: %7; color: %8; }"
                      "QListWidget#templateList::item:disabled { color: %9; background: transparent; padding-top: 12px; }")
                      .arg(t.window.name(), frame.name(), t.editorFg.name(), t.panel.name(), t.border.name(), t.selection.name(),
                           t.accent.name(), t.onAccent().name(), t.textMuted.name()));
}

QString NewProjectDialog::projectName() const { return m_name->text().trimmed(); }
QString NewProjectDialog::location() const { return QDir::fromNativeSeparators(m_location->text().trimmed()); }
bool NewProjectDialog::initGit() const { return m_git->isChecked(); }

ProjectTemplates::Values NewProjectDialog::values() const
{
    ProjectTemplates::Values v;
    v.insert(QStringLiteral("name"), projectName());
    const ProjectTemplates::Template *t = ProjectTemplates::find(m_templateId);
    if (!t)
        return v;
    for (const ProjectTemplates::Option &o : t->options) {
        QWidget *w = m_fields.value(o.key);
        if (!w)
            continue;
        if (auto *c = qobject_cast<QCheckBox *>(w))
            v.insert(o.key, c->isChecked() ? QStringLiteral("true") : QStringLiteral("false"));
        else if (auto *b = qobject_cast<QComboBox *>(w))
            v.insert(o.key, b->currentData().toString());
        else if (auto *e = qobject_cast<QLineEdit *>(w))
            v.insert(o.key, e->text().trimmed());
        else if (auto *e2 = w->findChild<QLineEdit *>()) // image: path field next to its buttons
            v.insert(o.key, e2->text().trimmed());
    }
    return v;
}

void NewProjectDialog::browse()
{
    const QString dir = FileDialogs::getExistingDirectory(this, tr("Project Location"), location());
    if (!dir.isEmpty())
        m_location->setText(QDir::toNativeSeparators(dir));
}

void NewProjectDialog::templateChosen()
{
    QListWidgetItem *item = m_list->currentItem();
    if (!item)
        return;
    m_templateId = item->data(kIdRole).toString();
    rebuildOptions();
    validate();
}

QWidget *NewProjectDialog::makeField(const ProjectTemplates::Option &o)
{
    QWidget *field = nullptr;
    if (o.type == QLatin1String("bool")) {
        auto *c = new QCheckBox(o.label, this);
        c->setChecked(o.def == QLatin1String("true"));
        connect(c, &QCheckBox::toggled, this, &NewProjectDialog::validate);
        field = c;
    } else if (o.type == QLatin1String("choice")) {
        auto *b = new QComboBox(this);
        for (int i = 0; i < o.choices.size(); ++i) // the value as item data, shown as its label when it has one
            b->addItem(o.choiceLabels.value(i).isEmpty() ? o.choices.at(i) : o.choiceLabels.at(i), o.choices.at(i));
        b->setCurrentIndex(qMax(0, b->findData(o.def)));
        connect(b, &QComboBox::currentTextChanged, this, &NewProjectDialog::validate);
        field = b;
    } else if (o.type == QLatin1String("image")) {
        auto *host = new QWidget(this);
        auto *row = new QHBoxLayout(host);
        row->setContentsMargins(0, 0, 0, 0);
        auto *preview = new QLabel(host);
        preview->setFixedSize(40, 40);
        preview->setAlignment(Qt::AlignCenter);
        auto *edit = new QLineEdit(host);
        edit->setPlaceholderText(o.placeholder.isEmpty() ? tr("Default icon (first letter of the app name)") : o.placeholder);
        auto *browse = new QPushButton(tr("Browse…"), host);
        browse->setAutoDefault(false);
        auto *clear = new QPushButton(tr("Clear"), host);
        clear->setAutoDefault(false);
        row->addWidget(preview);
        row->addWidget(edit, 1);
        row->addWidget(browse);
        row->addWidget(clear);
        m_previews.insert(o.key, preview);
        connect(browse, &QPushButton::clicked, this, [this, edit] { browseImage(edit); });
        connect(clear, &QPushButton::clicked, edit, &QLineEdit::clear);
        connect(edit, &QLineEdit::textChanged, this, [this, fallback = o.fallback](const QString &p) {
            updatePreview(p.trimmed().isEmpty() ? fallback : p.trimmed());
            validate();
        });
        if (!o.fallback.isEmpty())
            updatePreview(o.fallback);
        field = host;
    } else {
        auto *e = new QLineEdit(this);
        e->setText(o.def);
        if (!o.placeholder.isEmpty())
            e->setPlaceholderText(o.placeholder);
        connect(e, &QLineEdit::textEdited, this, [this, key = o.key] { m_edited.insert(key); });
        connect(e, &QLineEdit::textChanged, this, [this] {
            if (!m_updating) {
                refreshDefaults();
                validate();
            }
        });
        field = e;
    }
    if (!o.hint.isEmpty()) {
        auto *wrap = new QWidget(this);
        auto *col = new QVBoxLayout(wrap);
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(2);
        col->addWidget(field);
        auto *hint = new QLabel(o.hint, wrap);
        hint->setWordWrap(true);
        hint->setStyleSheet(mutedStyle());
        col->addWidget(hint);
        m_fields.insert(o.key, field);
        return wrap;
    }
    m_fields.insert(o.key, field);
    return field;
}

void NewProjectDialog::browseImage(QLineEdit *edit)
{
    const QString file = FileDialogs::getOpenFileName(this, tr("App Icon"), QDir::homePath(),
                                                      tr("Images (*.png *.svg *.jpg *.jpeg *.webp *.bmp);;All files (*)"));
    if (!file.isEmpty())
        edit->setText(file);
}

void NewProjectDialog::updatePreview(const QString &path)
{
    QLabel *preview = m_previews.value(QStringLiteral("icon"));
    if (!preview)
        return;
    QPixmap pm;
    if (!path.isEmpty()) {
        QImageReader r(path);
        r.setAutoTransform(true);
        if (r.format() == "svg" || r.format() == "svgz")
            r.setScaledSize(QSize(40, 40));
        const QImage img = r.read();
        if (!img.isNull())
            pm = QPixmap::fromImage(img.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    preview->setPixmap(pm);
}

void NewProjectDialog::rebuildOptions()
{
    while (m_form->rowCount() > m_staticRows)
        m_form->removeRow(m_staticRows);
    m_fields.clear();
    m_previews.clear();
    m_edited.clear();

    const ProjectTemplates::Template *t = ProjectTemplates::find(m_templateId);
    if (!t) {
        m_title->setText(tr("Empty Project"));
        m_description->setText(tr("A new, empty folder. Add files and folders from the explorer."));
        m_requirement->setVisible(false);
        m_found->setVisible(false);
        m_info->setVisible(false);
        return;
    }
    m_title->setText(t->name);
    m_info->setToolTip(t->attribution);
    m_info->setVisible(!t->attribution.isEmpty());
    m_description->setText(t->description);

    m_updating = true;
    for (const ProjectTemplates::Option &o : t->options) {
        QWidget *w = makeField(o);
        if (o.type == QLatin1String("bool"))
            m_form->addRow(QString(), w);
        else
            m_form->addRow(o.label + QLatin1Char(':'), w);
    }
    m_updating = false;
    refreshDefaults();

    updateRequirements();
}

// Options the user has not touched follow the project name (package com.example.<name>, app name = project name).
void NewProjectDialog::refreshDefaults()
{
    const ProjectTemplates::Template *t = ProjectTemplates::find(m_templateId);
    if (!t || m_updating)
        return;
    m_updating = true;
    for (const ProjectTemplates::Option &o : t->options) {
        auto *e = qobject_cast<QLineEdit *>(m_fields.value(o.key));
        if (!e || m_edited.contains(o.key) || o.type == QLatin1String("image"))
            continue;
        const QString v = ProjectTemplates::defaultValue(*t, o, values());
        if (e->text() != v)
            e->setText(v);
    }
    m_updating = false;
}

namespace {
// Package that provides a tool, for the hint (Debian/Ubuntu names; other distributions name them alike).
// Windows: how to get a missing tool there.
// Node.js and the JavaScript package managers: the same advice on every OS (npm comes with Node.js).
QString nodeToolHint(const QString &tool, bool windows)
{
    if (tool == QLatin1String("node") || tool == QLatin1String("npm"))
        return windows ? QObject::tr("Node.js was not found on PATH. Install the LTS version (winget install OpenJS.NodeJS.LTS, or "
                                     "https://nodejs.org), then restart QODE. The project is still created.")
                       : QObject::tr("Node.js was not found on PATH. Install the LTS version from https://nodejs.org, with nvm, or with "
                                     "your package manager (sudo apt install nodejs npm). The project is still created.");
    if (tool == QLatin1String("pnpm"))
        return QObject::tr("pnpm was not found on PATH. Install it with npm install -g pnpm (or corepack enable pnpm), or pick npm. "
                           "The project is still created.");
    if (tool == QLatin1String("yarn"))
        return QObject::tr("Yarn was not found on PATH. Install it with npm install -g yarn (or corepack enable yarn), or pick npm. "
                           "The project is still created.");
    if (tool == QLatin1String("bun"))
        return windows ? QObject::tr("Bun was not found on PATH. Install it with winget install Oven-sh.Bun (or see https://bun.sh), "
                                     "or pick npm. The project is still created.")
                       : QObject::tr("Bun was not found on PATH. Install it from https://bun.sh (curl -fsSL https://bun.sh/install | bash), "
                                     "or pick npm. The project is still created.");
    return {};
}

// Node.js tools are often only on a login shell's PATH (nvm, fnm, Volta, ~/.bun/bin), which the terminal has but a QODE
// started from the desktop does not: look next to the Node.js QODE finds and in the usual install folders too.
bool nodeToolFound(const QString &tool)
{
    if (tool == QLatin1String("node"))
        return !LspServers::nodeExecutable().isEmpty();
    if (!QStandardPaths::findExecutable(tool).isEmpty())
        return true;
    QStringList dirs;
    const QString node = LspServers::nodeExecutable();
    if (!node.isEmpty())
        dirs << QFileInfo(node).absolutePath();
    const QString home = QDir::homePath();
    dirs << home + QStringLiteral("/.bun/bin") << home + QStringLiteral("/.local/share/pnpm") << home + QStringLiteral("/.local/bin")
         << home + QStringLiteral("/.yarn/bin");
    for (const QString &d : Platform::extraBinDirs())
        dirs << QDir::fromNativeSeparators(d);
    return !QStandardPaths::findExecutable(tool, dirs).isEmpty();
}

QString windowsInstallFor(const QString &tool)
{
    if (tool == QLatin1String("msvc"))
        return QObject::tr("Visual Studio's C++ compiler was not found. Install the Visual Studio Build Tools with the "
                           "\"Desktop development with C++\" workload (winget install Microsoft.VisualStudio.2022.BuildTools), "
                           "or pick gcc / clang. The project is still created.");
    if (tool == QLatin1String("gcc") || tool == QLatin1String("g++"))
        return QObject::tr("%1 was not found on PATH. Install MinGW-w64, for example with MSYS2 (winget install MSYS2.MSYS2, then "
                           "pacman -S mingw-w64-ucrt-x86_64-gcc) and add its ucrt64\\bin folder to PATH. The project is still created.")
            .arg(tool);
    if (tool == QLatin1String("clang") || tool == QLatin1String("clang++"))
        return QObject::tr("%1 was not found on PATH. Install LLVM (winget install LLVM.LLVM) and add it to PATH. The project is "
                           "still created.").arg(tool);
    if (tool == QLatin1String("cmake"))
        return QObject::tr("cmake was not found on PATH. Install it with winget install Kitware.CMake (Visual Studio and the Qt "
                           "installer also bring one). The project is still created.");
    return QObject::tr("%1 was not found on PATH. The project is still created.").arg(tool);
}

QString packageFor(const QString &tool)
{
    if (tool == QLatin1String("g++") || tool == QLatin1String("gcc") || tool == QLatin1String("make"))
        return QStringLiteral("build-essential");
    if (tool == QLatin1String("clang++") || tool == QLatin1String("clang"))
        return QStringLiteral("clang");
    return tool;
}

// "3.12.3" >= 3.10: the first two numbers of `version` against major.minor.
bool atLeast(const QString &version, int major, int minor)
{
    const QStringList p = version.split(QLatin1Char('.'));
    const int a = p.value(0).toInt(), b = p.value(1).toInt();
    return a > major || (a == major && b >= minor);
}

// Qt 6 headers next to a qmake6 (what both the qmake and the CMake template need to build).
bool qt6Installed()
{
    static const bool ok = [] {
        QString qmake = QStandardPaths::findExecutable(QStringLiteral("qmake6"));
        if (qmake.isEmpty())
            qmake = Platform::qmakeCandidates().value(0); // Windows: the Qt installer's kits (Unix: none)
        if (qmake.isEmpty())
            return false;
        QProcess p;
        p.start(qmake, {QStringLiteral("-query"), QStringLiteral("QT_INSTALL_HEADERS")});
        if (!p.waitForFinished(3000))
            return false;
        const QString dir = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        return QFileInfo(dir + QStringLiteral("/QtWidgets")).isDir();
    }();
    return ok;
}
} // namespace

// Prerequisites only warn: the project is still created and the tool can be installed afterwards.
void NewProjectDialog::updateRequirements()
{
    QStringList warnings;
    const ProjectTemplates::Template *t = ProjectTemplates::find(m_templateId);
    ProjectTemplates::Values vals = values();
    // Conditions may also test the OS and the Windows values (tool:msvc?qtKit=msvc).
    vals.insert(QStringLiteral("os"), Platform::osTag());
    const QMap<QString, QString> platform = Platform::templateValues();
    for (auto it = platform.begin(); it != platform.end(); ++it)
        if (!vals.contains(it.key()))
            vals.insert(it.key(), it.value());
    const bool windows = Platform::osTag() == QLatin1String("win");
    QStringList missingTools;
    QStringList found; // the toolchain in use, shown muted above the warnings
    if (t) {
        for (QString req : t->needs) {
            const int q = req.indexOf(QLatin1Char('?'));
            if (q >= 0) {
                const QString cond = req.mid(q + 1);
                req.truncate(q);
                const int eq = cond.indexOf(QLatin1Char('='));
                if (eq > 0 && vals.value(cond.left(eq)) != cond.mid(eq + 1))
                    continue;
            }
            static const QRegularExpression jdk(QStringLiteral(R"(^jdk(\d+)$)"));
            static const QRegularExpression pyRe(QStringLiteral(R"(^python(\d+)\.(\d+)$)")); // python3.10 = Python 3.10 or newer
            static const QRegularExpression rustRe(QStringLiteral(R"(^rust(\d+)\.(\d+)$)"));  // rust1.85 = Rust 1.85 or newer
            static const QRegularExpression androidRe(QStringLiteral(R"(^android-sdk(\d*)$)")); // android-sdk37 = SDK + API 37
            const auto m = jdk.match(req);
            if (m.hasMatch()) {
                const int need = m.captured(1).toInt();
                if (LspServers::findJava(need).executable.isEmpty())
                    warnings << tr("A JDK %1 or newer was not found. Gradle needs one to build and run the project: install it or set JAVA_HOME. The project is still created.").arg(need);
            } else if (req == QLatin1String("qt6")) {
                if (!qt6Installed())
                    warnings << (windows ? tr("Qt 6 was not found. Install it with the Qt Online Installer (https://www.qt.io/download-qt-installer), "
                                              "into C:\\Qt, or put its bin folder on PATH. The project is still created.")
                                         : tr("Qt 6 development files were not found (on Debian/Ubuntu: sudo apt install qt6-base-dev). The project is still created."));
            } else if (pyRe.match(req).hasMatch()) {
                const auto pm = pyRe.match(req);
                const PythonProject::Interpreter py = PythonProject::systemPython();
                if (py.path.isEmpty())
                    warnings << (windows ? tr("Python 3 was not found. Install it from https://www.python.org/downloads/ (or winget install "
                                              "Python.Python.3.13), then reopen this dialog. The project is still created.")
                                         : tr("Python 3 was not found. Install it with your package manager (for example: sudo apt install "
                                              "python3 python3-venv). The project is still created."));
                else if (!atLeast(py.version, pm.captured(1).toInt(), pm.captured(2).toInt()))
                    warnings << tr("Python %1 was found, but this project needs Python %2.%3 or newer. The project is still created.")
                                    .arg(py.version, pm.captured(1), pm.captured(2));
                if (!py.path.isEmpty())
                    found << tr("Python %1 (%2)").arg(py.version, FileManager::displayPath(py.path));
            } else if (req == QLatin1String("venv")) {
                // uv makes a venv without the venv module (and finds or fetches a Python itself).
                const QString uv = LspServers::uvExecutable();
                if (!uv.isEmpty())
                    found << tr("The .venv is created with uv (%1).").arg(FileManager::displayPath(uv));
                else if (!PythonProject::systemPython().path.isEmpty() && !PythonProject::systemCanMakeVenv())
                    warnings << (windows ? tr("This Python cannot create a virtual environment (its venv / ensurepip modules are missing). "
                                              "Reinstall Python from python.org, or install uv. The project is still created, without the .venv.")
                                         : tr("Python's venv module is missing, so the .venv cannot be created (on Debian/Ubuntu: sudo apt "
                                              "install python3-venv; installing uv also works). The project is still created, without the .venv."));
                else if (!PythonProject::systemPython().path.isEmpty())
                    found << tr("The .venv is created with python -m venv.");
            } else if (rustRe.match(req).hasMatch()) {
                const auto rm = rustRe.match(req);
                const QString cargo = CargoProject::cargoExecutable();
                if (cargo.isEmpty()) {
                    warnings << (windows ? tr("Rust (cargo) was not found. Install it with rustup: winget install Rustlang.Rustup, or "
                                              "https://rustup.rs. The project is still created.")
                                         : tr("Rust (cargo) was not found. Install it with rustup (https://rustup.rs): curl --proto '=https' "
                                              "--tlsv1.2 -sSf https://sh.rustup.rs | sh. The project is still created."));
                } else {
                    const QString version = CargoProject::rustcVersion();
                    if (!version.isEmpty() && !atLeast(version, rm.captured(1).toInt(), rm.captured(2).toInt()))
                        warnings << tr("Rust %1 was found, but this project needs Rust %2.%3 or newer: run rustup update. The project "
                                       "is still created.").arg(version, rm.captured(1), rm.captured(2));
                    QString line = version.isEmpty() ? tr("cargo (%1)").arg(FileManager::displayPath(cargo))
                                                     : tr("Rust %1, cargo (%2)").arg(version, FileManager::displayPath(cargo));
                    if (!CargoProject::cargoOnPath())
                        line += tr(". It is not on QODE's PATH: if the terminal cannot find cargo, log out and back in (or restart QODE "
                                   "from a terminal) so PATH includes %1.").arg(FileManager::displayPath(QFileInfo(cargo).absolutePath()));
                    found << line;
                }
                // rustc links through the platform's linker: cc on Linux, Visual Studio's link.exe for the default Windows toolchain.
                if (windows && !Platform::hasMsvc())
                    warnings << tr("Rust's default Windows toolchain links with Visual Studio's C++ build tools, which were not found. "
                                   "Install the Visual Studio Build Tools with the \"Desktop development with C++\" workload (winget "
                                   "install Microsoft.VisualStudio.2022.BuildTools). The project is still created.");
                else if (!windows && QStandardPaths::findExecutable(QStringLiteral("cc")).isEmpty())
                    warnings << tr("Rust needs a C linker (cc) to build programs and none was found (for example: sudo apt install "
                                   "build-essential). The project is still created.");
            } else if (const auto am = androidRe.match(ProjectTemplates::expand(*t, req, vals)); am.hasMatch()) {
                // android-sdk37 (or android-sdk{{androidCompileSdk}}): an Android SDK with the platform the build
                // compiles against.
                const QString api = am.captured(1);
                const QString sdk = AndroidSdk::root();
                if (sdk.isEmpty()) {
                    warnings << tr("No Android SDK was found. Gradle needs one to build the app: Project > Android SDK… downloads "
                                   "Google's Command-line Tools and installs the rest, or install Android Studio. The project is still "
                                   "created.");
                } else {
                    found << tr("Android SDK (%1)").arg(FileManager::displayPath(sdk));
                    const QStringList platforms = QDir(sdk + QStringLiteral("/platforms")).entryList({QStringLiteral("android-*")}, QDir::Dirs);
                    const bool has = std::any_of(platforms.cbegin(), platforms.cend(), [&api](const QString &p) {
                        return p == QStringLiteral("android-") + api || p.startsWith(QStringLiteral("android-%1.").arg(api));
                    });
                    if (!api.isEmpty() && !has)
                        warnings << tr("The SDK has no Android API %1 platform, which this project compiles against. Install it from "
                                       "Project > Android SDK… (Install Missing) or: sdkmanager \"platforms;android-%1\". The project is still created.").arg(api);
                }
            } else if (req.startsWith(QLatin1String("tool:"))) {
                const QString tool = ProjectTemplates::expand(*t, req.mid(5), vals);
                static const QStringList nodeTools{"node", "npm", "pnpm", "yarn", "bun"};
                const bool found = tool == QLatin1String("msvc") ? Platform::hasMsvc()
                                   : nodeTools.contains(tool)    ? nodeToolFound(tool)
                                                                 : !QStandardPaths::findExecutable(tool).isEmpty();
                if (!found && !missingTools.contains(tool))
                    missingTools << tool;
            }
        }
    }
    for (const QString &tool : std::as_const(missingTools))
        warnings << (!nodeToolHint(tool, windows).isEmpty() ? nodeToolHint(tool, windows)
                     : windows ? windowsInstallFor(tool)
                             : tr("%1 was not found. Install it with your package manager (for example: sudo apt install %2). The project is still created.")
                                   .arg(tool, packageFor(tool)));
    const Theme theme = Theme::byName(SettingsManager::instance().theme());
    warnings.removeDuplicates();
    m_found->setText(found.join(QLatin1Char('\n')));
    m_found->setVisible(!found.isEmpty());
    m_requirement->setStyleSheet(QStringLiteral("color: %1;").arg(theme.warning.name()));
    m_requirement->setText(warnings.join(QLatin1Char('\n')));
    m_requirement->setVisible(!warnings.isEmpty());
}

void NewProjectDialog::validate()
{
    if (m_updating)
        return;
    updateRequirements();
    QString msg;
    if (!projectName().isEmpty())
        msg = FileManager::validateName(projectName());
    if (msg.isEmpty() && projectName().contains(QRegularExpression(QStringLiteral(R"(\s)"))))
        msg = tr("The project name can't contain a space.");
    bool ok = !projectName().isEmpty() && msg.isEmpty() && !location().isEmpty();

    const QString full = QDir(location()).filePath(projectName());
    if (ok && !m_templateId.isEmpty()) {
        const QFileInfo target(full);
        if (target.exists() && (!target.isDir() || !QDir(full).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)))
            msg = tr("\"%1\" already exists and is not empty.").arg(FileManager::displayPath(full));
        else if (const ProjectTemplates::Template *t = ProjectTemplates::find(m_templateId))
            msg = ProjectTemplates::validate(*t, values());
        ok = msg.isEmpty();
    }

    const Theme theme = Theme::byName(SettingsManager::instance().theme());
    if (ok) {
        m_hint->setStyleSheet(mutedStyle());
        m_hint->setText(tr("Will be created at: %1").arg(FileManager::displayPath(full)));
    } else {
        m_hint->setStyleSheet(QStringLiteral("color: %1;").arg(msg.isEmpty() ? theme.textMuted.name() : theme.danger.name()));
        m_hint->setText(msg);
    }
    m_create->setEnabled(ok);
}
