#include "CodeIndex.h"
#include "platform/Platform.h"
#include "app/NetworkManager.h"

#include "agent/AgentToolHelpers.h"
#include "ai/AiEnv.h"
#include "ai/ClaudeClient.h"
#include "ai/GeminiClient.h"
#include "settings/SettingsManager.h"
#include "editor/TextEncoding.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <memory>

using namespace agent::codeindex;

namespace {

constexpr qint64 kMaxFileBytes = 512 * 1024;
constexpr int kMaxFiles = 40000;
constexpr int kMaxVectors = 60000;   // a cap on what one project can send for embedding
constexpr int kBatch = 100;          // batchEmbedContents takes up to 100 requests
constexpr int kBatchCharsMax = 160000; // ~40k tokens
constexpr int kBatchCharsMin = 6000;
constexpr int kBatchCharsStart = 60000; // the free tier allows about 30k tokens a minute: start low, grow while it works
constexpr int kDims = 768;
constexpr int kRanked = 40;          // candidates each ranking contributes to the fusion
constexpr int kFusionK = 60;         // reciprocal rank fusion constant
constexpr quint32 kMagic = 0x51434958; // "QCIX"
constexpr quint32 kVersion = 1;
const char kModel[] = "gemini-embedding-2";
const char kRerankModel[] = "claude-haiku-5-5";
constexpr int kRerankCandidates = 30; // keyword matches Claude reorders, at most 3 per file
constexpr int kRerankLines = 12;      // lines of each section it reads
constexpr double kRelatedWeight = 0.4;

QString endpoint(const char *method)
{
    return QStringLiteral("https://generativelanguage.googleapis.com/v1beta/models/%1:%2").arg(QLatin1String(kModel), QLatin1String(method));
}

QJsonObject embedRequest(const QString &text)
{
    return QJsonObject{{"model", QStringLiteral("models/%1").arg(QLatin1String(kModel))},
                       {"content", QJsonObject{{"parts", QJsonArray{QJsonObject{{"text", text}}}}}},
                       {"outputDimensionality", kDims}};
}

bool inScope(const QString &rel, const QString &scope)
{
    return scope.isEmpty() || rel == scope || rel.startsWith(scope + QLatin1Char('/'));
}

QStringList linesOf(const QString &text)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    return lines;
}

// A declared name as the query might spell it: the last part of a qualified name, lowercased, without underscores.
QString plainName(QString name)
{
    for (const QLatin1String sep : {QLatin1String("::"), QLatin1String(".")})
        if (name.contains(sep))
            name = name.section(sep, -1);
    return name.toLower().remove(QLatin1Char('_'));
}

// How close together the query's words stand in a section: the share of neighbouring query terms (in the query's order)
// found within three terms of each other. 0 for a one-word query.
double proximity(const QStringList &lines, int start, int end, const QStringList &queryTerms)
{
    if (queryTerms.size() < 2)
        return 0;
    QHash<QString, QVector<int>> at;
    int pos = 0;
    for (int i = start - 1; i < end && i < lines.size(); ++i)
        for (const QString &t : terms(lines.at(i).left(400))) {
            if (queryTerms.contains(t))
                at[t].append(pos);
            ++pos;
        }
    int near = 0;
    for (int q = 0; q + 1 < queryTerms.size(); ++q) {
        const QVector<int> a = at.value(queryTerms.at(q)), b = at.value(queryTerms.at(q + 1));
        bool found = false;
        for (int x : a) {
            for (int y : b)
                if (std::abs(x - y) <= 3) {
                    found = true;
                    break;
                }
            if (found)
                break;
        }
        near += found;
    }
    return double(near) / (queryTerms.size() - 1);
}

struct JobTask {
    QString rel;
    qint64 mtime = -1, size = -1;
    bool force = false;
};
struct JobResult {
    QString rel;
    bool exists = true;
    CodeIndex::FileData data;
};

} // namespace

CodeIndex::CodeIndex(QObject *parent)
    : QObject(parent)
    , m_net(new NetworkManager(this))
    , m_pumpTimer(new QTimer(this))
    , m_saveTimer(new QTimer(this))
{
    m_pumpTimer->setSingleShot(true);
    connect(m_pumpTimer, &QTimer::timeout, this, &CodeIndex::pump);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(8000);
    connect(m_saveTimer, &QTimer::timeout, this, &CodeIndex::saveVectors);
}

CodeIndex::~CodeIndex()
{
    ++m_generation;
    if (m_reply)
        m_reply->abort();
    if (m_thread) {
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }
    saveVectors();
}

// --- files ----------------------------------------------------------------------------------------------------------

