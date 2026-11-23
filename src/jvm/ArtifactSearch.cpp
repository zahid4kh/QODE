#include "jvm/ArtifactSearch.h"

#include "app/NetworkManager.h"
#include "jvm/MavenCentral.h"
#include "platform/AppPaths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrlQuery>
#include <QXmlStreamReader>

#include <algorithm>
#include <memory>

namespace {

using Repo = DependencyRecipes::Repo;

const QString kGoogle = QStringLiteral("https://dl.google.com/dl/android/maven2/");
const QString kCentral = QStringLiteral("https://repo1.maven.org/maven2/");
const QString kJitPack = QStringLiteral("https://jitpack.io/");
const QString kPortal = QStringLiteral("https://plugins.gradle.org/m2/");
constexpr qint64 kIndexMaxAgeSecs = 3 * 24 * 3600;

// Google's Maven repository, as read from its group-index.xml files: group → (artifact, comma-separated versions).
struct GoogleIndex {
    QHash<QString, QList<QPair<QString, QString>>> groups;
    QDateTime stamp;
    bool loading = false;
    bool loadedFromDisk = false;
    QString file() const { return AppPaths::cache(QStringLiteral("maven")) + QStringLiteral("/google-index.tsv"); }
};
GoogleIndex &google()
{
    static GoogleIndex g;
    return g;
}

QString repoUrl(Repo repo)
{
    switch (repo) {
    case Repo::Google: return kGoogle;
    case Repo::MavenCentral: return kCentral;
    case Repo::JitPack: return kJitPack;
    case Repo::PluginPortal: return kPortal;
    case Repo::Unknown: break;
    }
    return kCentral;
}

QString path(const QString &group)
{
    QString p = group;
    p.replace(QLatin1Char('.'), QLatin1Char('/'));
    return p;
}

QStringList sortedNewestFirst(QStringList v)
{
    v.removeAll(QString());
    v.removeDuplicates();
    std::sort(v.begin(), v.end(), [](const QString &a, const QString &b) { return MavenCentral::compareVersions(a, b) > 0; });
    return v;
}

// Groups Google publishes. Its repository also holds old copies of others (KSP 1.5, Kotlin 1.4 builds): those are read
// from Maven Central instead.
bool googleOwned(const QString &group)
{
    for (const char *prefix : {"androidx.", "com.android.", "com.google.android.", "com.google.firebase", "com.google.gms", "com.google.mlkit",
                               "com.google.ar.", "com.google.testing.platform", "android.arch.", "com.google.ai.", "com.google.assistant."})
        if (group.startsWith(QLatin1String(prefix)) || group + QLatin1Char('.') == QLatin1String(prefix))
            return true;
    return group == QLatin1String("androidx") || group == QLatin1String("com.android");
}

// How well a group:artifact answers the query words: lower is better, -1 when a word is missing.
int rankFor(const QString &group, const QString &artifact, const QStringList &words)
{
    const QString a = artifact.toLower(), g = group.toLower();
    const QString all = g + QLatin1Char(':') + a;
    for (const QString &w : words)
        if (!all.contains(w))
            return -1;
    int r = 30;
    const QString joined = words.join(QLatin1Char('-'));
    if (a == joined || a == words.join(QString()))
        r = 0;
    else if (words.contains(a))
        r = 2;
    else if (a.startsWith(words.value(0)))
        r = 6;
    else if (g.section(QLatin1Char('.'), -1) == words.value(0))
        r = 8;
    else if (a.contains(words.value(0)))
        r = 12;
    if (g.contains(a.section(QLatin1Char('-'), 0, 0)))
        r -= 1; // the project's own group (com.google.code.gson:gson, not a fork)
    else if (r <= 2)
        r += 10; // a same-named artifact of an unrelated group (cn.example:room): a fork or a namesake
    r += int(a.count(QLatin1Char('-'))); // the main artifact before its add-ons
    return r;
}

} // namespace

// --- Vulnerability -----------------------------------------------------------------------------------------------------

