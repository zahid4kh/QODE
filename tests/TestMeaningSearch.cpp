#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "agent/CodeIndex.h"
#include "settings/SettingsManager.h"
#include "window/MainWindow.h"

#include <QDir>
#include <QElapsedTimer>
#include <QDirIterator>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTest>

using namespace TestSupport;

// The codebase index behind semantic_search and the inline edit's related code: keyword ranking with related words and
// the name / proximity boosts (Off: nothing leaves the computer), Claude reranking against FakeClaude (order, cache,
// none, a rejected key, a failure's pause, secrets), and semantic_search from the chat with reranking on.

namespace {

const QMap<QString, QString> kProject = {
    {QStringLiteral("app/session.py"),
     QStringLiteral("class Session:\n    def sign_in(self, user, password):\n        token = self.store.credential(user)\n        return token\n")},
    {QStringLiteral("app/files.py"),
     QStringLiteral("import os\n\ndef open_file(path):\n    return open(path)\n\ndef remove_file(path):\n    os.unlink(path)\n")},
    {QStringLiteral("app/colors.py"), QStringLiteral("def blend(a, b):\n    return (a + b) / 2\n\nPALETTE = ['red', 'green']\n")},
    {QStringLiteral("app/config.py"), QStringLiteral("SETTINGS = {'theme': 'dark'}\n\ndef load_options():\n    return SETTINGS\n")},
    {QStringLiteral("app/upload.py"), QStringLiteral("def upload_file(path, url):\n    data = read_file(path)\n    post(url, data)\n")},
    {QStringLiteral("app/notes.md"), QStringLiteral("# Notes\n\nNothing about the code here.\n")},
    {QStringLiteral(".env"), QStringLiteral("SESSION_SECRET=supersecretvalue123\n")},
};

struct Index {
    QString root;
    std::unique_ptr<CodeIndex> index;
};

std::unique_ptr<Index> makeIndex(const QString &mode)
{
    auto x = std::make_unique<Index>();
    x->root = makeProject(kProject);
    SettingsManager::instance().setCodeMeaning(mode);
    x->index = std::make_unique<CodeIndex>();
    x->index->setProject(x->root, x->root + QStringLiteral("/../") + QFileInfo(x->root).fileName() + QStringLiteral("-vectors.bin"));
    QStringList files;
    QDirIterator it(x->root, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext())
        files << it.next();
    x->index->setFiles(files);
    x->index->setMeaningMode(mode);
    FakeClaude::instance().reset();
    return x;
}

QStringList paths(const QVector<CodeIndex::Hit> &hits)
{
    QStringList out;
    for (const auto &h : hits)
        out << h.path;
    return out;
}

// Answers a rerank request with `first` (a project-relative path) as the most relevant section, then the rest in order.
FakeClaude::Reply rerankPutting(const QJsonObject &request, const QString &first)
{
    const QString text = FakeClaude::lastUserText(request);
    static const QRegularExpression block(QStringLiteral("^\\[(\\d+)\\] (\\S+?):"), QRegularExpression::MultilineOption);
    QStringList order, rest;
    for (auto it = block.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        (m.captured(2) == first ? order : rest) << m.captured(1);
    }
    return FakeClaude::text((order + rest).join(QStringLiteral(", ")));
}

bool isRerank(const QJsonObject &request)
{
    return request.value(QStringLiteral("model")).toString() == QLatin1String("claude-haiku-5-5")
           && FakeClaude::lastUserText(request).startsWith(QStringLiteral("Question:"));
}

} // namespace

void TestMeaningSearch::cleanupTestCase()
{
    SettingsManager::instance().setCodeMeaning(QStringLiteral("off"));
}