void CodeIndex::indexText(const QString &rel, const QString &text, FileData *out)
{
    out->sections.clear();
    const QStringList lines = linesOf(text);
    if (lines.isEmpty() || text.size() / lines.size() > 400) // minified or generated
        return;
    const QStringList pathTerms = terms(rel);
    const QVector<Section> sections = split(lines, isProse(rel));
    out->sections.reserve(sections.size());
    for (const Section &s : sections) {
        QHash<quint32, int> counts;
        QString body;
        for (int i = s.start - 1; i < s.end; ++i) {
            body += lines.at(i).left(400);
            body += QLatin1Char('\n');
        }
        for (const QString &t : terms(body))
            counts[termHash(t)] += 1;
        for (const QString &t : terms(s.symbols.join(QLatin1Char(' '))))
            counts[termHash(t)] += 3; // what the section declares says most about it
        for (const QString &t : pathTerms)
            counts[termHash(t)] += 2;
        Entry e;
        e.section = s;
        e.terms.reserve(counts.size());
        for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
            e.terms.append((quint64(it.key()) << 32) | quint32(qMin(it.value(), 0xffff)));
            e.length += it.value();
        }
        std::sort(e.terms.begin(), e.terms.end());
        e.key = keyOf(embedText(rel, s, lines));
        out->sections.append(e);
    }
}

bool CodeIndex::indexFile(const QString &root, const QString &rel, FileData *out)
{
    const QFileInfo fi(root + QLatin1Char('/') + rel);
    if (!fi.isFile())
        return false;
    out->mtime = fi.lastModified().toMSecsSinceEpoch();
    out->size = fi.size();
    out->sections.clear();
    if (fi.size() > kMaxFileBytes || fi.size() == 0)
        return true;
    QFile f(fi.filePath());
    if (!f.open(QIODevice::ReadOnly))
        return true;
    const QByteArray data = f.readAll();
    if (data.left(8000).contains('\0'))
        return true;
    QString text = QString::fromUtf8(data);
    text.remove(QLatin1Char('\r'));
    indexText(rel, text, out);
    return true;
}

void CodeIndex::setProject(const QString &root, const QString &cacheFile)
{
    if (root == m_root && cacheFile == m_cacheFile)
        return;
    saveVectors();
    if (m_reply)
        m_reply->abort();
    ++m_generation; // a running job's result is dropped
    m_root = root;
    m_cacheFile = cacheFile;
    m_wanted.clear();
    m_wantedSet.clear();
    m_files.clear();
    m_df.clear();
    m_totalLength = 0;
    m_sectionCount = 0;
    m_fullPass = false;
    m_forced.clear();
    m_vectors.clear();
    m_skip.clear();
    m_queryCache.clear();
    m_rerankCache.clear();
    m_rerankError.clear();
    m_rerankBlocked = false;
    m_rerankPauseUntil = 0;
    m_error.clear();
    m_blocked = false;
    m_vectorsDirty = false;
    m_batchChars = kBatchCharsStart;
    m_gapMs = 700;
    const QJsonObject options = root.isEmpty() ? QJsonObject() : SettingsManager::instance().codeIndexOptions();
    m_paused = options.value(QStringLiteral("paused")).toBool();
    m_embedOnly.clear();
    for (const QJsonValue &v : options.value(QStringLiteral("embedOnly")).toArray())
        if (!v.toString().isEmpty())
            m_embedOnly << v.toString();
    loadVectors();
    emit statusChanged();
}

void CodeIndex::setFiles(const QStringList &absolute)
{
    if (m_root.isEmpty())
        return;
    const QDir dir(m_root);
    QStringList wanted;
    for (const QString &abs : absolute) {
        const QString rel = dir.relativeFilePath(abs);
        if (!rel.startsWith(QLatin1String("..")) && indexableName(rel))
            wanted << rel;
        if (wanted.size() >= kMaxFiles)
            break;
    }
    if (wanted.isEmpty() && absolute.isEmpty())
        return; // the file index is still scanning
    m_wanted = wanted;
    m_wantedSet = QSet<QString>(wanted.cbegin(), wanted.cend());
    const QStringList known = m_files.keys();
    for (const QString &rel : known)
        if (!m_wantedSet.contains(rel))
            dropFile(rel);
    startJob();
}

void CodeIndex::fileChanged(const QString &absolute)
{
    if (m_root.isEmpty())
        return;
    const QString rel = QDir(m_root).relativeFilePath(absolute);
    if (rel.startsWith(QLatin1String("..")) || !indexableName(rel))
        return;
    if (!m_wantedSet.contains(rel)) { // a new file the file index has not picked up yet
        m_wanted << rel;
        m_wantedSet.insert(rel);
    }
    m_forced.insert(rel);
    startJob();
}

void CodeIndex::rebuild()
{
    const QStringList known = m_files.keys();
    for (const QString &rel : known)
        dropFile(rel);
    m_fullPass = false;
    m_skip.clear();
    m_error.clear();
    m_blocked = false;
    startJob();
    emit statusChanged();
}

