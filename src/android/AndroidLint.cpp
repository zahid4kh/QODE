#include "android/AndroidLint.h"

#include "platform/Platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>

namespace AndroidLint {

namespace {

Issue::Severity severityOf(const QString &level)
{
    const QString l = level.toLower();
    if (l == QLatin1String("error") || l == QLatin1String("fatal"))
        return Issue::Error;
    if (l == QLatin1String("warning"))
        return Issue::Warning;
    return Issue::Information; // SARIF "note" / "none", lint "Information" / "Ignore"
}

// A SARIF artifactLocation: an absolute file:// URI, or a relative one against originalUriBaseIds[uriBaseId].
QString pathOf(const QJsonObject &location, const QHash<QString, QString> &bases)
{
    const QString uri = location.value(QStringLiteral("uri")).toString();
    if (uri.isEmpty())
        return {};
    if (uri.startsWith(QLatin1String("file:")))
        return Platform::uriToPath(uri);
    const QString base = bases.value(location.value(QStringLiteral("uriBaseId")).toString());
    if (base.isEmpty())
        return {};
    QString dir = base;
    if (!dir.endsWith(QLatin1Char('/')))
        dir += QLatin1Char('/');
    return QDir::cleanPath(dir + QUrl::fromPercentEncoding(uri.toUtf8()));
}

void regionOf(const QJsonObject &r, int *line, int *column, int *endLine, int *endColumn)
{
    *line = r.value(QStringLiteral("startLine")).toInt();
    *column = r.value(QStringLiteral("startColumn")).toInt(1);
    *endLine = r.value(QStringLiteral("endLine")).toInt(*line);
    *endColumn = r.value(QStringLiteral("endColumn")).toInt(*endLine == *line ? *column : 1);
}

} // namespace

QString sarifReport(const QString &moduleDir, const QString &variant)
{
    return moduleDir + QStringLiteral("/build/reports/lint-results-") + variant + QStringLiteral(".sarif");
}

QString xmlReport(const QString &moduleDir, const QString &variant)
{
    return moduleDir + QStringLiteral("/build/reports/lint-results-") + variant + QStringLiteral(".xml");
}

QList<Issue> read(const QString &moduleDir, const QString &variant, qint64 *stamp, QString *error)
{
    if (stamp)
        *stamp = 0;
    const QFileInfo sarif(sarifReport(moduleDir, variant)), xml(xmlReport(moduleDir, variant));
    const bool useSarif = sarif.isFile() && (!xml.isFile() || sarif.lastModified() >= xml.lastModified().addSecs(-60));
    const QFileInfo &report = useSarif ? sarif : xml;
    if (!report.isFile())
        return {};
    QFile f(report.filePath());
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return {};
    }
    if (stamp)
        *stamp = report.lastModified().toMSecsSinceEpoch();
    QList<Issue> all = useSarif ? parseSarif(f.readAll(), error) : parseXml(f.readAll(), moduleDir, error);
    QList<Issue> out;
    for (const Issue &i : std::as_const(all))
        if (QFileInfo(i.path).isFile())
            out << i;
    return out;
}

