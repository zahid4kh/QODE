#include "jvm/DependencyDialog.h"

#include "jvm/MavenCentral.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

using DependencyRecipes::Repo;
using GradleDeps::Entry;

namespace {
constexpr int kIndexRole = Qt::UserRole + 1;
constexpr int kNewRole = Qt::UserRole + 2;
constexpr int kVersionRole = Qt::UserRole + 3; // Installed: the resolved version
constexpr int kMaxParallel = 6;
constexpr int kTabAdd = 0, kTabInstalled = 1, kTabUpdates = 2;

Theme theme()
{
    return Theme::byName(SettingsManager::instance().theme());
}

bool isBom(const QString &artifact)
{
    return artifact.endsWith(QLatin1String("-bom")) || artifact == QLatin1String("bom") || artifact.endsWith(QLatin1String("-dependencies"));
}

QStringList scopesFor(bool android)
{
    QStringList s{QStringLiteral("implementation"), QStringLiteral("api"), QStringLiteral("compileOnly"), QStringLiteral("runtimeOnly"),
                  QStringLiteral("testImplementation"), QStringLiteral("testRuntimeOnly")};
    if (android)
        s << QStringLiteral("androidTestImplementation") << QStringLiteral("debugImplementation") << QStringLiteral("releaseImplementation");
    s << QStringLiteral("ksp") << QStringLiteral("kapt") << QStringLiteral("annotationProcessor");
    if (android)
        s << QStringLiteral("kspAndroidTest") << QStringLiteral("coreLibraryDesugaring");
    return s;
}

// "1 known vulnerability" / "3 known vulnerabilities".
QString vulnCount(int n, bool known = true)
{
    return n == 1 ? (known ? QObject::tr("1 known vulnerability") : QObject::tr("1 vulnerability"))
                  : (known ? QObject::tr("%1 known vulnerabilities") : QObject::tr("%1 vulnerabilities")).arg(n);
}

QString severityRank(const QList<ArtifactSearch::Vulnerability> &list)
{
    static const QStringList order{QStringLiteral("CRITICAL"), QStringLiteral("HIGH"), QStringLiteral("MODERATE"), QStringLiteral("LOW")};
    for (const QString &s : order)
        for (const ArtifactSearch::Vulnerability &v : list)
            if (v.severity.compare(s, Qt::CaseInsensitive) == 0)
                return s.toLower();
    return {};
}

QList<ArtifactSearch::Vulnerability> affecting(const QList<ArtifactSearch::Vulnerability> &all, const QString &version)
{
    QList<ArtifactSearch::Vulnerability> out;
    if (version.isEmpty())
        return out;
    for (const ArtifactSearch::Vulnerability &v : all)
        if (v.affects(version))
            out << v;
    return out;
}

// The version that fixes them all: the highest of their first fixed versions; "" when one has none.
QString fixedIn(const QList<ArtifactSearch::Vulnerability> &list, const QString &version)
{
    QString best;
    for (const ArtifactSearch::Vulnerability &v : list) {
        const QString f = v.fixedAfter(version);
        if (f.isEmpty())
            return {};
        if (best.isEmpty() || MavenCentral::compareVersions(f, best) > 0)
            best = f;
    }
    return best;
}

QString vulnTooltip(const QList<ArtifactSearch::Vulnerability> &list, const QString &version)
{
    QStringList lines;
    for (const ArtifactSearch::Vulnerability &v : list) {
        const QString fix = v.fixedAfter(version);
        lines << QStringLiteral("%1%2: %3%4")
                     .arg(v.label(), v.severity.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(v.severity.toLower()), v.summary,
                          fix.isEmpty() ? QObject::tr(" (no fixed version known)") : QObject::tr(" (fixed in %1)").arg(fix));
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

DependencyDialog::DependencyDialog(const QString &root, const QString &currentFile, QWidget *parent)
    : QDialog(parent)
    , m_root(root)
    , m_search(new ArtifactSearch(this))
{
    setWindowTitle(tr("Dependencies"));
    resize(820, 660);
    m_search->prepareGoogleIndex();

    m_module = new QComboBox(this);
    m_moduleNote = new QLabel(this);
    m_moduleNote->setStyleSheet(QStringLiteral("color: %1;").arg(theme().textMuted.name()));
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Module:"), this));
    top->addWidget(m_module, 1);
    top->addWidget(m_moduleNote);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(buildAddTab(), tr("Add"));
    m_tabs->addTab(buildInstalledTab(), tr("Installed"));
    m_tabs->addTab(buildUpdatesTab(), tr("Updates"));
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int i) {
        if (i == kTabUpdates && m_declared.isEmpty() && m_lookupBusy == 0)
            checkUpdates();
        if (i == kTabInstalled && m_installed->topLevelItemCount() == 0)
            refreshInstalled();
    });
    connect(m_search, &ArtifactSearch::googleIndexChanged, this, [this] {
        if (!m_query->text().trimmed().isEmpty() && m_tabs->currentIndex() == kTabAdd)
            search();
    });
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_tabs, 1);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_status, 1);
    bottom->addWidget(buttons, 0, Qt::AlignBottom);
    layout->addLayout(bottom);

    // Modules: the Gradle build scripts of the project (and Maven poms); the one of the open file, else the app module.
    QStringList files = GradleDeps::buildScripts(root);
    for (const QString &f : DependencyEdit::buildFiles(root))
        if (f.endsWith(QLatin1String("pom.xml")))
            files << f;
    QString preferred;
    for (const QString &f : std::as_const(files)) {
        const QString dir = QFileInfo(f).absolutePath();
        if (!currentFile.isEmpty() && currentFile.startsWith(dir + QLatin1Char('/'))
            && (preferred.isEmpty() || dir.size() > QFileInfo(preferred).absolutePath().size()))
            preferred = f;
    }
    const QString rootBuild = GradleDeps::rootBuildFile(root);
    if ((preferred.isEmpty() || preferred == rootBuild) && files.size() > 1) {
        // The root of a multi-module build mostly declares plugins: the app module instead.
        QString fallback;
        for (const QString &f : std::as_const(files)) {
            if (f == rootBuild || f.endsWith(QLatin1String("pom.xml")))
                continue;
            QFile file(f);
            const QString text = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.read(256 * 1024)) : QString();
            if (text.contains(QLatin1String("android.application")) || text.contains(QLatin1String("com.android.application"))) {
                preferred = f;
                break;
            }
            if (fallback.isEmpty() && text.contains(QLatin1String("dependencies")))
                fallback = f;
        }
        if ((preferred.isEmpty() || preferred == rootBuild) && !fallback.isEmpty())
            preferred = fallback;
    }
    for (const QString &f : std::as_const(files)) {
        m_module->addItem(QDir(root).relativeFilePath(f), f);
        if (f == preferred)
            m_module->setCurrentIndex(m_module->count() - 1);
    }
    connect(m_module, &QComboBox::currentIndexChanged, this, &DependencyDialog::moduleChanged);
    moduleChanged();
    m_query->setFocus();
    setStatus(files.isEmpty() ? tr("No Gradle or Maven build file was found in the project.") : QString(), files.isEmpty());
}