void CodeIndex::startJob()
{
    if (m_root.isEmpty())
        return;
    if (m_thread) {
        m_again = true;
        return;
    }
    QVector<JobTask> tasks;
    tasks.reserve(m_wanted.size());
    for (const QString &rel : std::as_const(m_wanted)) {
        JobTask t;
        t.rel = rel;
        const auto it = m_files.constFind(rel);
        if (it != m_files.cend()) {
            t.mtime = it->mtime;
            t.size = it->size;
        }
        t.force = m_forced.contains(rel);
        tasks.append(t);
    }
    m_forced.clear();
    const QString root = m_root;
    const int gen = m_generation;
    auto results = std::make_shared<QVector<JobResult>>();
    m_thread = QThread::create([root, tasks, results] {
        for (const JobTask &t : tasks) {
            const QFileInfo fi(root + QLatin1Char('/') + t.rel);
            if (!t.force && fi.isFile() && fi.lastModified().toMSecsSinceEpoch() == t.mtime && fi.size() == t.size)
                continue;
            JobResult r;
            r.rel = t.rel;
            r.exists = indexFile(root, t.rel, &r.data);
            if (r.exists || t.mtime >= 0)
                results->append(std::move(r));
        }
    });
    connect(m_thread, &QThread::finished, this, [this, gen, results] {
        m_thread->deleteLater();
        m_thread = nullptr;
        if (gen == m_generation) {
            for (JobResult &r : *results) {
                if (!r.exists)
                    dropFile(r.rel);
                else if (m_wantedSet.contains(r.rel))
                    putFile(r.rel, std::move(r.data));
            }
            m_fullPass = true;
        }
        if (m_again) {
            m_again = false;
            startJob();
        }
        emit statusChanged();
        schedulePump();
    });
    emit statusChanged();
    m_thread->start(QThread::LowPriority);
}

void CodeIndex::putFile(const QString &rel, FileData data)
{
    dropFile(rel);
    for (const Entry &e : std::as_const(data.sections)) {
        for (quint64 t : e.terms)
            ++m_df[quint32(t >> 32)];
        m_totalLength += e.length;
        ++m_sectionCount;
    }
    m_files.insert(rel, std::move(data));
}

void CodeIndex::dropFile(const QString &rel)
{
    const auto it = m_files.constFind(rel);
    if (it == m_files.cend())
        return;
    for (const Entry &e : it->sections) {
        for (quint64 t : e.terms) {
            auto d = m_df.find(quint32(t >> 32));
            if (d != m_df.end() && --d.value() <= 0)
                m_df.erase(d);
        }
        m_totalLength -= e.length;
        --m_sectionCount;
    }
    m_files.remove(rel);
}

// Brings the sections in `scope` up to date with the disk before a search (the user or a command may have changed files).
void CodeIndex::refreshNow(const QString &scope)
{
    for (const QString &rel : std::as_const(m_wanted)) {
        if (!inScope(rel, scope))
            continue;
        const QFileInfo fi(m_root + QLatin1Char('/') + rel);
        const auto it = m_files.constFind(rel);
        if (it != m_files.cend() && fi.isFile() && fi.lastModified().toMSecsSinceEpoch() == it->mtime && fi.size() == it->size
            && !m_forced.contains(rel))
            continue;
        FileData data;
        if (indexFile(m_root, rel, &data))
            putFile(rel, std::move(data));
        else
            dropFile(rel);
        m_forced.remove(rel);
    }
}

bool CodeIndex::waitForJob(int ms)
{
    if (!m_thread)
        return true;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &CodeIndex::statusChanged, &loop, [this, &loop] {
        if (!m_thread)
            loop.quit();
    });
    timer.start(ms);
    loop.exec();
    return !m_thread;
}

// --- search ---------------------------------------------------------------------------------------------------------

double CodeIndex::idf(quint32 term) const
{
    const double n = qMax(1, m_sectionCount);
    const double df = m_df.value(term, 0);
    return std::log(1.0 + (n - df + 0.5) / (df + 0.5));
}

double CodeIndex::bm25(const Entry &e, const QVector<QPair<quint32, double>> &query) const
{
    constexpr double k1 = 1.2, b = 0.75;
    const double avg = m_sectionCount > 0 ? double(m_totalLength) / m_sectionCount : 1.0;
    double score = 0;
    for (const auto &[q, weight] : query) {
        const quint64 low = quint64(q) << 32;
        const auto it = std::lower_bound(e.terms.cbegin(), e.terms.cend(), low);
        if (it == e.terms.cend() || quint32(*it >> 32) != q)
            continue;
        const double tf = double(*it & 0xffffffffu);
        score += weight * idf(q) * tf * (k1 + 1) / (tf + k1 * (1 - b + b * e.length / avg));
    }
    return score;
}