QList<Issue> parseSarif(const QByteArray &json, QString *error)
{
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError) {
        if (error)
            *error = pe.errorString();
        return {};
    }
    QList<Issue> out;
    for (const QJsonValue &runValue : doc.object().value(QStringLiteral("runs")).toArray()) {
        const QJsonObject run = runValue.toObject();
        QHash<QString, QString> bases;
        const QJsonObject baseIds = run.value(QStringLiteral("originalUriBaseIds")).toObject();
        for (auto it = baseIds.begin(); it != baseIds.end(); ++it)
            bases.insert(it.key(), Platform::uriToPath(it.value().toObject().value(QStringLiteral("uri")).toString()));
        const QJsonArray rules = run.value(QStringLiteral("tool")).toObject().value(QStringLiteral("driver")).toObject().value(QStringLiteral("rules")).toArray();
        for (const QJsonValue &v : run.value(QStringLiteral("results")).toArray()) {
            const QJsonObject r = v.toObject();
            Issue i;
            i.id = r.value(QStringLiteral("ruleId")).toString();
            QJsonObject rule;
            const int index = r.value(QStringLiteral("ruleIndex")).toInt(-1);
            if (index >= 0 && index < rules.size())
                rule = rules.at(index).toObject();
            if (rule.value(QStringLiteral("id")).toString() != i.id) // a report without (or with wrong) indexes
                for (const QJsonValue &candidate : rules)
                    if (candidate.toObject().value(QStringLiteral("id")).toString() == i.id)
                        rule = candidate.toObject();
            const QString level = r.contains(QStringLiteral("level"))
                                      ? r.value(QStringLiteral("level")).toString()
                                      : rule.value(QStringLiteral("defaultConfiguration")).toObject().value(QStringLiteral("level")).toString(QStringLiteral("warning"));
            i.severity = severityOf(level);
            i.message = r.value(QStringLiteral("message")).toObject().value(QStringLiteral("text")).toString().trimmed();
            i.summary = rule.value(QStringLiteral("shortDescription")).toObject().value(QStringLiteral("text")).toString();
            i.explanation = rule.value(QStringLiteral("fullDescription")).toObject().value(QStringLiteral("text")).toString();
            i.url = rule.value(QStringLiteral("helpUri")).toString();
            i.category = rule.value(QStringLiteral("properties")).toObject().value(QStringLiteral("tags")).toArray().first().toString();
            const QJsonObject physical = r.value(QStringLiteral("locations")).toArray().first().toObject().value(QStringLiteral("physicalLocation")).toObject();
            i.path = pathOf(physical.value(QStringLiteral("artifactLocation")).toObject(), bases);
            if (i.path.isEmpty())
                continue;
            const QJsonObject region = physical.value(QStringLiteral("region")).toObject();
            if (region.contains(QStringLiteral("startLine")))
                regionOf(region, &i.line, &i.column, &i.endLine, &i.endColumn);
            for (const QJsonValue &fv : r.value(QStringLiteral("fixes")).toArray()) {
                const QJsonObject fo = fv.toObject();
                Fix fix;
                fix.description = fo.value(QStringLiteral("description")).toObject().value(QStringLiteral("text")).toString();
                for (const QJsonValue &cv : fo.value(QStringLiteral("artifactChanges")).toArray()) {
                    const QJsonObject change = cv.toObject();
                    const QString path = pathOf(change.value(QStringLiteral("artifactLocation")).toObject(), bases);
                    for (const QJsonValue &rv : change.value(QStringLiteral("replacements")).toArray()) {
                        const QJsonObject rep = rv.toObject();
                        const QJsonObject deleted = rep.value(QStringLiteral("deletedRegion")).toObject();
                        if (path.isEmpty() || !deleted.contains(QStringLiteral("startLine")))
                            continue;
                        Edit e;
                        e.path = path;
                        regionOf(deleted, &e.startLine, &e.startColumn, &e.endLine, &e.endColumn);
                        e.text = rep.value(QStringLiteral("insertedContent")).toObject().value(QStringLiteral("text")).toString();
                        fix.edits << e;
                    }
                }
                if (!fix.edits.isEmpty())
                    i.fixes << fix;
            }
            out << i;
        }
    }
    return out;
}

QList<Issue> parseXml(const QByteArray &xml, const QString &root, QString *error)
{
    QList<Issue> out;
    QXmlStreamReader r(xml);
    Issue current;
    bool inIssue = false, located = false;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement() && r.name() == QLatin1String("issue")) {
            const QXmlStreamAttributes a = r.attributes();
            current = Issue();
            current.id = a.value(QLatin1String("id")).toString();
            current.severity = severityOf(a.value(QLatin1String("severity")).toString());
            current.message = a.value(QLatin1String("message")).toString().remove(QLatin1Char('`'));
            current.summary = a.value(QLatin1String("summary")).toString();
            current.explanation = a.value(QLatin1String("explanation")).toString().remove(QLatin1Char('`'));
            current.category = a.value(QLatin1String("category")).toString();
            current.url = a.value(QLatin1String("url")).toString();
            // errorLine2 marks the range under errorLine1 with "~": its length is the finding's.
            const QString marks = a.value(QLatin1String("errorLine2")).toString();
            const int first = int(marks.indexOf(QLatin1Char('~')));
            current.endColumn = first < 0 ? 0 : int(marks.lastIndexOf(QLatin1Char('~'))) - first + 1; // a length for now
            inIssue = true;
            located = false;
        } else if (inIssue && !located && r.isStartElement() && r.name() == QLatin1String("location")) {
            const QXmlStreamAttributes a = r.attributes();
            QString file = QDir::fromNativeSeparators(a.value(QLatin1String("file")).toString());
            if (QDir::isRelativePath(file))
                file = QDir::cleanPath(root + QLatin1Char('/') + file);
            current.path = file;
            current.line = a.value(QLatin1String("line")).toInt();
            current.column = a.value(QLatin1String("column")).toInt();
            located = true;
        } else if (inIssue && r.isEndElement() && r.name() == QLatin1String("issue")) {
            const int length = current.endColumn;
            current.endLine = current.line;
            current.endColumn = current.column > 0 && length > 0 ? current.column + length : current.column;
            if (located && !current.path.isEmpty())
                out << current;
            inIssue = false;
        }
    }
    if (r.hasError() && error)
        *error = r.errorString();
    return out;
}