bool ArtifactSearch::Vulnerability::affects(const QString &v) const
{
    if (versions.contains(v))
        return true;
    for (const QList<Event> &events : ranges) {
        bool in = false;
        for (const Event &e : events) {
            if (!e.introduced.isEmpty() && (e.introduced == QLatin1String("0") || MavenCentral::compareVersions(v, e.introduced) >= 0))
                in = true;
            if (!e.fixed.isEmpty() && MavenCentral::compareVersions(v, e.fixed) >= 0)
                in = false;
            if (!e.lastAffected.isEmpty() && MavenCentral::compareVersions(v, e.lastAffected) > 0)
                in = false;
        }
        if (in)
            return true;
    }
    return false;
}

QString ArtifactSearch::Vulnerability::fixedAfter(const QString &v) const
{
    QString best;
    for (const QList<Event> &events : ranges)
        for (const Event &e : events)
            if (!e.fixed.isEmpty() && MavenCentral::compareVersions(e.fixed, v) > 0
                && (best.isEmpty() || MavenCentral::compareVersions(e.fixed, best) < 0))
                best = e.fixed;
    return best;
}

QString ArtifactSearch::Vulnerability::label() const
{
    for (const QString &a : aliases)
        if (a.startsWith(QLatin1String("CVE-")))
            return a;
    return id;
}

QList<ArtifactSearch::Vulnerability> ArtifactSearch::parseOsv(const QByteArray &json, const QString &packageName)
{
    QList<Vulnerability> out;
    const QJsonArray vulns = QJsonDocument::fromJson(json).object().value(QStringLiteral("vulns")).toArray();
    for (const QJsonValue &vv : vulns) {
        const QJsonObject o = vv.toObject();
        if (o.contains(QStringLiteral("withdrawn")))
            continue;
        Vulnerability v;
        v.id = o.value(QStringLiteral("id")).toString();
        for (const QJsonValue &a : o.value(QStringLiteral("aliases")).toArray())
            v.aliases << a.toString();
        v.summary = o.value(QStringLiteral("summary")).toString();
        if (v.summary.isEmpty())
            v.summary = o.value(QStringLiteral("details")).toString().section(QLatin1Char('\n'), 0, 0).left(200);
        v.severity = o.value(QStringLiteral("database_specific")).toObject().value(QStringLiteral("severity")).toString();
        v.url = QStringLiteral("https://osv.dev/vulnerability/") + v.id;
        for (const QJsonValue &av : o.value(QStringLiteral("affected")).toArray()) {
            const QJsonObject a = av.toObject();
            if (a.value(QStringLiteral("package")).toObject().value(QStringLiteral("name")).toString() != packageName)
                continue;
            for (const QJsonValue &ver : a.value(QStringLiteral("versions")).toArray())
                v.versions << ver.toString();
            for (const QJsonValue &rv : a.value(QStringLiteral("ranges")).toArray()) {
                const QJsonObject r = rv.toObject();
                if (r.value(QStringLiteral("type")).toString() == QLatin1String("GIT"))
                    continue;
                QList<Vulnerability::Event> events;
                for (const QJsonValue &ev : r.value(QStringLiteral("events")).toArray()) {
                    const QJsonObject e = ev.toObject();
                    events << Vulnerability::Event{e.value(QStringLiteral("introduced")).toString(), e.value(QStringLiteral("fixed")).toString(),
                                    e.value(QStringLiteral("last_affected")).toString()};
                }
                v.ranges << events;
            }
        }
        if (!v.ranges.isEmpty() || !v.versions.isEmpty())
            out << v;
    }
    return out;
}

QStringList ArtifactSearch::parseMetadataVersions(const QByteArray &xml)
{
    QStringList out;
    QXmlStreamReader r(xml);
    while (!r.atEnd())
        if (r.readNext() == QXmlStreamReader::StartElement && r.name() == QLatin1String("version"))
            out << r.readElementText().trimmed();
    return sortedNewestFirst(out);
}