QVector<CodeIndex::Hit> CodeIndex::search(const QString &query, const QString &scopeIn, int max, const QHash<QString, QString> &overlay, QString *note,
                                          bool quick)
{
    QStringList notes;
    if (m_root.isEmpty()) {
        *note = QStringLiteral("no project is open");
        return {};
    }
    QString scope = QDir::cleanPath(scopeIn.trimmed());
    if (scope == QLatin1String(".") || scope == QLatin1String("/"))
        scope.clear();

    if (!quick && m_thread && !waitForJob(30000))
        notes << QStringLiteral("the index is still being built; results cover the files indexed so far");

    // Meaning first: embedding the query runs an event loop, and nothing may change the sections while they are ranked.
    QVector<float> qvec;
    const bool meaningWanted = !quick && embeddingsEnabled() && !m_blocked && !m_vectors.isEmpty();
    if (meaningWanted) {
        QString err;
        if (!embedQuery(query, &qvec, &err))
            notes << QStringLiteral("meaning search unavailable (%1); keyword ranking only").arg(err);
    }
    if (!m_thread && !quick)
        refreshNow(scope);

    struct Ref {
        const QString *path;
        const Entry *entry;
    };
    QVector<Ref> refs;
    QHash<QString, FileData> buffers; // unsaved editor buffers replace their file
    for (auto it = overlay.cbegin(); it != overlay.cend(); ++it) {
        if (!inScope(it.key(), scope) || !indexableName(it.key()))
            continue;
        FileData data;
        indexText(it.key(), it.value(), &data);
        buffers.insert(it.key(), std::move(data));
    }
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it)
        if (inScope(it.key(), scope) && !buffers.contains(it.key()))
            for (const Entry &e : it->sections)
                refs.append({&it.key(), &e});
    for (auto it = buffers.cbegin(); it != buffers.cend(); ++it)
        for (const Entry &e : it->sections)
            refs.append({&it.key(), &e});
    if (refs.isEmpty()) {
        *note = scope.isEmpty() ? QStringLiteral("nothing indexed yet") : QStringLiteral("nothing indexed below '%1'").arg(scope);
        return {};
    }

    // Section lines, read once per search (the overlay's text for unsaved buffers); proximity and reranking need them.
    QHash<QString, QStringList> lineCache;
    auto linesFor = [&](const QString &rel) -> QStringList {
        const auto it = lineCache.constFind(rel);
        if (it != lineCache.cend())
            return *it;
        QString text;
        if (overlay.contains(rel)) {
            text = overlay.value(rel);
        } else {
            QFile f(m_root + QLatin1Char('/') + rel);
            if (f.open(QIODevice::ReadOnly) && f.size() <= kMaxFileBytes)
                text = TextEncoding::decode(f.readAll()).text;
        }
        text.remove(QLatin1Char('\r'));
        const QStringList lines = linesOf(text);
        lineCache.insert(rel, lines);
        return lines;
    };

    // keywords: the query's terms, then related words at a lower weight
    QStringList queryTerms;
    for (const QString &t : terms(query))
        if (!queryTerms.contains(t))
            queryTerms << t;
    QVector<QPair<quint32, double>> qterms;
    QSet<quint32> seen;
    for (const QString &t : std::as_const(queryTerms))
        if (!seen.contains(termHash(t))) {
            seen.insert(termHash(t));
            qterms.append({termHash(t), 1.0});
        }
    // A declared name the query spells out ("open file", "openFile", "open_file") ranks its section first.
    QString joined;
    QStringList words;
    for (const QString &w : query.toLower().split(QRegularExpression(QStringLiteral("[^a-z0-9_]+")), Qt::SkipEmptyParts)) {
        words << QString(w).remove(QLatin1Char('_'));
        joined += words.last();
    }
    for (const QString &t : queryTerms + words)
        for (const QString &r : relatedTerms(t))
            if (!seen.contains(termHash(r))) {
                seen.insert(termHash(r));
                qterms.append({termHash(r), kRelatedWeight});
            }
    QVector<QPair<double, int>> byKeyword;
    if (!qterms.isEmpty()) {
        for (int i = 0; i < refs.size(); ++i) {
            const double s = bm25(*refs.at(i).entry, qterms);
            if (s > 0)
                byKeyword.append({s, i});
        }
        std::sort(byKeyword.begin(), byKeyword.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        byKeyword.resize(qMin(byKeyword.size(), qsizetype(kRanked * 3)));
        for (auto &k : byKeyword) {
            const Ref &ref = refs.at(k.second);
            double boost = 1.0;
            for (const QString &name : ref.entry->section.symbols) {
                const QString plain = plainName(name);
                if (plain.size() < 3)
                    continue;
                if (plain == joined)
                    boost = qMax(boost, 2.0);
                else if (plain.size() >= 4 && words.contains(plain))
                    boost = qMax(boost, 1.4);
            }
            if (!quick && queryTerms.size() >= 2)
                boost *= 1.0 + 0.5 * proximity(linesFor(*ref.path), ref.entry->section.start, ref.entry->section.end, queryTerms);
            k.first *= boost;
        }
        std::stable_sort(byKeyword.begin(), byKeyword.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        byKeyword.resize(qMin(byKeyword.size(), qsizetype(kRanked)));
    }

    // meaning
    QVector<QPair<double, int>> byMeaning;
    int withVector = 0;
    if (qvec.size() == kDims) {
        for (int i = 0; i < refs.size(); ++i) {
            const auto v = m_vectors.constFind(refs.at(i).entry->key);
            if (v == m_vectors.cend())
                continue;
            ++withVector;
            const qint8 *q = reinterpret_cast<const qint8 *>(v->q.constData());
            double dot = 0;
            for (int d = 0; d < kDims; ++d)
                dot += double(q[d]) * qvec.at(d);
            byMeaning.append({dot * v->scale, i});
        }
        std::sort(byMeaning.begin(), byMeaning.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        byMeaning.resize(qMin(byMeaning.size(), qsizetype(kRanked)));
        if (withVector < refs.size() * 9 / 10)
            notes << QStringLiteral("meaning search covers %1 of %2 sections so far; the rest ranked by keywords").arg(withVector).arg(refs.size());
    } else if (quick || !embeddingsEnabled()) {
        // keyword ranking only (or Claude reranks it below), by the caller's or the user's choice: nothing to say
    } else if (apiKey().isEmpty()) {
        notes << QStringLiteral("keyword ranking only (no Gemini key for meaning search)");
    } else if (m_vectors.isEmpty() && notes.isEmpty()) {
        notes << QStringLiteral("keyword ranking only; meaning search is still embedding the project");
    }

    // fusion
    QHash<int, double> fused;
    QSet<int> kw, mn;
    for (int r = 0; r < byKeyword.size(); ++r) {
        fused[byKeyword.at(r).second] += 1.0 / (kFusionK + r + 1);
        kw.insert(byKeyword.at(r).second);
    }
    for (int r = 0; r < byMeaning.size(); ++r) {
        fused[byMeaning.at(r).second] += 1.0 / (kFusionK + r + 1);
        mn.insert(byMeaning.at(r).second);
    }
    QVector<QPair<double, int>> order;
    for (auto it = fused.cbegin(); it != fused.cend(); ++it)
        order.append({it.value(), it.key()});
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });

    // Copied out first: the reranking request runs an event loop, during which a finished index job may replace the
    // sections `refs` points into.
    QVector<Hit> ranked;
    ranked.reserve(order.size());
    for (const auto &o : std::as_const(order)) {
        const Ref &ref = refs.at(o.second);
        Hit h;
        h.path = *ref.path;
        h.start = ref.entry->section.start;
        h.end = ref.entry->section.end;
        h.symbol = ref.entry->section.symbol;
        h.keyword = kw.contains(o.second);
        h.meaning = mn.contains(o.second);
        ranked.append(h);
    }
    refs.clear();

    // Claude reranking: the best keyword matches (at most 3 per file, so more files get a say), each as its place and
    // first lines, go to Haiku, which returns the relevant ones best first; they lead, the rest follow in keyword order.
    if (!quick && meaningMode() == QLatin1String("rerank") && ranked.size() >= 2) {
        if (claudeKey().isEmpty()) {
            notes << QStringLiteral("keyword ranking only (no Claude key for reranking)");
        } else if (m_rerankBlocked) {
            notes << QStringLiteral("keyword ranking only (the Claude key was rejected)");
        } else if (m_rerankPauseUntil > QDateTime::currentMSecsSinceEpoch()) {
            notes << QStringLiteral("keyword ranking only (%1; trying again in two minutes)").arg(m_rerankError);
        } else {
            QVector<int> candidates; // positions in `ranked`
            QStringList blocks;
            QHash<QString, int> perFile;
            for (int i = 0; i < ranked.size() && candidates.size() < kRerankCandidates; ++i) {
                const Hit &h = ranked.at(i);
                if (perFile.value(h.path) >= 3)
                    continue;
                ++perFile[h.path];
                const QStringList lines = linesFor(h.path);
                QString block = QStringLiteral("[%1] %2:%3-%4").arg(candidates.size() + 1).arg(h.path).arg(h.start).arg(h.end);
                if (!h.symbol.isEmpty())
                    block += QStringLiteral("  ") + h.symbol;
                int shown = 0;
                for (int l = h.start - 1; l < h.end && l < lines.size() && shown < kRerankLines; ++l) {
                    const QString line = lines.at(l).trimmed();
                    if (line.isEmpty())
                        continue;
                    block += QLatin1Char('\n') + agent::maskSecrets(line.left(160)); // per line: a pair must not reach across lines
                    ++shown;
                }
                candidates.append(i);
                blocks << block;
            }
            QVector<int> picked;
            QString err;
            if (!rerank(query, blocks, &picked, &err)) {
                notes << QStringLiteral("Claude reranking unavailable (%1); keyword ranking only").arg(err);
            } else if (picked.isEmpty()) {
                notes << QStringLiteral("Claude judged none of the keyword matches relevant; try other words or search_text");
            } else {
                QVector<Hit> front;
                QSet<int> taken;
                for (int p : std::as_const(picked)) {
                    front.append(ranked.at(candidates.at(p)));
                    front.last().reranked = true;
                    taken.insert(candidates.at(p));
                }
                for (int i = 0; i < ranked.size(); ++i)
                    if (!taken.contains(i))
                        front.append(ranked.at(i));
                ranked = front;
            }
        }
    }

    const QVector<Hit> hits = ranked.mid(0, max);
    *note = notes.join(QStringLiteral("; "));
    return hits;
}