QWidget *DependencyDialog::buildAddTab()
{
    auto *w = new QWidget(this);
    m_query = new QLineEdit(w);
    m_query->setPlaceholderText(tr("Search libraries and plugins: room, hilt, retrofit, ksp, PhilJay/MPAndroidChart, group:artifact"));
    m_query->setClearButtonEnabled(true);
    auto *searchBtn = new QPushButton(tr("Search"), w);
    connect(m_query, &QLineEdit::returnPressed, this, &DependencyDialog::search);
    connect(searchBtn, &QPushButton::clicked, this, &DependencyDialog::search);
    m_results = new QTreeWidget(w);
    m_results->setHeaderLabels({tr("Name"), tr("Type"), tr("Repository"), tr("Latest")});
    m_results->setRootIsDecorated(false);
    m_results->setUniformRowHeights(true);
    m_results->setTextElideMode(Qt::ElideMiddle);
    m_results->header()->setStretchLastSection(false);
    m_results->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 4; ++c)
        m_results->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    connect(m_results, &QTreeWidget::currentItemChanged, this, &DependencyDialog::selectResult);
    connect(m_results, &QTreeWidget::itemDoubleClicked, this, [this] {
        if (m_addBtn->isEnabled())
            add();
    });

    m_detail = new QLabel(w);
    m_detail->setWordWrap(true);
    m_detail->setTextFormat(Qt::RichText);
    m_detail->setOpenExternalLinks(true);

    m_version = new QComboBox(w);
    m_version->setEditable(true);
    m_version->setInsertPolicy(QComboBox::NoInsert);
    m_version->setMinimumWidth(220);
    connect(m_version, &QComboBox::currentTextChanged, this, &DependencyDialog::showVersionState);
    m_preRelease = new QCheckBox(tr("Show pre-releases"), w);
    connect(m_preRelease, &QCheckBox::toggled, this, &DependencyDialog::fillVersions);
    m_security = new QLabel(w);
    m_security->setWordWrap(true);
    m_scope = new QComboBox(w);
    m_scope->setEditable(true); // product-flavour configurations ("freeImplementation") are typed in
    m_scope->setInsertPolicy(QComboBox::NoInsert);
    m_catalog = new QCheckBox(tr("Add to the version catalog (gradle/libs.versions.toml)"), w);
    m_extrasBox = new QWidget(w);
    m_extras = new QVBoxLayout(m_extrasBox);
    m_extras->setContentsMargins(0, 0, 0, 0);
    m_extras->setSpacing(2);
    m_addBtn = new QPushButton(tr("Add"), w);
    m_addBtn->setEnabled(false);
    connect(m_addBtn, &QPushButton::clicked, this, &DependencyDialog::add);

    auto *row = new QHBoxLayout;
    row->addWidget(m_query, 1);
    row->addWidget(searchBtn);
    auto *versionRow = new QHBoxLayout;
    versionRow->addWidget(m_version);
    versionRow->addWidget(m_preRelease);
    versionRow->addStretch(1);
    auto *form = new QFormLayout;
    form->addRow(tr("Version:"), versionRow);
    form->addRow(QString(), m_security);
    form->addRow(tr("Configuration:"), m_scope);
    form->addRow(tr("Also add:"), m_extrasBox);
    form->addRow(QString(), m_catalog);
    auto *layout = new QVBoxLayout(w);
    layout->addLayout(row);
    m_results->setMinimumHeight(140);
    layout->addWidget(m_results, 1);
    layout->addWidget(m_detail);
    layout->addLayout(form);
    layout->addWidget(m_addBtn, 0, Qt::AlignRight);
    return w;
}

QWidget *DependencyDialog::buildInstalledTab()
{
    auto *w = new QWidget(this);
    m_installedState = new QLabel(w);
    m_installedState->setWordWrap(true);
    m_installed = new QTreeWidget(w);
    m_installed->setHeaderLabels({tr("Name"), tr("Version"), tr("Configuration"), tr("Security")});
    m_installed->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_installed->setUniformRowHeights(true);
    m_installed->setTextElideMode(Qt::ElideMiddle);
    m_installed->header()->setStretchLastSection(false);
    m_installed->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 4; ++c)
        m_installed->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_installed->setMinimumHeight(160);
    connect(m_installed, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        const QVariant i = it->data(0, kIndexRole);
        if (i.isValid())
            emit openRequested(m_entries.value(i.toInt()).file, m_entries.value(i.toInt()).line);
    });
    m_openBtn = new QPushButton(tr("Show in Editor"), w);
    m_openBtn->setEnabled(false);
    m_removeBtn = new QPushButton(tr("Remove…"), w);
    m_removeBtn->setEnabled(false);
    connect(m_installed, &QTreeWidget::itemSelectionChanged, this, [this] {
        bool any = false;
        for (QTreeWidgetItem *it : m_installed->selectedItems())
            any = any || it->data(0, kIndexRole).isValid();
        m_removeBtn->setEnabled(any);
        m_openBtn->setEnabled(any);
    });
    connect(m_openBtn, &QPushButton::clicked, this, [this] {
        for (QTreeWidgetItem *it : m_installed->selectedItems())
            if (it->data(0, kIndexRole).isValid()) {
                const Entry &e = m_entries.at(it->data(0, kIndexRole).toInt());
                emit openRequested(e.file, e.line);
                return;
            }
    });
    connect(m_removeBtn, &QPushButton::clicked, this, &DependencyDialog::removeSelected);
    auto *refresh = new QPushButton(tr("Reload"), w);
    connect(refresh, &QPushButton::clicked, this, &DependencyDialog::refreshInstalled);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(refresh);
    buttons->addStretch(1);
    buttons->addWidget(m_openBtn);
    buttons->addWidget(m_removeBtn);
    auto *layout = new QVBoxLayout(w);
    layout->addWidget(m_installedState);
    layout->addWidget(m_installed, 1);
    layout->addLayout(buttons);
    return w;
}

QWidget *DependencyDialog::buildUpdatesTab()
{
    auto *w = new QWidget(this);
    m_updatesState = new QLabel(tr("Checks every library and plugin the build declares with a version."), w);
    m_updatesState->setWordWrap(true);
    m_updates = new QTreeWidget(w);
    m_updates->setHeaderLabels({tr("Library"), tr("Current"), tr("Newest"), tr("Declared in")});
    m_updates->setRootIsDecorated(false);
    m_updates->setUniformRowHeights(true);
    m_updates->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_updates->header()->setStretchLastSection(false);
    m_updates->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_updates->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_checkBtn = new QPushButton(tr("Check Again"), w);
    connect(m_checkBtn, &QPushButton::clicked, this, &DependencyDialog::checkUpdates);
    m_applyBtn = new QPushButton(tr("Update Selected"), w);
    m_applyBtn->setEnabled(false);
    connect(m_applyBtn, &QPushButton::clicked, this, [this] {
        QList<QPair<DependencyEdit::Declared, QString>> list;
        for (int i = 0; i < m_updates->topLevelItemCount(); ++i) {
            QTreeWidgetItem *it = m_updates->topLevelItem(i);
            if (it->checkState(0) == Qt::Checked)
                list << qMakePair(m_declared.value(it->data(0, kIndexRole).toInt()), it->data(0, kNewRole).toString());
        }
        if (!list.isEmpty())
            emit updatesRequested(list);
    });
    connect(m_updates, &QTreeWidget::itemChanged, this, [this] {
        bool any = false;
        for (int i = 0; i < m_updates->topLevelItemCount() && !any; ++i)
            any = m_updates->topLevelItem(i)->checkState(0) == Qt::Checked;
        m_applyBtn->setEnabled(any);
    });
    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    buttons->addWidget(m_checkBtn);
    buttons->addWidget(m_applyBtn);
    auto *layout = new QVBoxLayout(w);
    layout->addWidget(m_updatesState);
    m_updates->setMinimumHeight(120);
    layout->addWidget(m_updates, 1);
    layout->addLayout(buttons);
    return w;
}

