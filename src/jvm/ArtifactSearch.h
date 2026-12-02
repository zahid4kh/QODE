#pragma once

#include "jvm/DependencyRecipes.h"

#include <QHash>
#include <QObject>
#include <QStringList>

#include <functional>

class MavenCentral;
class QNetworkAccessManager;
class QNetworkReply;
class QUrl;

// The online half of the dependency manager. Finds libraries and Gradle plugins across the repositories an Android or
// JVM build uses: Maven Central (its search API), Google's Maven repository (no search API: QODE keeps an index of its
// group-index.xml files in the cache folder, refreshed every three days), JitPack (owner/repo, a GitHub URL or
// com.github.Owner:Repo, plus a GitHub repository search) and the Gradle Plugin Portal; reads the versions of one
// artifact or plugin from the repository that has it, the managed versions of a BOM, and known vulnerabilities from
// OSV (osv.dev, the GitHub advisory database and others).
class ArtifactSearch : public QObject
{
    Q_OBJECT
public:
    using Repo = DependencyRecipes::Repo;

    struct Hit {
        QString group, artifact; // a plugin: its id in `pluginId`, the marker artifact in group / artifact
        QString pluginId;
        QString latest;
        Repo repo = Repo::Unknown;
        QString description;
        int rank = 100;          // lower first
        bool isPlugin() const { return !pluginId.isEmpty(); }
        QString key() const { return isPlugin() ? QStringLiteral("plugin:") + pluginId : group + QLatin1Char(':') + artifact; }
        QString title() const { return isPlugin() ? pluginId : group + QLatin1Char(':') + artifact; }
    };

    struct Vulnerability {
        QString id;              // GHSA-… / CVE-…
        QStringList aliases;
        QString summary, severity, url;
        struct Event { QString introduced, fixed, lastAffected; };
        QList<QList<Event>> ranges; // per affected range, its events in order
        QStringList versions;    // versions listed as affected
        bool affects(const QString &version) const;
        QString fixedAfter(const QString &version) const; // the first fixed version above it, "" when none is known
        QString label() const;   // "CVE-2021-0341" when there is one, else the id
    };

    explicit ArtifactSearch(QObject *parent = nullptr);

    // Results arrive in steps (each repository as it answers); `done` is true on the last call.
    void search(const QString &query, std::function<void(const QList<Hit> &hits, bool done, const QString &note)> progress);
    void versions(const QString &group, const QString &artifact, Repo hint,
                  std::function<void(const QStringList &newestFirst, Repo found, const QString &error)> done);
    void pluginVersions(const QString &id, Repo hint, std::function<void(const QStringList &newestFirst, Repo found, const QString &error)> done);
    // Every published advisory of the Maven package; filter with Vulnerability::affects.
    void vulnerabilities(const QString &group, const QString &artifact,
                         std::function<void(const QList<Vulnerability> &, const QString &error)> done);
    // The versions a BOM (platform) manages: "group:artifact" → version.
    void bomVersions(const QString &group, const QString &artifact, const QString &version, Repo hint,
                     std::function<void(const QHash<QString, QString> &, const QString &error)> done);

    // Starts reading Google's index when the cached copy is missing or old (search reads group names meanwhile).
    void prepareGoogleIndex();
    bool googleIndexReady() const;
    Repo guessRepo(const QString &group) const;

    // Pure helpers (tests).
    static QList<Vulnerability> parseOsv(const QByteArray &json, const QString &packageName);
    static QStringList parseMetadataVersions(const QByteArray &xml);
    static QHash<QString, QString> parseBom(const QByteArray &pom);

signals:
    void googleIndexChanged();

private:
    struct Source;
    void searchGoogle(const QStringList &words, const std::function<void(const QList<Hit> &)> &done);
    void searchJitPack(const QString &query, const std::function<void(const QList<Hit> &)> &done);
    void searchPortal(const QStringList &words, const std::function<void(const QList<Hit> &)> &done);
    void fetchVersionsFrom(QList<Repo> order, const QString &group, const QString &artifact,
                           std::function<void(const QStringList &, Repo, const QString &)> done, const QString &firstError = QString());
    QNetworkReply *get(const QUrl &url, int timeoutMs = 20000);
    void loadGoogleIndex();
    void fetchGoogleGroups(const QStringList &groups);

    QNetworkAccessManager *m_net;
    MavenCentral *m_central;
};