CodeIndex::Status CodeIndex::status() const
{
    Status s;
    s.building = m_thread != nullptr || (!m_root.isEmpty() && !m_fullPass);
    s.files = 0;
    s.sections = m_sectionCount;
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
        if (!it->sections.isEmpty())
            ++s.files;
        if (!inEmbedScope(it.key()))
            continue;
        s.embedTotal += int(it->sections.size());
        for (const Entry &e : it->sections)
            if (m_vectors.contains(e.key))
                ++s.embedded;
    }
    s.mode = meaningMode();
    s.embeddingsOn = s.mode == QLatin1String("embeddings");
    s.hasKey = !apiKey().isEmpty();
    s.hasClaudeKey = !claudeKey().isEmpty();
    s.rerankError = m_rerankError;
    s.paused = m_paused;
    s.embedding = m_reply != nullptr || (s.embeddingsOn && s.hasKey && !m_blocked && !m_paused && s.embedded < s.embedTotal && m_error.isEmpty());
    if (s.embedding && !m_reply && m_pumpTimer->isActive())
        s.nextBatchMs = m_pumpTimer->remainingTime();
    s.error = m_error;
    return s;
}

// --- embeddings -----------------------------------------------------------------------------------------------------

QString CodeIndex::meaningMode()
{
    return SettingsManager::instance().codeMeaning();
}