QHash<QString, QString> ArtifactSearch::parseBom(const QByteArray &pom)
{
    QHash<QString, QString> properties, out;
    QXmlStreamReader r(pom);
    QStringList stack;
    QString g, a, v;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (t == QXmlStreamReader::StartElement) {
            stack << r.name().toString();
            if (stack.size() == 3 && stack.at(1) == QLatin1String("properties")) {
                properties.insert(r.name().toString(), r.readElementText().trimmed());
                stack.removeLast();
            } else if (stack.size() >= 2 && stack.last() == QLatin1String("dependency")) {
                g.clear();
                a.clear();
                v.clear();
            } else if (stack.size() >= 2 && stack.at(stack.size() - 2) == QLatin1String("dependency")) {
                const QString text = r.readElementText().trimmed();
                if (stack.last() == QLatin1String("groupId"))
                    g = text;
                else if (stack.last() == QLatin1String("artifactId"))
                    a = text;
                else if (stack.last() == QLatin1String("version"))
                    v = text;
                stack.removeLast();
            }
        } else if (t == QXmlStreamReader::EndElement) {
            if (!stack.isEmpty() && stack.last() == QLatin1String("dependency") && stack.contains(QLatin1String("dependencyManagement"))
                && !g.isEmpty() && !a.isEmpty())
                out.insert(g + QLatin1Char(':') + a, v);
            if (!stack.isEmpty())
                stack.removeLast();
        }
    }
    static const QRegularExpression prop(QStringLiteral(R"(\$\{([^}]+)\})"));
    for (auto it = out.begin(); it != out.end(); ++it)
        for (int i = 0; i < 3 && it.value().contains(QLatin1String("${")); ++i) {
            const QRegularExpressionMatch m = prop.match(it.value());
            const QString name = m.captured(1);
            it.value().replace(m.capturedStart(), m.capturedLength(),
                               name == QLatin1String("project.version") ? properties.value(QStringLiteral("version")) : properties.value(name));
        }
    return out;
}

// --- ArtifactSearch -----------------------------------------------------------------------------------------------------

ArtifactSearch::ArtifactSearch(QObject *parent)
    : QObject(parent)
    , m_net(new NetworkManager(this))
    , m_central(new MavenCentral(this))
{
    loadGoogleIndex();
}

QNetworkReply *ArtifactSearch::get(const QUrl &url, int timeoutMs)
{
    QNetworkRequest r(url);
    r.setTransferTimeout(timeoutMs);
    r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QODE/%1").arg(QStringLiteral(QODE_VERSION)));
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    return m_net->get(r);
}

void ArtifactSearch::loadGoogleIndex()
{
    GoogleIndex &g = google();
    if (g.loadedFromDisk || !g.groups.isEmpty())
        return;
    g.loadedFromDisk = true;
    QFile f(g.file());
    if (!f.open(QIODevice::ReadOnly))
        return;
    g.stamp = QFileInfo(f).lastModified();
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray &line : lines) {
        const QList<QByteArray> parts = line.split('\t');
        if (parts.size() == 3)
            g.groups[QString::fromUtf8(parts.at(0))] << qMakePair(QString::fromUtf8(parts.at(1)), QString::fromUtf8(parts.at(2)));
    }
}

bool ArtifactSearch::googleIndexReady() const
{
    return !google().groups.isEmpty();
}

void ArtifactSearch::prepareGoogleIndex()
{
    GoogleIndex &g = google();
    if (g.loading || (!g.groups.isEmpty() && g.stamp.isValid() && g.stamp.secsTo(QDateTime::currentDateTime()) < kIndexMaxAgeSecs))
        return;
    g.loading = true;
    QNetworkReply *reply = get(QUrl(kGoogle + QStringLiteral("master-index.xml")));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            google().loading = false;
            return;
        }
        QStringList groups;
        QXmlStreamReader r(reply->readAll());
        int depth = 0;
        while (!r.atEnd()) {
            const auto t = r.readNext();
            if (t == QXmlStreamReader::StartElement && ++depth == 2)
                groups << r.name().toString();
            else if (t == QXmlStreamReader::EndElement)
                --depth;
        }
        fetchGoogleGroups(groups);
    });
}