void TestMeaningSearch::offModeUsesRelatedWords()
{
    auto x = makeIndex(QStringLiteral("off"));
    QString note;
    const auto hits = x->index->search(QStringLiteral("where is the login handled"), QString(), 5, {}, &note);
    QVERIFY2(!hits.isEmpty() && hits.first().path == QLatin1String("app/session.py"), qPrintable(paths(hits).join(QLatin1Char(' '))));
    QCOMPARE(FakeClaude::instance().requests().size(), 0);
    QVERIFY(!paths(hits).contains(QStringLiteral(".env")));
    const auto del = x->index->search(QStringLiteral("delete a file"), QString(), 5, {}, &note);
    QVERIFY2(!del.isEmpty() && del.first().path == QLatin1String("app/files.py"), qPrintable(paths(del).join(QLatin1Char(' '))));
    const auto cfg = x->index->search(QStringLiteral("configuration"), QString(), 5, {}, &note);
    QVERIFY2(!cfg.isEmpty() && cfg.first().path == QLatin1String("app/config.py"), qPrintable(paths(cfg).join(QLatin1Char(' '))));
}

void TestMeaningSearch::declaredNameRanksFirst()
{
    auto x = makeIndex(QStringLiteral("off"));
    QString note;
    for (const QString &q : {QStringLiteral("open file"), QStringLiteral("openFile"), QStringLiteral("open_file")}) {
        const auto hits = x->index->search(q, QString(), 5, {}, &note);
        QVERIFY2(!hits.isEmpty() && hits.first().symbol.contains(QStringLiteral("open_file")),
                 qPrintable(q + QStringLiteral(" -> ") + (hits.isEmpty() ? QString() : hits.first().symbol)));
    }
}

void TestMeaningSearch::rerankReordersAndCaches()
{
    auto x = makeIndex(QStringLiteral("rerank"));
    int reranks = 0;
    FakeClaude::instance().setInterceptor([&](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isRerank(r))
            return false;
        ++reranks;
        *reply = rerankPutting(r, QStringLiteral("app/files.py"));
        return true;
    });
    QString note;
    const auto hits = x->index->search(QStringLiteral("file handling and session sign in"), QString(), 5, {}, &note);
    QVERIFY2(reranks == 1, qPrintable(note + QStringLiteral(" | ") + paths(hits).join(QLatin1Char(' ')) + QStringLiteral(" | requests: ")
                                      + QString::number(FakeClaude::instance().requests().size())));
    // Keyword order puts session.py first; Claude's answer puts files.py there.
    QVERIFY2(!hits.isEmpty() && hits.first().path == QLatin1String("app/files.py"), qPrintable(paths(hits).join(QLatin1Char(' ')) + QStringLiteral(" / ") + note));
    QVERIFY(hits.first().reranked);
    const QJsonObject req = FakeClaude::instance().requests().last();
    QCOMPARE(req.value(QStringLiteral("model")).toString(), QStringLiteral("claude-haiku-5-5"));
    QVERIFY(!FakeClaude::lastUserText(req).contains(QStringLiteral("supersecretvalue123")));
    // Same question again: from the cache.
    x->index->search(QStringLiteral("file handling and session sign in"), QString(), 5, {}, &note);
    QCOMPARE(reranks, 1);
}

void TestMeaningSearch::rerankNoneKeepsKeywordOrder()
{
    auto x = makeIndex(QStringLiteral("rerank"));
    FakeClaude::instance().setInterceptor([](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isRerank(r))
            return false;
        *reply = FakeClaude::text(QStringLiteral("none"));
        return true;
    });
    QString note;
    const auto hits = x->index->search(QStringLiteral("blend colors"), QString(), 5, {}, &note);
    // "none": nothing is relevant according to Claude; the result says so rather than failing.
    for (const auto &h : hits)
        QVERIFY(!h.reranked);
    QVERIFY(x->index->status().rerankError.isEmpty());
}