void DependencyDialog::setScript(const QString &path, const QString &text)
{
    m_script = path;
    m_scriptText = text;
    setWindowTitle(tr("Dependencies of %1").arg(QFileInfo(path).fileName()));
    m_module->blockSignals(true);
    m_module->clear();
    m_module->addItem(QFileInfo(path).fileName(), path);
    m_module->setEnabled(false);
    m_module->blockSignals(false);
    m_moduleNote->clear();
    m_scope->clear();
    m_scope->setEnabled(false);
    m_catalog->hide();
    m_tabs->setTabEnabled(kTabInstalled, false);
    m_addBtn->setText(tr("Add @file:DependsOn"));
    setStatus(QString());
}

void DependencyDialog::showUpdates()
{
    m_tabs->setCurrentIndex(kTabUpdates);
}

void DependencyDialog::setStatus(const QString &text, bool error)
{
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg((error ? theme().danger : theme().textMuted).name()));
    m_status->setText(text);
}

QString DependencyDialog::moduleFile() const
{
    return m_module->currentData().toString();
}

bool DependencyDialog::gradleModule() const
{
    return m_script.isEmpty() && !moduleFile().isEmpty() && !moduleFile().endsWith(QLatin1String("pom.xml"));
}

QString DependencyDialog::kotlinVersion() const
{
    GradleDeps::Session s(m_root);
    return s.kotlinVersion().first;
}

void DependencyDialog::moduleChanged()
{
    if (!m_script.isEmpty())
        return;
    const QString file = moduleFile();
    const bool maven = file.endsWith(QLatin1String("pom.xml"));
    const QString keep = m_scope->currentText();
    m_scope->clear();
    if (maven) {
        m_scope->addItems(DependencyEdit::mavenScopes());
    } else {
        QFile f(file);
        const QString text = f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(512 * 1024)) : QString();
        m_scope->addItems(scopesFor(text.contains(QLatin1String("android"))));
    }
    if (const int i = m_scope->findText(keep); i >= 0)
        m_scope->setCurrentIndex(i);
    const bool canCatalog = !maven && !GradleDeps::catalogPath(m_root).isEmpty();
    m_catalog->setVisible(canCatalog);
    if (canCatalog) {
        GradleDeps::Session s(m_root);
        m_catalog->setChecked(s.useCatalogByDefault(file));
    }
    m_moduleNote->setText(file.isEmpty() ? QString() : maven ? tr("Maven") : canCatalog ? tr("with a version catalog") : tr("coordinates in the build file"));
    m_tabs->setTabEnabled(kTabInstalled, !maven && !file.isEmpty());
    m_installed->clear();
    if (m_tabs->currentIndex() == kTabInstalled)
        refreshInstalled();
    if (m_results->currentItem())
        selectResult();
}

// --- Add ----------------------------------------------------------------------------------------------------------------

void DependencyDialog::search()
{
    const QString q = m_query->text().trimmed();
    if (q.isEmpty())
        return;
    const int token = ++m_searchToken;
    const QString keep = m_hit.key();
    m_results->clear();
    m_hits.clear();
    setStatus(tr("Searching…"));
    m_search->search(q, [this, token, keep](const QList<ArtifactSearch::Hit> &hits, bool done, const QString &note) {
        if (token != m_searchToken)
            return;
        QTreeWidgetItem *cur = m_results->currentItem();
        const QString current = cur ? m_hits.value(cur->data(0, kIndexRole).toInt()).key() : keep;
        m_results->blockSignals(true);
        m_results->clear();
        m_hits = hits;
        QTreeWidgetItem *select = nullptr;
        for (int i = 0; i < hits.size(); ++i) {
            const ArtifactSearch::Hit &h = hits.at(i);
            auto *it = new QTreeWidgetItem(m_results, {h.title(), h.isPlugin() ? tr("Plugin") : isBom(h.artifact) ? tr("BOM") : tr("Library"),
                                                       DependencyRecipes::repoName(h.repo), h.repo == Repo::MavenCentral && h.isPlugin() ? QString() : h.latest});
            it->setData(0, kIndexRole, i);
            if (!h.description.isEmpty())
                it->setToolTip(0, h.description);
            if (cur && h.key() == current)
                select = it;
        }
        if (select)
            m_results->setCurrentItem(select); // the same row as before: signals are blocked, the details stay
        m_results->blockSignals(false);
        if (!select && done && m_results->topLevelItemCount() > 0)
            m_results->setCurrentItem(m_results->topLevelItem(0));
        else if (!select && done)
            selectResult();
        if (done)
            setStatus(hits.isEmpty() ? tr("Nothing found for \"%1\". Check the spelling, or type group:artifact, or owner/repo for a GitHub project built by JitPack.")
                                           .arg(m_query->text().trimmed())
                                     : note.isEmpty() ? tr("%n result(s).", nullptr, int(hits.size())) : note,
                      hits.isEmpty());
        else
            setStatus(tr("Searching… %n so far.", nullptr, int(hits.size())) + (note.isEmpty() ? QString() : QLatin1Char(' ') + note));
    });
}