void ArtifactSearch::fetchGoogleGroups(const QStringList &groups)
{
    struct State {
        QStringList pending;
        int busy = 0, failed = 0;
        QHash<QString, QList<QPair<QString, QString>>> result;
    };
    auto st = std::make_shared<State>();
    st->pending = groups;
    auto next = std::make_shared<std::function<void()>>();
    QPointer<ArtifactSearch> self(this);
    *next = [self, st, next] {
        if (!self)
            return;
        while (st->busy < 6 && !st->pending.isEmpty()) {
            const QString group = st->pending.takeFirst();
            ++st->busy;
            QNetworkReply *reply = self->get(QUrl(kGoogle + path(group) + QStringLiteral("/group-index.xml")));
            connect(reply, &QNetworkReply::finished, self, [self, st, next, reply, group] {
                reply->deleteLater();
                --st->busy;
                if (reply->error() == QNetworkReply::NoError) {
                    QXmlStreamReader r(reply->readAll());
                    int depth = 0;
                    while (!r.atEnd()) {
                        const auto t = r.readNext();
                        if (t == QXmlStreamReader::StartElement && ++depth == 2)
                            st->result[group] << qMakePair(r.name().toString(), r.attributes().value(QStringLiteral("versions")).toString());
                        else if (t == QXmlStreamReader::EndElement)
                            --depth;
                    }
                } else {
                    ++st->failed;
                }
                if (!st->pending.isEmpty()) {
                    (*next)();
                    return;
                }
                if (st->busy > 0)
                    return;
                *next = {}; // breaks the closure's reference to itself
                GoogleIndex &g = google();
                g.loading = false;
                if (st->result.isEmpty() || st->failed > st->result.size() / 4)
                    return; // offline or mostly failed: keep what there was
                g.groups = st->result;
                g.stamp = QDateTime::currentDateTime();
                QSaveFile f(g.file());
                QDir().mkpath(QFileInfo(g.file()).absolutePath());
                if (f.open(QIODevice::WriteOnly)) {
                    for (auto it = g.groups.constBegin(); it != g.groups.constEnd(); ++it)
                        for (const auto &a : it.value())
                            f.write((it.key() + QLatin1Char('\t') + a.first + QLatin1Char('\t') + a.second + QLatin1Char('\n')).toUtf8());
                    f.commit();
                }
                if (self)
                    emit self->googleIndexChanged();
            });
        }
    };
    (*next)();
}

ArtifactSearch::Repo ArtifactSearch::guessRepo(const QString &group) const
{
    if (googleOwned(group))
        return Repo::Google;
    if (group.startsWith(QLatin1String("com.github.")))
        return Repo::JitPack;
    return Repo::MavenCentral;
}

void ArtifactSearch::searchGoogle(const QStringList &words, const std::function<void(const QList<Hit> &)> &done)
{
    QList<Hit> out;
    const GoogleIndex &g = google();
    for (auto it = g.groups.constBegin(); it != g.groups.constEnd(); ++it) {
        if (!googleOwned(it.key()))
            continue;
        for (const auto &a : it.value()) {
            const bool marker = a.first.endsWith(QLatin1String(".gradle.plugin"));
            if (!marker && DependencyRecipes::isPlatformVariant(a.first) && !words.contains(a.first.section(QLatin1Char('-'), -1)))
                continue;
            const int r = rankFor(it.key(), a.first, words);
            if (r < 0)
                continue;
            Hit h;
            h.group = it.key();
            h.artifact = a.first;
            h.repo = Repo::Google;
            h.rank = r;
            h.latest = MavenCentral::newestFor(sortedNewestFirst(a.second.split(QLatin1Char(','))));
            if (marker)
                h.pluginId = a.first.chopped(14);
            out << h;
        }
    }
    done(out);
}