void TestMeaningSearch::rejectedKeyStopsReranking()
{
    auto x = makeIndex(QStringLiteral("rerank"));
    int reranks = 0;
    FakeClaude::instance().setInterceptor([&](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isRerank(r))
            return false;
        ++reranks;
        *reply = FakeClaude::error(401, QStringLiteral("invalid x-api-key"));
        return true;
    });
    QString note;
    const auto hits = x->index->search(QStringLiteral("open a file"), QString(), 5, {}, &note);
    QVERIFY(!hits.isEmpty()); // keyword results still come
    QCOMPARE(reranks, 1);
    QVERIFY(!x->index->status().rerankError.isEmpty());
    x->index->search(QStringLiteral("remove a file"), QString(), 5, {}, &note);
    QCOMPARE(reranks, 1); // blocked until a key changes
    x->index->keyChanged();
    x->index->search(QStringLiteral("upload a file"), QString(), 5, {}, &note);
    QCOMPARE(reranks, 2);
}

void TestMeaningSearch::failurePausesReranking()
{
    auto x = makeIndex(QStringLiteral("rerank"));
    int reranks = 0;
    FakeClaude::instance().setInterceptor([&](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isRerank(r))
            return false;
        ++reranks;
        *reply = FakeClaude::error(529, QStringLiteral("overloaded"));
        return true;
    });
    QString note;
    QElapsedTimer t;
    t.start();
    x->index->search(QStringLiteral("open a file"), QString(), 5, {}, &note);
    x->index->search(QStringLiteral("remove a file"), QString(), 5, {}, &note);
    QVERIFY(reranks >= 1 && reranks <= 2); // a retry inside the client is fine; the second search does not ask again
    const int after = reranks;
    x->index->search(QStringLiteral("upload a file"), QString(), 5, {}, &note);
    QCOMPARE(reranks, after);
    QVERIFY2(!note.isEmpty(), "the result should say why it is not reranked");
}

void TestMeaningSearch::quickSearchNeverAsks()
{
    auto x = makeIndex(QStringLiteral("rerank"));
    QString note;
    x->index->search(QStringLiteral("open file"), QString(), 5, {}, &note); // builds the index
    FakeClaude::instance().reset();
    const auto hits = x->index->search(QStringLiteral("remove a file quickly"), QString(), 5, {}, &note, true);
    QVERIFY(!hits.isEmpty());
    QCOMPARE(FakeClaude::instance().requests().size(), 0);
}

void TestMeaningSearch::unsavedBufferIsSearched()
{
    auto x = makeIndex(QStringLiteral("off"));
    QString note;
    QHash<QString, QString> overlay{{QStringLiteral("app/colors.py"), QStringLiteral("def frobnicate_widget():\n    pass\n")}};
    const auto hits = x->index->search(QStringLiteral("frobnicate widget"), QString(), 5, overlay, &note);
    QVERIFY2(!hits.isEmpty() && hits.first().path == QLatin1String("app/colors.py"), qPrintable(paths(hits).join(QLatin1Char(' '))));
}

void TestMeaningSearch::chatSemanticSearchReranked()
{
    SettingsManager::instance().setCodeMeaning(QStringLiteral("rerank"));
    QMap<QString, QString> files = kProject;
    const QString root = makeProject(files, true);
    MainWindow *w = openWindow(root);
    auto *chat = QodeTest::chat(w);
    FakeClaude::instance().reset();
    FakeClaude::instance().setInterceptor([](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isRerank(r))
            return false;
        *reply = rerankPutting(r, QStringLiteral("app/files.py"));
        return true;
    });
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("semantic_search"), QJsonObject{{"query", "where a file is deleted or uploaded"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("found it")));
    QodeTest::send(chat, QStringLiteral("find deletion"));
    QVERIFY(QodeTest::waitIdle(chat, 30000));
    QString result;
    for (const QJsonObject &r : FakeClaude::instance().requests())
        if (!isRerank(r) && FakeClaude::lastUserText(r).contains(QStringLiteral("files.py")))
            result = FakeClaude::lastUserText(r);
    QVERIFY2(result.contains(QStringLiteral("ranked by Claude")), qPrintable(result.left(600)));
    QVERIFY(!result.contains(QStringLiteral("supersecretvalue123")));
    closeWindow(w);
    SettingsManager::instance().setCodeMeaning(QStringLiteral("off"));
}