bool CodeIndex::embeddingsEnabled()
{
    return meaningMode() == QLatin1String("embeddings");
}

void CodeIndex::setMeaningMode(const QString &mode)
{
    SettingsManager::instance().setCodeMeaning(mode);
    if (!embeddingsEnabled() && m_reply)
        m_reply->abort();
    m_rerankError.clear();
    m_rerankBlocked = false;
    m_rerankPauseUntil = 0;
    m_error.clear();
    m_blocked = false;
    schedulePump(300);
    emit statusChanged();
}

void CodeIndex::setPaused(bool paused)
{
    if (paused == m_paused)
        return;
    m_paused = paused;
    if (paused && m_reply)
        m_reply->abort(); // its sections are asked for again on resume
    saveOptions();
    if (!paused)
        schedulePump(300);
    emit statusChanged();
}

void CodeIndex::setEmbedScope(const QStringList &folders)
{
    m_embedOnly = folders;
    saveOptions();
    schedulePump(300);
    emit statusChanged();
}

void CodeIndex::saveOptions() const
{
    if (m_root.isEmpty())
        return;
    QJsonObject o;
    if (m_paused)
        o.insert(QStringLiteral("paused"), true);
    if (!m_embedOnly.isEmpty())
        o.insert(QStringLiteral("embedOnly"), QJsonArray::fromStringList(m_embedOnly));
    SettingsManager::instance().setCodeIndexOptions(o);
}

bool CodeIndex::inEmbedScope(const QString &rel) const
{
    if (m_embedOnly.isEmpty())
        return true;
    const QString abs = m_root + QLatin1Char('/') + rel;
    for (const QString &f : m_embedOnly)
        if (Platform::isUnder(abs, m_root + QLatin1Char('/') + f))
            return true;
    return false;
}

void CodeIndex::keyChanged()
{
    m_blocked = false;
    m_rerankBlocked = false;
    m_rerankPauseUntil = 0;
    m_rerankError.clear();
    m_rerankCache.clear();
    m_error.clear();
    m_skip.clear();
    m_queryCache.clear();
    schedulePump(300);
    emit statusChanged();
}

QString CodeIndex::claudeKey() const
{
    return m_root.isEmpty() ? QString() : AiEnv::apiKey(AiEnv::Provider::Claude, m_root);
}

bool CodeIndex::rerank(const QString &query, const QStringList &blocks, QVector<int> *order, QString *error)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(query.simplified().toUtf8());
    for (const QString &b : blocks)
        hash.addData(b.toUtf8());
    const QByteArray cacheKey = hash.result();
    if (m_rerankCache.contains(cacheKey)) {
        *order = m_rerankCache.value(cacheKey);
        return true;
    }
    if (!m_claude)
        m_claude = new ClaudeClient(this);
    ClaudeClient::Request req;
    req.apiKey = claudeKey();
    req.model = QLatin1String(kRerankModel);
    req.effort = QStringLiteral("low");
    req.maxTokens = 2000;
    req.system = QStringLiteral(
        "You rank code search results for a coding assistant. You get a search question and numbered sections of a software "
        "project (path, lines, declared name, first lines). Reply with only the numbers of the sections that help answer the "
        "question, most relevant first, separated by commas, at most 12 of them. Reply with the single word none when none of "
        "them helps. No other text.");
    req.contents = QJsonArray{QJsonObject{
        {"role", "user"},
        {"parts", QJsonArray{QJsonObject{{"text", QStringLiteral("Question: %1\n\n%2").arg(query.simplified(), blocks.join(QStringLiteral("\n\n")))}}}}}};
    ClaudeClient::Result result;
    bool done = false;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, m_claude, &ClaudeClient::cancel);
    m_claude->generate(req, [&](const ClaudeClient::Result &r) {
        result = r;
        done = true;
        loop.quit();
    });
    timeout.start(15000);
    if (!done)
        loop.exec();
    timeout.stop();
    if (!result.ok) {
        if (result.httpStatus == 401 || result.httpStatus == 403)
            m_rerankBlocked = true; // a key that does not work: wait for a new one
        else
            m_rerankPauseUntil = QDateTime::currentMSecsSinceEpoch() + 120000; // offline or overloaded: not on every search
        *error = result.error == QLatin1String("Cancelled") ? QStringLiteral("no answer within 15 s") : result.error.section(QLatin1Char('\n'), 0, 0).left(160);
        m_rerankError = tr("Claude reranking failed: %1").arg(*error);
        emit statusChanged();
        return false;
    }
    m_rerankError.clear();
    m_rerankPauseUntil = 0;
    order->clear();
    static const QRegularExpression num(QStringLiteral("\\d+"));
    QRegularExpressionMatchIterator it = num.globalMatch(result.text);
    while (it.hasNext()) {
        const int n = it.next().captured(0).toInt() - 1;
        if (n >= 0 && n < blocks.size() && !order->contains(n))
            order->append(n);
    }
    if (order->isEmpty() && !result.text.contains(QLatin1String("none"), Qt::CaseInsensitive)) {
        *error = QStringLiteral("unexpected answer");
        return false;
    }
    if (m_rerankCache.size() > 64)
        m_rerankCache.clear();
    m_rerankCache.insert(cacheKey, *order);
    return true;
}