void ArtifactSearch::searchJitPack(const QString &query, const std::function<void(const QList<Hit> &)> &done)
{
    // owner/repo, a GitHub URL, or com.github.Owner:Repo → the repository's JitPack metadata.
    static const QRegularExpression ownerRepo(QStringLiteral(R"(^(?:https?://)?(?:www\.)?(?:github\.com/)?([\w.\-]+)/([\w.\-]+?)(?:\.git)?/?$)"));
    static const QRegularExpression coordinate(QStringLiteral(R"(^com\.github\.([\w.\-]+):([\w.\-]+)(?::.*)?$)"));
    QString owner, repo;
    if (const QRegularExpressionMatch m = coordinate.match(query); m.hasMatch()) {
        owner = m.captured(1);
        repo = m.captured(2);
    } else if (const QRegularExpressionMatch m = ownerRepo.match(query); m.hasMatch() && !query.contains(QLatin1Char(' '))) {
        owner = m.captured(1);
        repo = m.captured(2);
    }
    auto probe = [this](const QList<QPair<QString, QString>> &repos, int baseRank, const std::function<void(const QList<Hit> &)> &cb) {
        if (repos.isEmpty()) {
            cb({});
            return;
        }
        auto hits = std::make_shared<QList<Hit>>();
        auto left = std::make_shared<int>(int(repos.size()));
        for (int i = 0; i < repos.size(); ++i) {
            const QString group = QStringLiteral("com.github.") + repos.at(i).first, artifact = repos.at(i).second;
            QNetworkReply *reply = get(QUrl(kJitPack + path(group) + QLatin1Char('/') + artifact + QStringLiteral("/maven-metadata.xml")), 15000);
            connect(reply, &QNetworkReply::finished, this, [reply, hits, left, cb, group, artifact, baseRank, i] {
                reply->deleteLater();
                if (reply->error() == QNetworkReply::NoError) {
                    const QStringList v = parseMetadataVersions(reply->readAll());
                    if (!v.isEmpty()) {
                        Hit h;
                        h.group = group;
                        h.artifact = artifact;
                        h.repo = Repo::JitPack;
                        h.latest = MavenCentral::newestFor(v);
                        h.rank = baseRank + i;
                        *hits << h;
                    }
                }
                if (--*left == 0)
                    cb(*hits);
            });
        }
    };
    if (!owner.isEmpty()) {
        probe({{owner, repo}}, 0, done);
        return;
    }
    if (query.contains(QLatin1Char(':')) || query.trimmed().size() < 3) {
        done({});
        return;
    }
    // A name: GitHub's repository search, the first few Kotlin / Java repositories that JitPack has built.
    QUrl url(QStringLiteral("https://api.github.com/search/repositories"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("q"), query + QStringLiteral(" language:kotlin language:java"));
    q.addQueryItem(QStringLiteral("per_page"), QStringLiteral("4"));
    url.setQuery(q);
    QNetworkReply *reply = get(url, 8000);
    connect(reply, &QNetworkReply::finished, this, [reply, probe, done] {
        reply->deleteLater();
        QList<QPair<QString, QString>> repos;
        if (reply->error() == QNetworkReply::NoError)
            for (const QJsonValue &v : QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("items")).toArray()) {
                const QString full = v.toObject().value(QStringLiteral("full_name")).toString();
                if (full.contains(QLatin1Char('/')))
                    repos << qMakePair(full.section(QLatin1Char('/'), 0, 0), full.section(QLatin1Char('/'), 1));
            }
        probe(repos, 40, done);
    });
}