void DependencyDialog::selectResult()
{
    QTreeWidgetItem *it = m_results->currentItem();
    m_version->blockSignals(true);
    m_version->clear();
    m_version->blockSignals(false);
    m_versions.clear();
    m_versionsKnown = false;
    m_bomVersion.clear();
    m_bomName.clear();
    m_recipe = {};
    m_addBtn->setEnabled(false);
    m_security->clear();
    m_version->setToolTip(QString());
    const int token = ++m_selectToken;
    if (!it) {
        m_hit = {};
        m_detail->clear();
        fillExtras();
        return;
    }
    m_hit = m_hits.value(it->data(0, kIndexRole).toInt());
    QList<Entry> entries;
    if (gradleModule()) {
        GradleDeps::Session s(m_root);
        entries = s.entries(moduleFile());
    }
    const bool hasKsp = GradleDeps::applies(entries, QStringLiteral("com.google.devtools.ksp"));
    const bool hasKapt = GradleDeps::applies(entries, QStringLiteral("org.jetbrains.kotlin.kapt"));
    QString detail;
    if (!m_hit.isPlugin()) {
        m_recipe = DependencyRecipes::recipeFor(m_hit.group, m_hit.artifact, hasKsp, hasKapt);
        if (!m_recipe.pluginInstead.isEmpty()) {
            detail = tr("%1 is the build-classpath artifact of the <b>%2</b> plugin; it is added as a plugin.<br>")
                         .arg(m_hit.title().toHtmlEscaped(), m_recipe.pluginInstead);
            const DependencyRecipes::Plugin p = DependencyRecipes::plugin(m_recipe.pluginInstead);
            m_hit.pluginId = p.id;
            m_hit.group = p.id;
            m_hit.artifact = p.id + QStringLiteral(".gradle.plugin");
            m_hit.repo = p.repo;
            m_hit.description = p.description;
            m_recipe = {};
        }
    }
    const DependencyRecipes::Plugin known = m_hit.isPlugin() ? DependencyRecipes::plugin(m_hit.pluginId) : DependencyRecipes::Plugin();
    detail += QStringLiteral("<b>%1</b> · %2 · %3").arg(m_hit.title().toHtmlEscaped(), m_hit.isPlugin() ? tr("Gradle plugin") : tr("library"),
                                                        DependencyRecipes::repoName(m_hit.repo));
    const QString description = m_hit.description.isEmpty() ? known.description : m_hit.description;
    if (!description.isEmpty())
        detail += QStringLiteral("<br>") + description.toHtmlEscaped();
    if (m_hit.repo == Repo::JitPack)
        detail += QStringLiteral("<br>") + tr("Built by JitPack from <a href=\"https://github.com/%1/%2\">github.com/%1/%2</a>; "
                                              "the jitpack.io repository is added to the build if it is missing.")
                                               .arg(m_hit.group.mid(11), m_hit.artifact);
    if (!m_recipe.note.isEmpty())
        detail += QStringLiteral("<br>") + m_recipe.note.toHtmlEscaped();
    if (!known.note.isEmpty())
        detail += QStringLiteral("<br>") + known.note.toHtmlEscaped();
    if (m_hit.isPlugin() && GradleDeps::applies(entries, m_hit.pluginId))
        detail += QStringLiteral("<br>") + tr("The module already applies it.");
    m_detail->setText(detail);

    if (gradleModule()) {
        m_scope->setEnabled(!m_hit.isPlugin());
        const QString wanted = m_recipe.configuration.isEmpty() ? QStringLiteral("implementation") : m_recipe.configuration;
        if (m_scope->findText(wanted) < 0)
            m_scope->addItem(wanted);
        m_scope->setCurrentIndex(m_scope->findText(wanted));
    }
    fillExtras();

    if (m_hit.isPlugin() && known.versionFrom == QLatin1String("kotlin")) {
        const QString kv = kotlinVersion();
        if (!kv.isEmpty()) {
            m_versions = {kv};
            m_versionsKnown = true;
            m_version->setToolTip(tr("Kotlin compiler plugins use the project's Kotlin version."));
            fillVersions();
            return;
        }
    }
    setStatus(tr("Reading the versions of %1…").arg(m_hit.title()));
    auto got = [this, token](const QStringList &versions, Repo found, const QString &error) {
        if (token != m_selectToken)
            return;
        if (!versions.isEmpty()) {
            m_versions = versions;
            m_versionsKnown = true;
            if (found != Repo::Unknown && !m_hit.isPlugin())
                m_hit.repo = found;
            setStatus(QString());
        } else {
            m_versions = m_hit.latest.isEmpty() ? QStringList() : QStringList{m_hit.latest};
            setStatus(error.isEmpty() ? tr("No published version of %1 was found.").arg(m_hit.title())
                                      : tr("Could not read the versions (%1). A version you type is not checked.").arg(error),
                      true);
        }
        fillVersions();
    };
    if (m_hit.isPlugin())
        m_search->pluginVersions(m_hit.pluginId, m_hit.repo, got);
    else
        m_search->versions(m_hit.group, m_hit.artifact, m_hit.repo, got);
    if (m_hit.isPlugin())
        return;
    lookupVulnerabilities(m_hit.group, m_hit.artifact);
    // A BOM the module uses may manage this library: then no version is needed.
    for (const Entry &e : std::as_const(entries)) {
        if (e.kind != Entry::Platform || e.version.isEmpty())
            continue;
        const QString bomKey = e.group + QLatin1Char(':') + e.artifact + QLatin1Char(':') + e.version;
        auto apply = [this, token, e](const QHash<QString, QString> &managed) {
            if (token != m_selectToken || !m_bomVersion.isEmpty())
                return;
            const QString v = managed.value(m_hit.group + QLatin1Char(':') + m_hit.artifact);
            if (v.isEmpty())
                return;
            m_bomVersion = v;
            m_bomName = e.artifact + QLatin1Char(' ') + e.version;
            fillVersions();
        };
        if (m_boms.contains(bomKey))
            apply(m_boms.value(bomKey));
        else
            m_search->bomVersions(e.group, e.artifact, e.version, Repo::Unknown,
                                  [this, bomKey, apply](const QHash<QString, QString> &managed, const QString &) {
                                      m_boms.insert(bomKey, managed);
                                      apply(managed);
                                  });
    }
}

QString DependencyDialog::preferredVersion(const QString &pluginId, const QStringList &versions) const
{
    // KSP releases were tied to a Kotlin version ("2.1.0-1.0.29") until KSP 2.3: an older Kotlin gets its own.
    if (pluginId == QLatin1String("com.google.devtools.ksp")) {
        const QString kv = kotlinVersion();
        if (!kv.isEmpty() && MavenCentral::compareVersions(kv, QStringLiteral("2.2")) < 0)
            for (const QString &v : versions)
                if (v.startsWith(kv + QLatin1Char('-')) && MavenCentral::isStable(v))
                    return v;
    }
    return MavenCentral::newestFor(versions);
}

void DependencyDialog::fillVersions()
{
    const QString keep = m_version->currentText();
    m_version->blockSignals(true);
    m_version->clear();
    const bool all = m_preRelease->isChecked();
    if (!m_bomVersion.isEmpty())
        m_version->addItem(tr("Managed by %1 (%2)").arg(m_bomName, m_bomVersion), QString());
    for (const QString &v : std::as_const(m_versions))
        if (all || MavenCentral::isStable(v))
            m_version->addItem(v, v);
    if (m_version->count() == (m_bomVersion.isEmpty() ? 0 : 1) && !m_versions.isEmpty())
        m_version->addItem(m_versions.first(), m_versions.first()); // only pre-releases published
    // Versions with known vulnerabilities in the theme's danger colour.
    const QString key = m_hit.group + QLatin1Char(':') + m_hit.artifact;
    if (m_vulns.contains(key))
        for (int i = 0; i < m_version->count(); ++i) {
            const QString v = m_version->itemData(i).toString();
            const QList<ArtifactSearch::Vulnerability> hit = affecting(m_vulns.value(key), v.isEmpty() ? m_bomVersion : v);
            if (!hit.isEmpty()) {
                m_version->setItemData(i, theme().danger, Qt::ForegroundRole);
                m_version->setItemData(i, vulnCount(int(hit.size())), Qt::ToolTipRole);
            }
        }
    int select = keep.isEmpty() ? -1 : m_version->findText(keep);
    if (select < 0)
        select = m_hit.isPlugin() ? m_version->findText(preferredVersion(m_hit.pluginId, m_versions))
                 : m_bomVersion.isEmpty() ? m_version->findText(MavenCentral::newestFor(m_versions))
                                          : 0;
    m_version->setCurrentIndex(qMax(0, select));
    m_version->blockSignals(false);
    m_addBtn->setEnabled(!m_hit.group.isEmpty() && m_module->count() > 0 && (m_version->count() > 0 || !m_versionsKnown));
    showVersionState();
}