// --- suppression ------------------------------------------------------------------------------------------------------

Suppress suppressionFor(const QString &path)
{
    const QString name = QFileInfo(path).fileName().toLower();
    if (name.endsWith(QLatin1String(".kt")) || name.endsWith(QLatin1String(".java")))
        return Suppress::Annotation;
    if (name.endsWith(QLatin1String(".xml")))
        return Suppress::ToolsIgnore;
    if (name.endsWith(QLatin1String(".gradle")) || name.endsWith(QLatin1String(".gradle.kts")) || name.endsWith(QLatin1String(".toml")))
        return Suppress::Comment;
    return Suppress::None;
}

namespace {

int lineStart(const QString &text, int line) // 1-based line → offset; -1 past the end
{
    int at = 0;
    for (int n = 1; n < line; ++n) {
        at = int(text.indexOf(QLatin1Char('\n'), at));
        if (at < 0)
            return -1;
        ++at;
    }
    return at;
}

QString indentOf(const QString &lineText)
{
    int n = 0;
    while (n < lineText.size() && (lineText.at(n) == QLatin1Char(' ') || lineText.at(n) == QLatin1Char('\t')))
        ++n;
    return lineText.left(n);
}

// The quoted ids of an existing @SuppressLint("A", "B") / tools:ignore="A,B" with `id` added; unchanged when present.
QString withId(const QString &list, const QString &id, bool xml)
{
    const QStringList ids = xml ? list.split(QLatin1Char(','), Qt::SkipEmptyParts) : QStringList();
    if (xml) {
        for (const QString &i : ids)
            if (i.trimmed() == id)
                return list;
        return list.isEmpty() ? id : list + QLatin1Char(',') + id;
    }
    if (list.contains(QLatin1Char('"') + id + QLatin1Char('"')))
        return list;
    return list.trimmed().isEmpty() ? QLatin1Char('"') + id + QLatin1Char('"') : list + QStringLiteral(", \"") + id + QLatin1Char('"');
}

QList<Change> suppressAnnotation(const QString &path, const QString &text, int line, const QString &id)
{
    const bool kotlin = path.endsWith(QLatin1String(".kt"));
    const QStringList lines = text.split(QLatin1Char('\n'));
    // The declaration the finding is in: the nearest line at or above it that declares a function, class, property or
    // local variable (an annotation on a local declaration suppresses only that statement).
    static const QRegularExpression kotlinDecl(QStringLiteral(R"(^\s*(?:@\w+(?:\([^)]*\))?\s+)*(?:(?:private|public|internal|protected|override|open|abstract|final|suspend|inline|data|sealed|enum|annotation|inner|lateinit|const|operator|infix|tailrec|external|value)\s+)*(?:fun|class|object|interface|val|var|constructor)\b)"));
    static const QRegularExpression javaDecl(QStringLiteral(R"(^\s*(?:@\w+(?:\([^)]*\))?\s+)*(?:(?:public|private|protected|static|final|abstract|synchronized|native|default)\s+)*(?:class|interface|enum|record|[\w<>\[\]?,. ]+\s+\w+\s*(?:\(|=|;)))"));
    static const QRegularExpression javaNot(QStringLiteral(R"(^\s*(?:return|new|throw|else|if|for|while|switch|case)\b)"));
    const QRegularExpression &decl = kotlin ? kotlinDecl : javaDecl;
    int at = -1;
    for (int n = qMin(line, int(lines.size())) - 1; n >= 0; --n) {
        if (decl.match(lines.at(n)).hasMatch() && (kotlin || !javaNot.match(lines.at(n)).hasMatch())) {
            at = n;
            break;
        }
    }
    if (at < 0)
        return {};
    QList<Change> out;
    // Already annotated just above (among other annotations): add the id there.
    static const QRegularExpression existing(QStringLiteral(R"(@SuppressLint\(([^)]*)\))"));
    bool merged = false;
    for (int n = at; n >= 0 && n >= at - 6; --n) {
        if (n < at && !lines.at(n).trimmed().startsWith(QLatin1Char('@')))
            break;
        const QRegularExpressionMatch m = existing.match(lines.at(n));
        if (m.hasMatch()) {
            const QString inner = m.captured(1);
            if (inner.trimmed().startsWith(QLatin1String("value"))) // @SuppressLint(value = …): leave it alone
                break;
            const QString now = withId(inner, id, false);
            if (now != inner)
                out << Change{lineStart(text, n + 1) + int(m.capturedStart(1)), int(m.capturedLength(1)), now};
            else
                return {}; // already suppressed there
            merged = true;
            break;
        }
    }
    if (!merged)
        out << Change{lineStart(text, at + 1), 0, indentOf(lines.at(at)) + QStringLiteral("@SuppressLint(\"%1\")\n").arg(id)};
    // The import, after the last import (else after the package line, else at the top).
    const QString import = kotlin ? QStringLiteral("import android.annotation.SuppressLint") : QStringLiteral("import android.annotation.SuppressLint;");
    static const QRegularExpression hasImport(QStringLiteral(R"((?m)^\s*import\s+android\.annotation\.(?:SuppressLint|\*)\b)"));
    if (!hasImport.match(text).hasMatch()) {
        static const QRegularExpression lastImport(QStringLiteral(R"((?m)^import\s.*$)"));
        static const QRegularExpression package(QStringLiteral(R"((?m)^package\s.*$)"));
        QRegularExpressionMatch m;
        QRegularExpressionMatchIterator it = lastImport.globalMatch(text);
        while (it.hasNext())
            m = it.next();
        if (m.hasMatch())
            out << Change{int(m.capturedEnd()), 0, QLatin1Char('\n') + import};
        else if (const QRegularExpressionMatch p = package.match(text); p.hasMatch())
            out << Change{int(p.capturedEnd()), 0, QStringLiteral("\n\n") + import};
        else
            out << Change{0, 0, import + QLatin1Char('\n')};
    }
    return out;
}

QList<Change> suppressXml(const QString &text, int line, int column, const QString &id)
{
    int offset = lineStart(text, line);
    if (offset < 0)
        return {};
    offset += qMax(0, column - 1);
    // The start tag around the position: the last "<name" before it that is not a closing tag, comment or declaration.
    int tag = -1;
    for (int i = qMin(offset, int(text.size()) - 1); i >= 0; --i) {
        if (text.at(i) != QLatin1Char('<'))
            continue;
        const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar();
        if (next == QLatin1Char('/') || next == QLatin1Char('!') || next == QLatin1Char('?'))
            continue;
        tag = i;
        break;
    }
    if (tag < 0)
        return {};
    static const QRegularExpression nameRe(QStringLiteral(R"(\G<([\w:.\-]+))"));
    const QRegularExpressionMatch nm = nameRe.match(text, tag);
    if (!nm.hasMatch())
        return {};
    const int nameEnd = int(nm.capturedEnd());
    // The tag's end ('>' outside quotes) bounds its attributes.
    int end = nameEnd;
    QChar quote;
    for (; end < text.size(); ++end) {
        const QChar c = text.at(end);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
        } else if (c == QLatin1Char('>')) {
            break;
        }
    }
    QList<Change> out;
    static const QRegularExpression ignoreRe(QStringLiteral(R"(\btools:ignore\s*=\s*"([^"]*)\")"));
    const QString attrs = text.mid(nameEnd, end - nameEnd);
    if (const QRegularExpressionMatch m = ignoreRe.match(attrs); m.hasMatch()) {
        const QString now = withId(m.captured(1), id, true);
        if (now == m.captured(1))
            return {};
        out << Change{nameEnd + int(m.capturedStart(1)), int(m.capturedLength(1)), now};
    } else {
        // On its own line like the element's other attributes when they are one per line, else after the name.
        static const QRegularExpression nextAttr(QStringLiteral(R"(\G[ \t]*\r?\n([ \t]+)\S)"));
        const QRegularExpressionMatch na = nextAttr.match(text, nameEnd);
        out << Change{nameEnd, 0, na.hasMatch() ? QStringLiteral("\n") + na.captured(1) + QStringLiteral("tools:ignore=\"%1\"").arg(id)
                                                : QStringLiteral(" tools:ignore=\"%1\"").arg(id)};
    }
    // xmlns:tools on the root element, next to xmlns:android in the same layout (own line or same line).
    if (!text.contains(QLatin1String("xmlns:tools="))) {
        static const QRegularExpression rootRe(QStringLiteral(R"(<(?![?!])([\w:.\-]+))"));
        const QRegularExpressionMatch rm = rootRe.match(text);
        if (rm.hasMatch()) {
            static const QRegularExpression androidNs(QStringLiteral(R"(\G[^>]*?(xmlns:android\s*=\s*"[^"]*"))"));
            const QRegularExpressionMatch an = androidNs.match(text, rm.capturedEnd());
            const QString decl = QStringLiteral("xmlns:tools=\"http://schemas.android.com/tools\"");
            if (an.hasMatch()) {
                const int lineBegin = int(text.lastIndexOf(QLatin1Char('\n'), an.capturedStart(1))) + 1;
                const QString before = text.mid(lineBegin, an.capturedStart(1) - lineBegin);
                out << Change{int(an.capturedEnd(1)), 0, before.trimmed().isEmpty() ? QStringLiteral("\n") + before + decl : QStringLiteral(" ") + decl};
            } else {
                out << Change{int(rm.capturedEnd()), 0, QLatin1Char(' ') + decl};
            }
        }
    }
    return out;
}

QList<Change> suppressComment(const QString &path, const QString &text, int line, const QString &id)
{
    const int at = lineStart(text, line);
    if (at < 0)
        return {};
    const int lineEnd = int(text.indexOf(QLatin1Char('\n'), at));
    const QString lineText = text.mid(at, lineEnd < 0 ? -1 : lineEnd - at);
    const QString marker = path.endsWith(QLatin1String(".toml")) ? QStringLiteral("#noinspection ") : QStringLiteral("//noinspection ");
    // Merge into a noinspection line right above.
    if (at > 0) {
        const int prevStart = int(text.lastIndexOf(QLatin1Char('\n'), at - 2)) + 1;
        QString prev = text.mid(prevStart, at - 1 - prevStart);
        if (prev.endsWith(QLatin1Char('\r')))
            prev.chop(1);
        const int m = int(prev.indexOf(marker.trimmed()));
        if (m >= 0 && prev.left(m).trimmed().isEmpty()) {
            const QStringList ids = prev.mid(m + marker.size()).split(QLatin1Char(','), Qt::SkipEmptyParts);
            for (const QString &i : ids)
                if (i.trimmed() == id)
                    return {};
            return {Change{prevStart + int(prev.size()), 0, QLatin1Char(',') + id}};
        }
    }
    return {Change{at, 0, indentOf(lineText) + marker + id + QLatin1Char('\n')}};
}

} // namespace

QList<Change> suppression(const QString &path, const QString &text, int line, int column, const QString &id)
{
    if (id.isEmpty() || line <= 0)
        return {};
    switch (suppressionFor(path)) {
    case Suppress::Annotation:
        return suppressAnnotation(path, text, line, id);
    case Suppress::ToolsIgnore:
        return suppressXml(text, line, column, id);
    case Suppress::Comment:
        return suppressComment(path, text, line, id);
    case Suppress::None:
        break;
    }
    return {};
}

QString applied(QString text, QList<Change> changes)
{
    std::sort(changes.begin(), changes.end(), [](const Change &a, const Change &b) { return a.position > b.position; });
    for (const Change &c : std::as_const(changes))
        text.replace(c.position, c.length, c.text);
    return text;
}

} // namespace AndroidLint