void ArtifactSearch::searchPortal(const QStringList &words, const std::function<void(const QList<Hit> &)> &done)
{
    QList<Hit> out;
    // Well-known plugins first: matched on their id, keywords and description.
    for (const DependencyRecipes::Plugin &p : DependencyRecipes::knownPlugins()) {
        const QString hay = (p.id + QLatin1Char(' ') + p.keywords + QLatin1Char(' ') + p.description).toLower();
        bool all = true;
        for (const QString &w : words)
            all = all && hay.contains(w);
        if (!all)
            continue;
        Hit h;
        h.pluginId = p.id;
        h.group = p.id;
        h.artifact = p.id + QStringLiteral(".gradle.plugin");
        h.repo = p.repo;
        h.description = p.description;
        const bool exact = p.alias == words.join(QLatin1Char('-')) || p.id.section(QLatin1Char('.'), -1) == words.value(0)
                           || p.keywords.section(QLatin1Char(' '), 0, 0) == words.value(0);
        h.rank = exact ? -15 : 10;
        out << h;
    }
    QUrl url(QStringLiteral("https://plugins.gradle.org/search"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("term"), words.join(QLatin1Char(' ')));
    url.setQuery(q);
    QNetworkReply *reply = get(url, 8000);
    connect(reply, &QNetworkReply::finished, this, [reply, out, done, words]() mutable {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::NoError) {
            const QString html = QString::fromUtf8(reply->readAll());
            static const QRegularExpression link(QStringLiteral(R"re(href="/plugin/([\w.\-]+)")re"));
            QSet<QString> seen;
            for (const Hit &h : std::as_const(out))
                seen.insert(h.pluginId);
            int n = 0;
            for (QRegularExpressionMatchIterator it = link.globalMatch(html); it.hasNext() && n < 6;) {
                const QString id = it.next().captured(1);
                if (seen.contains(id))
                    continue;
                seen.insert(id);
                bool any = false;
                for (const QString &w : words)
                    any = any || id.toLower().contains(w);
                if (!any)
                    continue;
                Hit h;
                h.pluginId = id;
                h.group = id;
                h.artifact = id + QStringLiteral(".gradle.plugin");
                h.repo = Repo::PluginPortal;
                h.rank = 35 + n++;
                out << h;
            }
        }
        done(out);
    });
}