void DependencyDialog::showVersionState()
{
    if (m_hit.isPlugin() || m_hit.group.isEmpty()) {
        m_security->clear();
        return;
    }
    QString version = m_version->currentText().trimmed();
    if (!m_bomVersion.isEmpty() && version == m_version->itemText(0))
        version = m_bomVersion;
    const QString key = m_hit.group + QLatin1Char(':') + m_hit.artifact;
    const Theme t = theme();
    auto show = [this](const QString &text, const QColor &c, const QString &tip = QString()) {
        m_security->setStyleSheet(QStringLiteral("color: %1;").arg(c.name()));
        m_security->setText(text);
        m_security->setToolTip(tip);
    };
    if (m_versionsKnown && !version.isEmpty() && !m_versions.contains(version)) {
        show(tr("%1 is not a published version of %2.").arg(version, key), t.danger);
        return;
    }
    if (m_vulnPending.contains(key)) {
        show(tr("Checking for known vulnerabilities…"), t.textMuted);
        return;
    }
    if (m_vulnErrors.contains(key)) {
        show(tr("Could not check for known vulnerabilities: %1").arg(m_vulnErrors.value(key)), t.textMuted);
        return;
    }
    const QList<ArtifactSearch::Vulnerability> list = affecting(m_vulns.value(key), version);
    if (list.isEmpty()) {
        show(version.isEmpty() ? QString() : tr("No known vulnerabilities in %1 (OSV database).").arg(version), t.textMuted);
        return;
    }
    const QString fix = fixedIn(list, version);
    const QString sev = severityRank(list);
    show(tr("⚠ %1 has %2").arg(version, vulnCount(int(list.size())))
             + (sev.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(sev)) + QStringLiteral(": ") + list.first().label()
             + (list.size() > 1 ? QStringLiteral(" …") : QString()) + QStringLiteral(". ")
             + (fix.isEmpty() ? tr("No fixed version is known.") : tr("Fixed in %1.").arg(fix)),
         t.danger, vulnTooltip(list, version));
}