QString CodeIndex::apiKey() const
{
    return m_root.isEmpty() ? QString() : AiEnv::apiKey(AiEnv::Provider::Gemini, m_root);
}

void CodeIndex::schedulePump(int ms)
{
    if (!m_pumpTimer->isActive() || m_pumpTimer->remainingTime() > ms)
        m_pumpTimer->start(ms);
}

CodeIndex::Vec CodeIndex::quantize(const QJsonArray &values)
{
    Vec v;
    double norm = 0, top = 0;
    for (const QJsonValue &x : values) {
        norm += x.toDouble() * x.toDouble();
        top = qMax(top, std::abs(x.toDouble()));
    }
    norm = std::sqrt(norm);
    if (norm <= 0 || top <= 0)
        return v;
    const double scale = top / norm / 127.0;
    v.scale = float(scale);
    v.q.resize(values.size());
    for (int i = 0; i < values.size(); ++i)
        v.q[i] = char(qBound(-127, int(std::lround(values.at(i).toDouble() / norm / scale)), 127));
    return v;
}

// Sends the next batch of sections that have no vector yet; runs again after every answer until all are embedded.
void CodeIndex::pump()
{
    if (m_reply || m_thread || m_root.isEmpty() || m_blocked || m_paused || !embeddingsEnabled())
        return;
    const QString key = apiKey();
    if (key.isEmpty())
        return;
    if (m_vectors.size() >= kMaxVectors) {
        m_error = tr("The project is too large: meaning search stopped at %1 sections.").arg(kMaxVectors);
        emit statusChanged();
        return;
    }

    // Pick sections without a vector, a file at a time, and rebuild the text each was keyed from.
    QJsonArray requests;
    QVector<QByteArray> keys;
    int chars = 0;
    QSet<QByteArray> queued;
    for (auto it = m_files.cbegin(); it != m_files.cend() && requests.size() < kBatch && chars < m_batchChars; ++it) {
        if (!inEmbedScope(it.key()))
            continue;
        bool needs = false;
        for (const Entry &e : it->sections)
            needs = needs || (!m_vectors.contains(e.key) && !m_skip.contains(e.key));
        if (!needs)
            continue;
        QFile f(m_root + QLatin1Char('/') + it.key());
        if (!f.open(QIODevice::ReadOnly)) {
            for (const Entry &e : it->sections)
                m_skip.insert(e.key);
            continue;
        }
        QString text = TextEncoding::decode(f.readAll()).text;
        text.remove(QLatin1Char('\r'));
        const QStringList lines = linesOf(text);
        for (const Entry &e : it->sections) {
            if (m_vectors.contains(e.key) || m_skip.contains(e.key) || queued.contains(e.key))
                continue;
            if (requests.size() >= kBatch || chars >= m_batchChars)
                break;
            const QString t = embedText(it.key(), e.section, lines);
            if (!requests.isEmpty() && chars + t.size() > m_batchChars)
                break;
            if (keyOf(t) != e.key) { // the file changed since it was indexed; the next refresh re-keys it
                m_skip.insert(e.key);
                continue;
            }
            requests.append(embedRequest(t));
            keys.append(e.key);
            queued.insert(e.key);
            chars += t.size();
        }
    }
    if (requests.isEmpty()) {
        if (m_vectorsDirty)
            m_saveTimer->start(500);
        emit statusChanged();
        return;
    }

    QNetworkRequest req{QUrl(endpoint("batchEmbedContents"))};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("x-goog-api-key", key.toUtf8());
    req.setTransferTimeout(120000);
    m_reply = m_net->post(req, QJsonDocument(QJsonObject{{"requests", requests}}).toJson(QJsonDocument::Compact));
    const int gen = m_generation;
    QNetworkReply *reply = m_reply;
    emit statusChanged();
    connect(reply, &QNetworkReply::finished, this, [this, reply, keys, gen] {
        reply->deleteLater();
        if (m_reply == reply)
            m_reply = nullptr;
        if (gen != m_generation)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::OperationCanceledError) { // aborted: closed, nothing to read
            emit statusChanged();
            return;
        }
        const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
        if (status == 200) {
            const QJsonArray embeddings = body.value("embeddings").toArray();
            for (int i = 0; i < keys.size() && i < embeddings.size(); ++i) {
                const Vec v = quantize(embeddings.at(i).toObject().value("values").toArray());
                if (v.q.size() == kDims)
                    m_vectors.insert(keys.at(i), v);
                else
                    m_skip.insert(keys.at(i));
            }
            m_vectorsDirty = true;
            m_error.clear();
            if (!m_saveTimer->isActive())
                m_saveTimer->start();
            m_batchChars = qMin(kBatchCharsMax, m_batchChars * 5 / 4);
            m_gapMs = qMax(700, m_gapMs * 3 / 4);
            schedulePump(m_gapMs);
        } else if (status == 429 || status == 500 || status == 503) {
            const int wait = qMax(GeminiClient::retryDelayOf(body), status == 429 ? 30 : 15);
            if (status == 429) { // smaller batches, further apart: leaves room for the queries of a running chat
                m_batchChars = qMax(kBatchCharsMin, m_batchChars / 2);
                m_gapMs = qMin(30000, m_gapMs * 2);
            }
            m_error = status == 429 ? tr("Rate limited by Gemini, waiting %1 s").arg(wait) : QString();
            schedulePump(wait * 1000);
        } else if (status == 400 || status == 401 || status == 403) {
            const QString msg = body.value("error").toObject().value("message").toString();
            if (status != 400 || msg.contains(QLatin1String("API key"), Qt::CaseInsensitive)) {
                m_blocked = true; // the key does not work: wait for a new one
            } else {
                for (const QByteArray &k : keys)
                    m_skip.insert(k);
                schedulePump(2000);
            }
            m_error = GeminiClient::errorText(body, status, reply->errorString(), QLatin1String(kModel));
        } else {
            m_error = tr("Embedding request failed: %1").arg(status ? QString::number(status) : reply->errorString());
            schedulePump(60000);
        }
        emit statusChanged();
    });
}