void ArtifactSearch::search(const QString &queryIn, std::function<void(const QList<Hit> &, bool, const QString &)> progress)
{
    const QString query = queryIn.trimmed();
    QStringList words = query.toLower().split(QRegularExpression(QStringLiteral(R"([\s:/]+)")), Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        progress({}, true, QString());
        return;
    }
    struct State {
        QHash<QString, Hit> hits;
        int left = 4;
        QStringList notes;
    };
    auto st = std::make_shared<State>();
    auto merge = [st, progress](const QList<Hit> &list, const QString &note) {
        for (const Hit &h : list) {
            auto it = st->hits.find(h.key());
            if (it == st->hits.end())
                st->hits.insert(h.key(), h);
            else {
                it->rank = qMin(it->rank, h.rank);
                if (it->latest.isEmpty())
                    it->latest = h.latest;
                if (it->description.isEmpty())
                    it->description = h.description;
                if (it->repo == Repo::Unknown)
                    it->repo = h.repo;
            }
        }
        for (Hit &h : st->hits) // a well-known plugin is read from the repository QODE knows has it
            if (h.isPlugin())
                for (const DependencyRecipes::Plugin &p : DependencyRecipes::knownPlugins())
                    if (p.id == h.pluginId) {
                        h.repo = p.repo;
                        if (h.description.isEmpty())
                            h.description = p.description;
                    }
        if (!note.isEmpty())
            st->notes << note;
        QList<Hit> sorted = st->hits.values();
        std::stable_sort(sorted.begin(), sorted.end(), [](const Hit &a, const Hit &b) {
            return a.rank != b.rank ? a.rank < b.rank : a.title() < b.title();
        });
        if (sorted.size() > 60)
            sorted = sorted.mid(0, 60);
        --st->left;
        progress(sorted, st->left == 0, st->notes.join(QLatin1Char(' ')));
    };
    // Well-known libraries first.
    {
        QList<Hit> popular;
        int n = 0;
        for (const DependencyRecipes::Popular &p : DependencyRecipes::popularLibraries()) {
            const QString hay = (p.group + QLatin1Char(':') + p.artifact + QLatin1Char(' ') + p.keywords).toLower();
            if (!std::all_of(words.cbegin(), words.cend(), [&hay](const QString &w) { return hay.contains(w); }))
                continue;
            Hit h;
            h.group = p.group;
            h.artifact = p.artifact;
            h.description = p.description;
            h.repo = guessRepo(p.group);
            // The library named exactly like the query first (gson before Retrofit's Gson converter).
            const bool exact = words.join(QLatin1Char('-')) == p.artifact.toLower() || p.keywords.section(QLatin1Char(' '), 0, 0) == words.join(QLatin1Char(' '));
            h.rank = (exact ? -40 : -20) + n++;
            for (const auto &a : google().groups.value(p.group))
                if (a.first == p.artifact)
                    h.latest = MavenCentral::newestFor(sortedNewestFirst(a.second.split(QLatin1Char(','))));
            popular << h;
        }
        ++st->left;
        merge(popular, QString());
    }
    // Google's repository (from the index).
    if (googleIndexReady())
        searchGoogle(words, [merge](const QList<Hit> &h) { merge(h, QString()); });
    else
        merge({}, tr("Google's Maven index is still being read: Android libraries show up in a moment."));
    // Maven Central.
    m_central->search(query, [merge, words](const QList<MavenCentral::Artifact> &list, const QString &error) {
        QList<Hit> hits;
        for (const MavenCentral::Artifact &a : list) {
            const bool marker = a.artifact.endsWith(QLatin1String(".gradle.plugin"));
            if (!marker && DependencyRecipes::isPlatformVariant(a.artifact))
                continue;
            Hit h;
            h.group = a.group;
            h.artifact = a.artifact;
            h.latest = a.latest;
            h.repo = Repo::MavenCentral;
            const int r = rankFor(a.group, a.artifact, words);
            h.rank = r < 0 ? 50 : r + 1; // after Google's at the same match (the Android libraries), before loose matches
            if (marker)
                h.pluginId = a.artifact.chopped(14);
            hits << h;
        }
        merge(hits, error.isEmpty() ? QString() : tr("Maven Central: %1.").arg(error));
    });
    searchJitPack(query, [merge](const QList<Hit> &h) { merge(h, QString()); });
    searchPortal(words, [merge](const QList<Hit> &h) { merge(h, QString()); });
}

void ArtifactSearch::fetchVersionsFrom(QList<Repo> order, const QString &group, const QString &artifact,
                                       std::function<void(const QStringList &, Repo, const QString &)> done, const QString &firstError)
{
    if (order.isEmpty()) {
        done({}, Repo::Unknown, firstError.isEmpty() ? tr("not found in any repository") : firstError);
        return;
    }
    const Repo repo = order.takeFirst();
    QUrl url;
    if (repo == Repo::Google)
        url = QUrl(kGoogle + path(group) + QStringLiteral("/group-index.xml")); // always current, unlike the cached index
    else
        url = QUrl(repoUrl(repo) + path(group) + QLatin1Char('/') + artifact + QStringLiteral("/maven-metadata.xml"));
    QNetworkReply *reply = get(url, 15000);
    connect(reply, &QNetworkReply::finished, this, [this, reply, repo, order, group, artifact, done, firstError] {
        reply->deleteLater();
        QStringList versions;
        QString error;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::NoError) {
            const QByteArray body = reply->readAll();
            if (repo == Repo::Google) {
                QXmlStreamReader r(body);
                while (!r.atEnd())
                    if (r.readNext() == QXmlStreamReader::StartElement && r.name() == artifact)
                        versions = sortedNewestFirst(r.attributes().value(QStringLiteral("versions")).toString().split(QLatin1Char(',')));
            } else {
                versions = parseMetadataVersions(body);
            }
        } else if (status != 404) {
            error = status > 0 ? tr("%1 answered HTTP %2").arg(DependencyRecipes::repoName(repo)).arg(status) : reply->errorString();
        }
        if (!versions.isEmpty()) {
            done(versions, repo, QString());
            return;
        }
        fetchVersionsFrom(order, group, artifact, done, firstError.isEmpty() ? error : firstError);
    });
}

