// What changed since the Android app last worked: snapshots of the project in the local history at each Run build, the
// last run that stayed up, and a crash's "Show changes" / the diff for Fix with QODE.

#include "MainWindow.h"
#include "ai/AiEnv.h"
#include "android/LogcatPanel.h"
#include "editor/TextEncoding.h"
#include "git/GitDiff.h"
#include "history/ChangesDialog.h"
#include "history/LocalHistory.h"
#include "project/ProjectManager.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QLocale>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>

namespace {

constexpr int kGoodRunMs = 10000; // a run that stays up this long without a crash is the last good one

struct Changed {
    QString path, before, after; // content hashes; "" where the file is not there
};

QVector<Changed> changedFiles(const QHash<QString, QString> &a, const QHash<QString, QString> &b)
{
    QVector<Changed> out;
    for (auto it = a.cbegin(); it != a.cend(); ++it)
        if (const QString now = b.value(it.key()); now != it.value())
            out.append({it.key(), it.value(), now});
    for (auto it = b.cbegin(); it != b.cend(); ++it)
        if (!a.contains(it.key()))
            out.append({it.key(), QString(), it.value()});
    std::sort(out.begin(), out.end(), [](const Changed &x, const Changed &y) { return x.path < y.path; });
    return out;
}

QString text(const QString &path, const QString &hash, bool *missing)
{
    if (hash.isEmpty())
        return {};
    bool found = false;
    const QByteArray data = LocalHistory::contentWithHash(path, hash, &found);
    if (!found)
        *missing = true;
    return TextEncoding::decode(data).text;
}

QString clock(qint64 msecs)
{
    return QLocale().toString(QDateTime::fromMSecsSinceEpoch(msecs).time(), QStringLiteral("HH:mm:ss"));
}

} // namespace

// Run's Gradle starts a build (the first, or one after a saved change in live reload): what it builds, stored. Unchanged
// files cost a read and a hash; only changed ones get a new version (kind "Run").
void MainWindow::androidSnapshotBuild()
{
    if (!m_projects->hasProject())
        return;
    QElapsedTimer t;
    t.start();
    m_androidBuildSnapshot = {QDateTime::currentMSecsSinceEpoch(), LocalHistory::recordTree(m_projects->root(), LocalHistory::Kind::Run), false};
    if (t.elapsed() > 300)
        qInfo("QODE: Android run snapshot of %d files took %lld ms", int(m_androidBuildSnapshot.files.size()), qint64(t.elapsed()));
}

// The app was started from that build: it is what runs now, and good once it stays up.
void MainWindow::androidRunDeployed()
{
    if (m_androidBuildSnapshot.time == 0)
        return;
    m_androidRunSnapshot = m_androidBuildSnapshot;
    const qint64 id = m_androidRunSnapshot.time;
    QTimer::singleShot(kGoodRunMs, this, [this, id] {
        if (m_androidRunSnapshot.time == id && !m_androidRunSnapshot.crashed)
            m_androidGoodRun = m_androidRunSnapshot;
    });
}

// A crash of the app (log entry `seq`): when the code that runs differs from the last good run's, the crash links them.
void MainWindow::androidCrashChanges(qint64 seq)
{
    if (m_androidRunSnapshot.time == 0)
        return;
    const bool first = !m_androidRunSnapshot.crashed;
    m_androidRunSnapshot.crashed = true;
    if (m_androidGoodRun.time == 0 || m_androidGoodRun.time == m_androidRunSnapshot.time)
        return;
    const int n = int(changedFiles(m_androidGoodRun.files, m_androidRunSnapshot.files).size());
    if (n == 0)
        return;
    m_androidCrashChanges.insert(seq, {m_androidGoodRun, m_androidRunSnapshot});
    if (m_androidCrashChanges.size() > 20) // the oldest crash's pair goes
        m_androidCrashChanges.remove(*std::min_element(m_androidCrashChanges.keyBegin(), m_androidCrashChanges.keyEnd()));
    if (m_logcatPanel)
        m_logcatPanel->logcat()->setChanges(seq, tr("%n file(s) changed since the last run that stayed up (%1)", nullptr, n).arg(clock(m_androidGoodRun.time)));
    if (first)
        statusBar()->showMessage(tr("First crash since the last good run: %n file(s) changed since then (Show changes in Logcat)", nullptr, n), 15000);
}

void MainWindow::showAndroidCrashChanges(qint64 seq)
{
    const auto it = m_androidCrashChanges.constFind(seq);
    if (it == m_androidCrashChanges.cend())
        return;
    const QDir root(m_projects->root());
    QVector<ChangesDialog::File> files;
    for (const Changed &c : changedFiles(it->first.files, it->second.files)) {
        ChangesDialog::File f;
        f.path = c.path;
        f.display = root.relativeFilePath(c.path);
        f.added = c.before.isEmpty();
        f.removed = c.after.isEmpty();
        f.before = text(c.path, c.before, &f.missing);
        f.after = text(c.path, c.after, &f.missing);
        files.append(f);
    }
    auto *dlg = new ChangesDialog(tr("Changes Since the Last Good Run"), tr("Last good run, %1").arg(clock(it->first.time)),
                                  tr("Crashing run, %1").arg(clock(it->second.time)), files, this);
    QPushButton *fix = dlg->addButton(tr("Fix with QODE"), tr("Ask QODE to fix the crash, with these changes as the likely cause"));
    connect(fix, &QPushButton::clicked, dlg, [this, dlg, seq] {
        if (m_logcatPanel)
            m_logcatPanel->logcat()->requestFix(seq);
        dlg->close();
    });
    dlg->show();
}

// The changes for the model: unified diffs relative to the project, at most `limit` characters; files that hold secrets
// are named, not shown.
QString MainWindow::androidCrashDiff(qint64 seq, int limit, int *files) const
{
    const auto it = m_androidCrashChanges.constFind(seq);
    if (it == m_androidCrashChanges.cend())
        return {};
    const QDir root(m_projects->root());
    const QVector<Changed> changed = changedFiles(it->first.files, it->second.files);
    if (files)
        *files = int(changed.size());
    QString out;
    for (int i = 0; i < changed.size(); ++i) {
        const Changed &c = changed.at(i);
        const QString rel = root.relativeFilePath(c.path);
        QString part;
        if (AiEnv::isSensitive(c.path)) {
            part = tr("%1: changed (contents not shown: it may hold secrets)\n").arg(rel);
        } else {
            bool missing = false;
            const QString before = text(c.path, c.before, &missing), after = text(c.path, c.after, &missing);
            part = QStringLiteral("--- %1\n+++ %2\n").arg(c.before.isEmpty() ? QStringLiteral("/dev/null") : QStringLiteral("a/") + rel,
                                                           c.after.isEmpty() ? QStringLiteral("/dev/null") : QStringLiteral("b/") + rel);
            part += missing ? tr("(no longer in the local history)\n") : GitDiff::unified(before, after);
        }
        if (out.size() + part.size() > limit) {
            out += tr("… %n more file(s) changed, not shown: %1\n", nullptr, int(changed.size() - i))
                       .arg(QStringList([&] {
                           QStringList rest;
                           for (int j = i; j < changed.size() && rest.size() < 20; ++j)
                               rest << root.relativeFilePath(changed.at(j).path);
                           return rest;
                       }()).join(QStringLiteral(", ")));
            break;
        }
        out += part;
    }
    return out;
}