bool CodeIndex::embedQuery(const QString &query, QVector<float> *out, QString *error)
{
    const QString text = QStringLiteral("task: code retrieval | query: %1").arg(query.simplified());
    if (m_queryCache.contains(text)) {
        *out = m_queryCache.value(text);
        return true;
    }
    const QString key = apiKey();
    if (key.isEmpty()) {
        *error = QStringLiteral("no Gemini key");
        return false;
    }
    QNetworkRequest req{QUrl(endpoint("embedContent"))};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("x-goog-api-key", key.toUtf8());
    req.setTransferTimeout(12000);
    QJsonObject payload = embedRequest(text);
    payload.remove("model");
    QNetworkReply *reply = m_net->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
    if (status != 200) {
        if (status == 429)
            *error = QStringLiteral("Gemini rate limit reached");
        else if (status)
            *error = QStringLiteral("HTTP %1: %2").arg(status).arg(body.value("error").toObject().value("message").toString().section(QLatin1Char('\n'), 0, 0).left(120));
        else
            *error = reply->errorString();
        return false;
    }
    const Vec v = quantize(body.value("embedding").toObject().value("values").toArray());
    if (v.q.size() != kDims) {
        *error = QStringLiteral("unexpected answer from the embedding model");
        return false;
    }
    out->resize(kDims);
    for (int d = 0; d < kDims; ++d)
        (*out)[d] = float(qint8(v.q.at(d)) * v.scale);
    if (m_queryCache.size() > 64)
        m_queryCache.clear();
    m_queryCache.insert(text, *out);
    return true;
}

void CodeIndex::loadVectors()
{
    if (m_cacheFile.isEmpty())
        return;
    QFile f(m_cacheFile);
    if (!f.open(QIODevice::ReadOnly))
        return;
    QDataStream in(&f);
    quint32 magic = 0, version = 0;
    QString model;
    qint32 dims = 0, count = 0;
    in >> magic >> version >> model >> dims >> count;
    if (magic != kMagic || version != kVersion || model != QLatin1String(kModel) || dims != kDims || count < 0)
        return; // another model's vectors cannot be compared with this one's
    m_vectors.reserve(count);
    for (int i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        QByteArray key;
        Vec v;
        in >> key >> v.scale >> v.q;
        if (v.q.size() == kDims)
            m_vectors.insert(key, v);
    }
}

void CodeIndex::saveVectors()
{
    m_saveTimer->stop();
    if (!m_vectorsDirty || m_cacheFile.isEmpty())
        return;
    // Once every file has been looked at, vectors of sections that no longer exist are dropped.
    QSet<QByteArray> live;
    if (m_fullPass)
        for (auto it = m_files.cbegin(); it != m_files.cend(); ++it)
            for (const Entry &e : it->sections)
                live.insert(e.key);
    QDir().mkpath(QFileInfo(m_cacheFile).absolutePath());
    QSaveFile f(m_cacheFile);
    if (!f.open(QIODevice::WriteOnly))
        return;
    QDataStream out(&f);
    qint32 count = 0;
    for (auto it = m_vectors.cbegin(); it != m_vectors.cend(); ++it)
        count += !m_fullPass || live.contains(it.key());
    out << kMagic << kVersion << QString::fromLatin1(kModel) << qint32(kDims) << count;
    for (auto it = m_vectors.cbegin(); it != m_vectors.cend(); ++it)
        if (!m_fullPass || live.contains(it.key()))
            out << it.key() << it->scale << it->q;
    if (f.commit())
        m_vectorsDirty = false;
}