void ArtifactSearch::versions(const QString &group, const QString &artifact, Repo hint,
                              std::function<void(const QStringList &, Repo, const QString &)> done)
{
    QList<Repo> order;
    if (hint != Repo::Unknown)
        order << hint;
    const Repo guess = guessRepo(group);
    if (!order.contains(guess))
        order << guess;
    for (Repo r : {Repo::MavenCentral, Repo::Google})
        if (!order.contains(r))
            order << r;
    if (group.startsWith(QLatin1String("com.github.")) && !order.contains(Repo::JitPack))
        order << Repo::JitPack;
    if (artifact.endsWith(QLatin1String(".gradle.plugin")) && !order.contains(Repo::PluginPortal))
        order << Repo::PluginPortal;
    fetchVersionsFrom(order, group, artifact, std::move(done));
}

void ArtifactSearch::pluginVersions(const QString &id, Repo hint, std::function<void(const QStringList &, Repo, const QString &)> done)
{
    QList<Repo> order;
    if (hint == Repo::Google)
        order << Repo::Google;
    order << Repo::PluginPortal;
    if (!order.contains(Repo::Google))
        order << Repo::Google;
    order << Repo::MavenCentral;
    fetchVersionsFrom(order, id, id + QStringLiteral(".gradle.plugin"), std::move(done));
}

void ArtifactSearch::vulnerabilities(const QString &group, const QString &artifact,
                                     std::function<void(const QList<Vulnerability> &, const QString &)> done)
{
    QNetworkRequest r(QUrl(QStringLiteral("https://api.osv.dev/v1/query")));
    r.setTransferTimeout(20000);
    r.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QODE/%1").arg(QStringLiteral(QODE_VERSION)));
    const QString name = group + QLatin1Char(':') + artifact;
    const QJsonObject body{{QStringLiteral("package"), QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("ecosystem"), QStringLiteral("Maven")}}}};
    QNetworkReply *reply = m_net->post(r, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [reply, done, name] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            done({}, reply->errorString());
            return;
        }
        done(parseOsv(reply->readAll(), name), QString());
    });
}

void ArtifactSearch::bomVersions(const QString &group, const QString &artifact, const QString &version, Repo hint,
                                 std::function<void(const QHash<QString, QString> &, const QString &)> done)
{
    QList<Repo> order{hint == Repo::Unknown ? guessRepo(group) : hint};
    for (Repo r : {Repo::MavenCentral, Repo::Google})
        if (!order.contains(r))
            order << r;
    auto attempt = std::make_shared<std::function<void(QList<Repo>)>>();
    QPointer<ArtifactSearch> self(this);
    *attempt = [self, attempt, group, artifact, version, done](QList<Repo> left) {
        if (!self)
            return;
        if (left.isEmpty()) {
            done({}, tr("the BOM's pom was not found"));
            return;
        }
        const Repo repo = left.takeFirst();
        const QUrl url(repoUrl(repo) + path(group) + QStringLiteral("/%1/%2/%1-%2.pom").arg(artifact, version));
        QNetworkReply *reply = self->get(url, 15000);
        connect(reply, &QNetworkReply::finished, self, [reply, attempt, left, done] {
            reply->deleteLater();
            if (reply->error() == QNetworkReply::NoError) {
                const QHash<QString, QString> map = parseBom(reply->readAll());
                if (!map.isEmpty()) {
                    *attempt = {};
                    done(map, QString());
                    return;
                }
            }
            if (left.isEmpty()) {
                *attempt = {};
                done({}, tr("the BOM's pom was not found"));
                return;
            }
            (*attempt)(left);
        });
    };
    (*attempt)(order);
}