void DependencyDialog::fillExtras()
{
    while (QLayoutItem *item = m_extras->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    bool any = false;
    if (gradleModule() && !m_hit.group.isEmpty()) {
        GradleDeps::Session s(m_root);
        const QList<Entry> entries = s.entries(moduleFile());
        auto declared = [&entries](const QString &g, const QString &a) {
            return std::any_of(entries.cbegin(), entries.cend(), [&](const Entry &e) { return e.group == g && e.artifact == a; });
        };
        for (const QString &id : std::as_const(m_recipe.plugins)) {
            if (GradleDeps::applies(entries, id))
                continue;
            const DependencyRecipes::Plugin p = DependencyRecipes::plugin(id);
            auto *cb = new QCheckBox(tr("plugin %1").arg(id), m_extrasBox);
            cb->setToolTip(p.description);
            cb->setChecked(true);
            cb->setProperty("kind", QStringLiteral("plugin"));
            cb->setProperty("id", id);
            m_extras->addWidget(cb);
            any = true;
            if (p.versionFrom.isEmpty() && !m_pluginNewest.contains(id)) {
                m_search->pluginVersions(id, p.repo, [this, id](const QStringList &versions, Repo, const QString &) {
                    if (!versions.isEmpty())
                        m_pluginNewest.insert(id, preferredVersion(id, versions));
                });
            }
        }
        for (const DependencyRecipes::Companion &c : std::as_const(m_recipe.companions)) {
            if (declared(c.group, c.artifact))
                continue;
            auto *cb = new QCheckBox(QStringLiteral("%1(%2:%3)").arg(c.configuration, c.group, c.artifact), m_extrasBox);
            cb->setToolTip(c.why);
            cb->setChecked(c.checked);
            cb->setProperty("kind", QStringLiteral("companion"));
            cb->setProperty("group", c.group);
            cb->setProperty("artifact", c.artifact);
            cb->setProperty("configuration", c.configuration);
            m_extras->addWidget(cb);
            any = true;
        }
        if (m_recipe.desugaring && !s.text(moduleFile()).contains(QLatin1String("oreLibraryDesugaringEnabled"))) {
            auto *cb = new QCheckBox(tr("core library desugaring turned on in compileOptions"), m_extrasBox);
            cb->setChecked(true);
            cb->setProperty("kind", QStringLiteral("desugar"));
            m_extras->addWidget(cb);
            any = true;
        }
    }
    if (!any) {
        auto *none = new QLabel(m_hit.group.isEmpty() ? QString() : tr("Nothing else is needed."), m_extrasBox);
        none->setStyleSheet(QStringLiteral("color: %1;").arg(theme().textMuted.name()));
        m_extras->addWidget(none);
    }
}

void DependencyDialog::add()
{
    if (m_hit.group.isEmpty())
        return;
    QString version = m_version->currentText().trimmed();
    const bool managed = !m_bomVersion.isEmpty() && version == m_version->itemText(0);
    if (managed)
        version.clear();
    static const QRegularExpression valid(QStringLiteral(R"(^[\w.\-+]+$)"));
    if (!managed && version.isEmpty()) {
        setStatus(tr("Pick a version."), true);
        return;
    }
    if (!managed && !valid.match(version).hasMatch()) {
        setStatus(tr("\"%1\" is not a version number.").arg(version), true);
        return;
    }
    if (!managed && m_versionsKnown && !m_versions.contains(version)) {
        setStatus(tr("Version %1 of %2 is not published. The newest is %3.").arg(version, m_hit.title(), MavenCentral::newestFor(m_versions)), true);
        return;
    }
    if (!managed && !m_versionsKnown
        && QMessageBox::question(this, tr("Add"),
                                 tr("The versions of %1 could not be read, so %2 cannot be checked. Add it anyway?").arg(m_hit.title(), version))
               != QMessageBox::Yes)
        return;
    // Known vulnerabilities: say so before adding, offer the fixed version.
    const QString key = m_hit.group + QLatin1Char(':') + m_hit.artifact;
    const QString checked = managed ? m_bomVersion : version;
    const QList<ArtifactSearch::Vulnerability> vulns = m_hit.isPlugin() ? QList<ArtifactSearch::Vulnerability>() : affecting(m_vulns.value(key), checked);
    if (!vulns.isEmpty()) {
        const QString fix = fixedIn(vulns, checked);
        QMessageBox box(QMessageBox::Warning, tr("Known Vulnerabilities"),
                        tr("%1 %2 has %3.").arg(key, checked, vulnCount(int(vulns.size())))
                            + (fix.isEmpty() ? QLatin1Char(' ') + tr("No fixed version is known.") : QLatin1Char(' ') + tr("%1 fixes them.").arg(fix)),
                        QMessageBox::NoButton, this);
        box.setDetailedText(vulnTooltip(vulns, checked));
        QPushButton *fixed = nullptr;
        if (!fix.isEmpty() && !managed && m_versions.contains(fix))
            fixed = box.addButton(tr("Use %1").arg(fix), QMessageBox::AcceptRole);
        QPushButton *anyway = box.addButton(tr("Add Anyway"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (fixed && box.clickedButton() == fixed) {
            const int i = m_version->findText(fix);
            if (i >= 0)
                m_version->setCurrentIndex(i);
            else
                m_version->setEditText(fix);
            version = fix;
        } else if (box.clickedButton() != anyway) {
            return;
        }
    }

    if (!m_script.isEmpty()) {
        if (m_hit.isPlugin()) {
            setStatus(tr("A script cannot apply Gradle plugins."), true);
            return;
        }
        emit dependsOnRequested(key + QLatin1Char(':') + version);
        return;
    }
    if (moduleFile().endsWith(QLatin1String("pom.xml"))) {
        if (m_hit.isPlugin()) {
            setStatus(tr("Gradle plugins cannot be added to a Maven build."), true);
            return;
        }
        emit addRequested(moduleFile(), m_hit.group, m_hit.artifact, version, m_scope->currentText(), false);
        return;
    }
    addGradle();
}

void DependencyDialog::addGradle()
{
    QString version = m_version->currentText().trimmed();
    if (!m_bomVersion.isEmpty() && version == m_version->itemText(0))
        version.clear();
    const QString module = moduleFile();
    const bool catalog = m_catalog->isVisible() && m_catalog->isChecked();
    GradleDeps::Session s(m_root);
    QString error;

    QStringList plugins; // being added
    if (m_hit.isPlugin())
        plugins << m_hit.pluginId;
    for (int i = 0; i < m_extras->count(); ++i)
        if (auto *cb = qobject_cast<QCheckBox *>(m_extras->itemAt(i)->widget());
            cb && cb->isChecked() && cb->property("kind").toString() == QLatin1String("plugin"))
            plugins << cb->property("id").toString();
    // Google services fails the build without google-services.json.
    if (plugins.contains(QStringLiteral("com.google.gms.google-services"))) {
        const QString dir = QFileInfo(module).absolutePath();
        bool found = QFileInfo::exists(dir + QStringLiteral("/google-services.json"));
        for (const QString &sub : QDir(dir + QStringLiteral("/src")).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            found = found || QFileInfo::exists(dir + QStringLiteral("/src/") + sub + QStringLiteral("/google-services.json"));
        if (!found
            && QMessageBox::question(this, tr("Google Services"),
                                     tr("The Google services plugin needs google-services.json (downloaded from the Firebase console) in %1. "
                                        "Until it is there, every build of the module fails.\n\nAdd the plugin anyway?")
                                         .arg(QDir(m_root).relativeFilePath(dir).isEmpty() ? QStringLiteral(".") : QDir(m_root).relativeFilePath(dir)))
                   != QMessageBox::Yes)
            return;
    }

    bool ok;
    if (m_hit.isPlugin()) {
        DependencyRecipes::Plugin p = DependencyRecipes::plugin(m_hit.pluginId);
        if (m_hit.repo != Repo::Unknown)
            p.repo = m_hit.repo;
        ok = s.addPlugin(module, p, version, catalog, &error);
    } else {
        const QString configuration = m_scope->currentText().trimmed();
        static const QRegularExpression word(QStringLiteral(R"(^[A-Za-z_]\w*$)"));
        if (!word.match(configuration).hasMatch()) {
            setStatus(tr("\"%1\" is not a configuration name.").arg(configuration), true);
            return;
        }
        ok = s.addLibrary(module, m_hit.group, m_hit.artifact, version, configuration, catalog, isBom(m_hit.artifact), &error);
        if (ok) {
            s.ensureRepository(module, m_hit.repo == Repo::Unknown ? Repo::MavenCentral : m_hit.repo, false);
            const QString libraryVersion = version.isEmpty() ? m_bomVersion : version;
            for (int i = 0; ok && i < m_extras->count(); ++i) {
                auto *cb = qobject_cast<QCheckBox *>(m_extras->itemAt(i)->widget());
                if (!cb || !cb->isChecked())
                    continue;
                const QString kind = cb->property("kind").toString();
                QString e;
                if (kind == QLatin1String("companion")) {
                    s.addLibrary(module, cb->property("group").toString(), cb->property("artifact").toString(), version,
                                 cb->property("configuration").toString(), catalog, false, &e);
                } else if (kind == QLatin1String("plugin")) {
                    const QString id = cb->property("id").toString();
                    const DependencyRecipes::Plugin p = DependencyRecipes::plugin(id);
                    const QString v = p.versionFrom == QLatin1String("library") ? libraryVersion : m_pluginNewest.value(id);
                    if (!s.addPlugin(module, p, v, catalog, &e)) {
                        error = (v.isEmpty() && p.versionFrom.isEmpty())
                                    ? tr("The versions of the %1 plugin are still being read (or could not be): try again in a moment.").arg(id)
                                    : e;
                        ok = false;
                    }
                } else if (kind == QLatin1String("desugar")) {
                    s.enableDesugaring(module);
                }
            }
        }
    }
    if (!ok) {
        setStatus(error, true);
        return;
    }
    // One line: what was added and what came with it.
    const QString where = QDir(m_root).relativeFilePath(module);
    QString headline;
    if (m_hit.isPlugin()) {
        headline = tr("Applied the %1 plugin to %2.").arg(m_hit.pluginId, where);
    } else {
        QStringList with;
        for (int i = 0; i < m_extras->count(); ++i)
            if (auto *cb = qobject_cast<QCheckBox *>(m_extras->itemAt(i)->widget()); cb && cb->isChecked())
                with << (cb->property("kind").toString() == QLatin1String("plugin") ? tr("the %1 plugin").arg(DependencyRecipes::plugin(cb->property("id").toString()).alias)
                         : cb->property("kind").toString() == QLatin1String("companion") ? cb->property("artifact").toString()
                                                                                        : tr("desugaring"));
        headline = tr("Added %1 %2").arg(m_hit.title(), version.isEmpty() ? tr("(version from %1)").arg(m_bomName) : version);
        if (!with.isEmpty())
            headline += tr(" with %1").arg(with.join(QStringLiteral(", ")));
        headline += tr(" to %1.").arg(where);
    }
    emit changesRequested(s.changes(), headline, s.summary, s.notes);
}

void DependencyDialog::changesApplied(bool ok, const QString &message, const QString &details)
{
    setStatus(message, !ok);
    m_status->setToolTip(details);
    if (!ok)
        return;
    m_installed->clear();
    m_declared.clear();
    m_updates->clear();
    if (m_tabs->currentIndex() == kTabInstalled)
        refreshInstalled();
    if (m_results->currentItem())
        fillExtras();
}

// --- Vulnerabilities ----------------------------------------------------------------------------------------------------

void DependencyDialog::lookupVulnerabilities(const QString &group, const QString &artifact)
{
    const QString key = group + QLatin1Char(':') + artifact;
    if (group.isEmpty() || artifact.isEmpty() || m_vulns.contains(key) || m_vulnPending.contains(key))
        return;
    m_vulnPending.insert(key);
    m_search->vulnerabilities(group, artifact, [this, key](const QList<ArtifactSearch::Vulnerability> &list, const QString &error) {
        m_vulnPending.remove(key);
        if (!error.isEmpty())
            m_vulnErrors.insert(key, error);
        else
            m_vulns.insert(key, list);
        if (!m_hit.isPlugin() && m_hit.group + QLatin1Char(':') + m_hit.artifact == key && m_versionsKnown)
            fillVersions();
        else if (!m_hit.isPlugin() && m_hit.group + QLatin1Char(':') + m_hit.artifact == key)
            showVersionState();
        for (QTreeWidgetItemIterator it(m_installed); *it; ++it)
            if ((*it)->data(0, kIndexRole).isValid() && m_entries.value((*it)->data(0, kIndexRole).toInt()).id() == key)
                showInstalledSecurity(*it);
    });
}

void DependencyDialog::showInstalledSecurity(QTreeWidgetItem *item)
{
    const Entry e = m_entries.value(item->data(0, kIndexRole).toInt());
    const QString key = e.id();
    const QString version = item->data(0, kVersionRole).toString();
    const Theme t = theme();
    item->setForeground(3, t.textMuted);
    item->setToolTip(3, QString());
    if (version.isEmpty() || e.kind == Entry::Plugin) {
        item->setText(3, QString());
    } else if (m_vulnPending.contains(key)) {
        item->setText(3, tr("checking…"));
    } else if (m_vulnErrors.contains(key)) {
        item->setText(3, tr("not checked"));
        item->setToolTip(3, m_vulnErrors.value(key));
    } else {
        const QList<ArtifactSearch::Vulnerability> list = affecting(m_vulns.value(key), version);
        if (list.isEmpty()) {
            item->setText(3, tr("none known"));
        } else {
            const QString sev = severityRank(list);
            const QString fix = fixedIn(list, version);
            item->setText(3, QStringLiteral("⚠ ") + vulnCount(int(list.size()), false) + (sev.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(sev)));
            item->setForeground(3, t.danger);
            item->setToolTip(3, vulnTooltip(list, version) + (fix.isEmpty() ? QString() : QStringLiteral("\n\n") + tr("Update to %1 or newer.").arg(fix)));
        }
    }
}

// --- Installed ----------------------------------------------------------------------------------------------------------

void DependencyDialog::refreshInstalled()
{
    m_installed->clear();
    m_entries.clear();
    m_removeBtn->setEnabled(false);
    m_openBtn->setEnabled(false);
    if (!gradleModule()) {
        m_installedState->setText(tr("Available for Gradle modules."));
        return;
    }
    const int token = ++m_installedToken;
    GradleDeps::Session s(m_root);
    m_entries = s.entries(moduleFile());
    auto *plugins = new QTreeWidgetItem(m_installed, {tr("Plugins")});
    auto *libs = new QTreeWidgetItem(m_installed, {tr("Dependencies")});
    for (QTreeWidgetItem *g : {plugins, libs}) {
        QFont f = g->font(0);
        f.setBold(true);
        g->setFont(0, f);
        g->setFlags(Qt::ItemIsEnabled);
        g->setFirstColumnSpanned(true);
    }
    const bool hasBom = std::any_of(m_entries.cbegin(), m_entries.cend(), [](const Entry &e) { return e.kind == Entry::Platform; });
    int nPlugins = 0, nLibs = 0;
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &e = m_entries.at(i);
        QString name, config = e.configuration;
        switch (e.kind) {
        case Entry::Plugin: name = e.group; config = e.applyFalse ? tr("apply false") : tr("applied"); break;
        case Entry::Platform: name = e.id() + tr(" (BOM)"); break;
        case Entry::Bundle: name = e.group; break;
        case Entry::Project: name = tr("project %1").arg(e.group); break;
        case Entry::Files: name = e.notation; break;
        case Entry::Library: name = e.artifact.isEmpty() ? e.group : e.id(); break;
        }
        auto *it = new QTreeWidgetItem(e.kind == Entry::Plugin ? plugins : libs, {name, e.version, config, QString()});
        ++(e.kind == Entry::Plugin ? nPlugins : nLibs);
        it->setData(0, kIndexRole, i);
        it->setData(0, kVersionRole, e.version);
        it->setToolTip(0, QStringLiteral("%1\n%2:%3").arg(e.notation, QDir(m_root).relativeFilePath(e.file)).arg(e.line));
        if (e.version.isEmpty() && e.kind == Entry::Library && hasBom)
            it->setText(1, tr("from the BOM"));
        if (e.kind == Entry::Library || e.kind == Entry::Platform) {
            lookupVulnerabilities(e.group, e.artifact);
            showInstalledSecurity(it);
        }
    }
    plugins->setText(0, tr("Plugins (%1)").arg(nPlugins));
    libs->setText(0, tr("Dependencies (%1)").arg(nLibs));
    m_installed->expandAll();
    m_installedState->setText(m_entries.isEmpty() ? tr("%1 declares no plugins or dependencies.").arg(m_module->currentText())
                                                   : tr("Double-click a line to show it in the editor. Select several to remove them together."));
    // The versions a BOM manages, for the column and the vulnerability check.
    for (const Entry &bom : std::as_const(m_entries)) {
        if (bom.kind != Entry::Platform || bom.version.isEmpty())
            continue;
        const QString bomKey = bom.group + QLatin1Char(':') + bom.artifact + QLatin1Char(':') + bom.version;
        auto apply = [this, token, bom](const QHash<QString, QString> &managed) {
            if (token != m_installedToken)
                return;
            for (QTreeWidgetItemIterator it(m_installed); *it; ++it) {
                const QVariant i = (*it)->data(0, kIndexRole);
                if (!i.isValid())
                    continue;
                const Entry &e = m_entries.at(i.toInt());
                const QString v = managed.value(e.id());
                if (e.kind == Entry::Library && e.version.isEmpty() && !v.isEmpty()) {
                    (*it)->setText(1, v);
                    (*it)->setToolTip(1, tr("Managed by %1 %2").arg(bom.artifact, bom.version));
                    (*it)->setData(0, kVersionRole, v);
                    showInstalledSecurity(*it);
                }
            }
        };
        if (m_boms.contains(bomKey))
            apply(m_boms.value(bomKey));
        else
            m_search->bomVersions(bom.group, bom.artifact, bom.version, Repo::Unknown,
                                  [this, bomKey, apply](const QHash<QString, QString> &managed, const QString &) {
                                      m_boms.insert(bomKey, managed);
                                      apply(managed);
                                  });
    }
}

void DependencyDialog::removeSelected()
{
    QList<Entry> chosen;
    for (QTreeWidgetItem *it : m_installed->selectedItems())
        if (it->data(0, kIndexRole).isValid())
            chosen << m_entries.at(it->data(0, kIndexRole).toInt());
    if (chosen.isEmpty())
        return;
    auto same = [](const Entry &a, const Entry &b) { return a.file == b.file && a.start == b.start; };
    QList<Entry> extra;
    QStringList reasons;
    auto listed = [&](const Entry &e) {
        return std::any_of(chosen.cbegin(), chosen.cend(), [&](const Entry &c) { return same(c, e); })
               || std::any_of(extra.cbegin(), extra.cend(), [&](const Entry &x) { return same(x, e); });
    };
    auto addExtra = [&](const Entry &e, const QString &why) {
        if (listed(e))
            return;
        extra << e;
        reasons << QStringLiteral("%1 — %2").arg(e.notation, why);
    };
    auto needsPlugin = [](const Entry &e, const QString &pluginId) {
        if (e.kind != Entry::Library && e.kind != Entry::Platform)
            return false;
        if (pluginId == QLatin1String("com.google.devtools.ksp") && e.configuration.startsWith(QLatin1String("ksp")))
            return true;
        if (pluginId == QLatin1String("org.jetbrains.kotlin.kapt") && e.configuration.startsWith(QLatin1String("kapt")))
            return true;
        return DependencyRecipes::recipeFor(e.group, e.artifact).plugins.contains(pluginId);
    };
    // A plugin: the declarations that need it would break the build without it.
    for (const Entry &c : std::as_const(chosen)) {
        if (c.kind == Entry::Plugin) {
            if (!c.applyFalse)
                for (const Entry &e : std::as_const(m_entries))
                    if (needsPlugin(e, c.group))
                        addExtra(e, tr("needs the %1 plugin").arg(c.group));
            continue;
        }
        // A library: its companions (Hilt's and Room's compilers).
        for (const DependencyRecipes::Companion &comp : DependencyRecipes::recipeFor(c.group, c.artifact).companions)
            for (const Entry &e : std::as_const(m_entries))
                if (e.group == comp.group && e.artifact == comp.artifact)
                    addExtra(e, tr("comes with %1").arg(c.artifact));
    }
    // Plugins that only the removed libraries needed.
    const QList<Entry> going = chosen + extra;
    for (const Entry &c : going) {
        if (c.kind == Entry::Plugin)
            continue;
        QStringList needed = DependencyRecipes::recipeFor(c.group, c.artifact).plugins;
        if (c.configuration.startsWith(QLatin1String("ksp")))
            needed << QStringLiteral("com.google.devtools.ksp");
        for (const QString &pid : std::as_const(needed)) {
            const bool stillNeeded = std::any_of(m_entries.cbegin(), m_entries.cend(), [&](const Entry &e) { return !listed(e) && needsPlugin(e, pid); });
            if (stillNeeded)
                continue;
            for (const Entry &e : std::as_const(m_entries))
                if (e.kind == Entry::Plugin && !e.applyFalse && e.group == pid)
                    addExtra(e, tr("nothing else in the module needs it"));
        }
    }
    QStringList names;
    for (const Entry &c : std::as_const(chosen))
        names << c.notation;
    QMessageBox box(QMessageBox::Question, tr("Remove"), tr("Remove from %1:\n\n%2").arg(m_module->currentText(), names.join(QLatin1Char('\n'))),
                    QMessageBox::NoButton, this);
    box.setInformativeText(tr("Version catalog entries, version keys and root plugin declarations that nothing else uses go too."));
    QPushButton *all = nullptr, *only = nullptr;
    if (!extra.isEmpty()) {
        box.setText(box.text() + QStringLiteral("\n\n") + tr("These go with them:\n%1").arg(reasons.join(QLatin1Char('\n'))));
        all = box.addButton(tr("Remove All (%1)").arg(chosen.size() + extra.size()), QMessageBox::AcceptRole);
        only = box.addButton(tr("Only the Selected"), QMessageBox::AcceptRole);
    } else {
        only = box.addButton(tr("Remove"), QMessageBox::AcceptRole);
    }
    box.addButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != all && box.clickedButton() != only)
        return;
    QList<Entry> toRemove = chosen;
    if (all && box.clickedButton() == all)
        toRemove += extra;
    // Last first, each found again in the edited text by its notation (offsets move as lines go).
    std::sort(toRemove.begin(), toRemove.end(), [](const Entry &a, const Entry &b) { return a.file != b.file ? a.file < b.file : a.start > b.start; });
    GradleDeps::Session s(m_root);
    for (const Entry &target : std::as_const(toRemove)) {
        const QList<Entry> now = s.entries(target.file);
        int best = -1;
        for (int i = 0; i < now.size(); ++i)
            if (now.at(i).kind == target.kind && now.at(i).notation == target.notation
                && (best < 0 || qAbs(now.at(i).start - target.start) < qAbs(now.at(best).start - target.start)))
                best = i;
        QString error;
        if (best < 0 || !s.remove(now.at(best), &error)) {
            setStatus(error.isEmpty() ? tr("%1 is no longer in the file: reload the list.").arg(target.notation) : error, true);
            return;
        }
    }
    QStringList removed;
    for (const Entry &e : std::as_const(toRemove))
        removed << (e.kind == Entry::Plugin ? tr("the %1 plugin").arg(e.group) : e.artifact.isEmpty() ? e.notation : e.artifact);
    emit changesRequested(s.changes(), tr("Removed %1 from %2.").arg(removed.join(QStringLiteral(", ")), m_module->currentText()), s.summary, s.notes);
}

// --- Updates ------------------------------------------------------------------------------------------------------------

void DependencyDialog::checkUpdates()
{
    m_updates->clear();
    m_applyBtn->setEnabled(false);
    m_declared = m_script.isEmpty() ? DependencyEdit::declared(m_root) : DependencyEdit::declaredInScript(m_script, m_scriptText);
    m_lookupNext = 0;
    m_found = 0;
    m_lookupFailed = 0;
    if (m_declared.isEmpty()) {
        m_updatesState->setText(tr("No dependency with a literal version was found."));
        return;
    }
    m_checkBtn->setEnabled(false);
    m_updatesState->setText(tr("Checking %1 libraries and plugins…").arg(m_declared.size()));
    while (m_lookupBusy < kMaxParallel && m_lookupNext < m_declared.size())
        nextVersionLookup();
}

void DependencyDialog::nextVersionLookup()
{
    const int index = m_lookupNext++;
    const DependencyEdit::Declared d = m_declared.at(index);
    ++m_lookupBusy;
    auto done = [this, index](const QStringList &versions, Repo, const QString &error) {
        --m_lookupBusy;
        const DependencyEdit::Declared d = m_declared.value(index);
        const QString newest = MavenCentral::newestFor(versions, d.version);
        QString name = d.plugin ? tr("%1 (plugin)").arg(d.group) : d.group + QLatin1Char(':') + d.artifact;
        if (!d.sharedBy.isEmpty())
            name += tr(" (+%n more)", nullptr, int(d.sharedBy.size()));
        if (versions.isEmpty()) {
            ++m_lookupFailed;
            auto *it = new QTreeWidgetItem(m_updates, {name, d.version, tr("not found"), d.where});
            it->setForeground(2, theme().textMuted);
            it->setToolTip(2, error.isEmpty() ? tr("No repository QODE knows has it (a private or local repository?).") : error);
        } else if (!newest.isEmpty() && MavenCentral::compareVersions(newest, d.version) > 0) {
            ++m_found;
            auto *it = new QTreeWidgetItem(m_updates, {name, d.version, newest, d.where});
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(0, Qt::Unchecked);
            it->setData(0, kIndexRole, index);
            it->setData(0, kNewRole, newest);
            if (!d.sharedBy.isEmpty())
                it->setToolTip(0, tr("The same version is used by: %1").arg(d.sharedBy.join(QStringLiteral(", "))));
        }
        if (m_lookupNext < m_declared.size()) {
            nextVersionLookup();
            return;
        }
        if (m_lookupBusy == 0) {
            m_checkBtn->setEnabled(true);
            QString text = m_found == 0 ? tr("Everything is up to date (%1 checked).").arg(m_declared.size() - m_lookupFailed)
                                        : tr("%1 of %2 have a newer version. Tick the ones to update.").arg(m_found).arg(m_declared.size());
            if (m_lookupFailed > 0)
                text += QLatin1Char(' ') + tr("%n could not be checked.", nullptr, m_lookupFailed);
            m_updatesState->setText(text);
        }
    };
    if (d.plugin)
        m_search->pluginVersions(d.group, DependencyRecipes::plugin(d.group).repo, done);
    else
        m_search->versions(d.group, d.artifact, Repo::Unknown, done);
}
