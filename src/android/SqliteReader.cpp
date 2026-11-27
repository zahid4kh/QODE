#include "android/SqliteReader.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSet>

#include <cstring>
#include <functional>

namespace {

quint32 be32(const char *p)
{
    const auto *u = reinterpret_cast<const uchar *>(p);
    return quint32(u[0]) << 24 | quint32(u[1]) << 16 | quint32(u[2]) << 8 | u[3];
}
quint16 be16(const char *p)
{
    const auto *u = reinterpret_cast<const uchar *>(p);
    return quint16(u[0] << 8 | u[1]);
}

// SQLite's varint: 1–9 bytes, big-endian groups of 7 bits, the ninth byte whole. `n` gets the bytes used (0: past `end`).
qint64 varint(const char *p, const char *end, int *n)
{
    quint64 v = 0;
    for (int i = 0; i < 9; ++i) {
        if (p + i >= end) {
            *n = 0;
            return 0;
        }
        const uchar b = uchar(p[i]);
        if (i == 8) {
            v = (v << 8) | b;
            *n = 9;
            return qint64(v);
        }
        v = (v << 7) | (b & 0x7f);
        if (!(b & 0x80)) {
            *n = i + 1;
            return qint64(v);
        }
    }
    *n = 9;
    return qint64(v);
}

QString tr(const char *text) { return QCoreApplication::translate("SqliteReader", text); }

// The WAL's checksum over `data` (a multiple of 8 bytes), continued from s0 / s1.
void walChecksum(bool bigEndian, const char *data, int size, quint32 &s0, quint32 &s1)
{
    const auto *u = reinterpret_cast<const uchar *>(data);
    for (int i = 0; i + 8 <= size; i += 8) {
        quint32 x0, x1;
        if (bigEndian) {
            x0 = quint32(u[i]) << 24 | quint32(u[i + 1]) << 16 | quint32(u[i + 2]) << 8 | u[i + 3];
            x1 = quint32(u[i + 4]) << 24 | quint32(u[i + 5]) << 16 | quint32(u[i + 6]) << 8 | u[i + 7];
        } else {
            x0 = quint32(u[i + 3]) << 24 | quint32(u[i + 2]) << 16 | quint32(u[i + 1]) << 8 | u[i];
            x1 = quint32(u[i + 7]) << 24 | quint32(u[i + 6]) << 16 | quint32(u[i + 5]) << 8 | u[i + 4];
        }
        s0 += x0 + s1;
        s1 += x1 + s0;
    }
}

QString unquote(QString name)
{
    name = name.trimmed();
    if (name.size() >= 2
        && ((name.startsWith(QLatin1Char('"')) && name.endsWith(QLatin1Char('"'))) || (name.startsWith(QLatin1Char('`')) && name.endsWith(QLatin1Char('`')))
            || (name.startsWith(QLatin1Char('[')) && name.endsWith(QLatin1Char(']')))
            || (name.startsWith(QLatin1Char('\'')) && name.endsWith(QLatin1Char('\'')))))
        name = name.mid(1, name.size() - 2);
    return name;
}

// `text` split at top-level commas (not inside parentheses or quotes).
QStringList splitTopLevel(const QString &text)
{
    QStringList out;
    int depth = 0, start = 0;
    QChar quote;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`'))
            quote = c;
        else if (c == QLatin1Char('['))
            quote = QLatin1Char(']');
        else if (c == QLatin1Char('('))
            ++depth;
        else if (c == QLatin1Char(')'))
            --depth;
        else if (c == QLatin1Char(',') && depth == 0) {
            out << text.mid(start, i - start).trimmed();
            start = i + 1;
        }
    }
    out << text.mid(start).trimmed();
    return out;
}

// The first token of a column definition: a quoted name or a word.
QString firstToken(const QString &def, int *end)
{
    const QString s = def.trimmed();
    if (s.isEmpty()) {
        *end = 0;
        return QString();
    }
    const QChar c = s.at(0);
    QChar close;
    if (c == QLatin1Char('"') || c == QLatin1Char('`') || c == QLatin1Char('\''))
        close = c;
    else if (c == QLatin1Char('['))
        close = QLatin1Char(']');
    if (!close.isNull()) {
        const int e = s.indexOf(close, 1);
        *end = e < 0 ? int(s.size()) : e + 1;
        return unquote(s.left(*end));
    }
    int e = 0;
    while (e < s.size() && !s.at(e).isSpace())
        ++e;
    *end = e;
    return s.left(e);
}

} // namespace

QList<SqliteReader::Column> SqliteReader::parseColumns(const QString &createSql, bool *withoutRowid)
{
    QList<Column> cols;
    const int open = createSql.indexOf(QLatin1Char('('));
    const int close = createSql.lastIndexOf(QLatin1Char(')'));
    if (withoutRowid)
        *withoutRowid = createSql.mid(close + 1).contains(QRegularExpression(QStringLiteral(R"(\bWITHOUT\s+ROWID\b)"), QRegularExpression::CaseInsensitiveOption));
    if (open < 0 || close <= open)
        return cols;
    static const QRegularExpression constraint(QStringLiteral(R"(^(CONSTRAINT|PRIMARY|UNIQUE|CHECK|FOREIGN)\b)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression pkList(QStringLiteral(R"(^(?:CONSTRAINT\s+\S+\s+)?PRIMARY\s+KEY\s*\((.*)\))"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression stop(QStringLiteral(R"(\b(PRIMARY|NOT|NULL|UNIQUE|CHECK|DEFAULT|COLLATE|REFERENCES|GENERATED|AS|CONSTRAINT)\b)"),
                                         QRegularExpression::CaseInsensitiveOption);
    QStringList tablePk;
    for (const QString &def : splitTopLevel(createSql.mid(open + 1, close - open - 1))) {
        if (def.isEmpty())
            continue;
        if (constraint.match(def).hasMatch()) {
            const QRegularExpressionMatch m = pkList.match(def);
            if (m.hasMatch())
                for (const QString &n : splitTopLevel(m.captured(1)))
                    tablePk << unquote(n.section(QLatin1Char(' '), 0, 0));
            continue;
        }
        int end = 0;
        Column c;
        c.name = firstToken(def, &end);
        QString rest = def.trimmed().mid(end).trimmed();
        const QRegularExpressionMatch s = stop.match(rest);
        c.type = (s.hasMatch() ? rest.left(s.capturedStart()) : rest).trimmed();
        c.primaryKey = rest.contains(QRegularExpression(QStringLiteral(R"(\bPRIMARY\s+KEY\b)"), QRegularExpression::CaseInsensitiveOption));
        cols << c;
    }
    for (Column &c : cols)
        if (tablePk.contains(c.name, Qt::CaseInsensitive))
            c.primaryKey = true;
    return cols;
}

bool SqliteReader::open(const QByteArray &db, const QByteArray &wal, QString *error)
{
    m_db = db;
    m_walPages.clear();
    m_tables.clear();
    if (db.size() < 100 || !db.startsWith("SQLite format 3")) {
        if (error)
            *error = db.isEmpty() ? tr("The database file is empty") : tr("Not an SQLite database");
        return false;
    }
    const quint16 ps = be16(db.constData() + 16);
    m_pageSize = ps == 1 ? 65536 : ps;
    if (m_pageSize < 512 || (m_pageSize & (m_pageSize - 1))) {
        if (error)
            *error = tr("Damaged database header");
        return false;
    }
    m_usable = m_pageSize - uchar(db[20]);
    m_encoding = int(be32(db.constData() + 56));
    if (m_encoding < 1 || m_encoding > 3)
        m_encoding = 1;
    m_pageCount = quint32(db.size() / m_pageSize);

    // WAL: the committed frames of the current generation, newest copy of each page.
    if (wal.size() >= 32) {
        const quint32 magic = be32(wal.constData());
        const quint32 walPage = be32(wal.constData() + 8);
        if ((magic == 0x377f0682 || magic == 0x377f0683) && walPage == m_pageSize) {
            const bool big = magic == 0x377f0683;
            quint32 s0 = 0, s1 = 0;
            walChecksum(big, wal.constData(), 24, s0, s1);
            if (s0 == be32(wal.constData() + 24) && s1 == be32(wal.constData() + 28)) {
                const QByteArray salt = wal.mid(16, 8);
                QHash<quint32, QByteArray> pending;
                const qint64 frame = 24 + qint64(m_pageSize);
                for (qint64 off = 32; off + frame <= wal.size(); off += frame) {
                    const char *h = wal.constData() + off;
                    if (QByteArray::fromRawData(h + 8, 8) != salt)
                        break;
                    walChecksum(big, h, 8, s0, s1);
                    walChecksum(big, h + 24, int(m_pageSize), s0, s1);
                    if (s0 != be32(h + 16) || s1 != be32(h + 20))
                        break;
                    pending.insert(be32(h), QByteArray(h + 24, int(m_pageSize)));
                    if (const quint32 dbSize = be32(h + 4)) { // a commit: its pages count
                        for (auto it = pending.cbegin(); it != pending.cend(); ++it)
                            m_walPages.insert(it.key(), it.value());
                        pending.clear();
                        m_pageCount = dbSize;
                    }
                }
            }
        }
    }

    // The schema: page 1's table b-tree, rows (type, name, tbl_name, rootpage, sql).
    QList<Table> internal;
    const bool ok = walk(1, false, [&](const QByteArray &payload, qint64) {
        const QVariantList r = record(payload);
        if (r.size() < 5)
            return true;
        Table t;
        t.type = r.at(0).toString();
        t.name = r.at(1).toString();
        t.rootPage = quint32(r.at(3).toLongLong());
        t.sql = r.at(4).toString();
        if (t.type != QLatin1String("table") && t.type != QLatin1String("view"))
            return true;
        t.columns = parseColumns(t.sql, &t.withoutRowid);
        if (!t.withoutRowid) {
            int pks = 0, idx = -1;
            for (int i = 0; i < t.columns.size(); ++i)
                if (t.columns.at(i).primaryKey) {
                    ++pks;
                    idx = i;
                }
            if (pks == 1 && t.columns.at(idx).type.compare(QLatin1String("INTEGER"), Qt::CaseInsensitive) == 0)
                t.rowidColumn = idx;
        }
        if (t.name.startsWith(QLatin1String("sqlite_")) || t.name == QLatin1String("room_master_table") || t.name == QLatin1String("android_metadata"))
            internal << t;
        else
            m_tables << t;
        return true;
    }, error);
    if (!ok)
        return false;
    std::sort(m_tables.begin(), m_tables.end(), [](const Table &a, const Table &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    m_tables << internal;
    return true;
}

const SqliteReader::Table *SqliteReader::table(const QString &name) const
{
    for (const Table &t : m_tables)
        if (t.name == name)
            return &t;
    return nullptr;
}

QByteArray SqliteReader::page(quint32 number) const
{
    if (number == 0 || number > m_pageCount)
        return QByteArray();
    if (const auto it = m_walPages.constFind(number); it != m_walPages.constEnd())
        return *it;
    const qint64 off = qint64(number - 1) * m_pageSize;
    if (off + m_pageSize > m_db.size())
        return QByteArray();
    return QByteArray::fromRawData(m_db.constData() + off, int(m_pageSize));
}

QByteArray SqliteReader::payloadOf(const QByteArray &pg, int offset, qint64 payloadSize, bool index, QString *error) const
{
    const qint64 u = m_usable;
    const qint64 x = index ? ((u - 12) * 64 / 255) - 23 : u - 35;
    qint64 local = payloadSize;
    if (payloadSize > x) {
        const qint64 m = ((u - 12) * 32 / 255) - 23;
        const qint64 k = m + ((payloadSize - m) % (u - 4));
        local = k <= x ? k : m;
    }
    if (offset + local > pg.size()) {
        if (error)
            *error = tr("Damaged database page");
        return QByteArray();
    }
    QByteArray out(pg.constData() + offset, int(local));
    if (local == payloadSize)
        return out;
    if (offset + local + 4 > pg.size())
        return QByteArray();
    quint32 next = be32(pg.constData() + offset + local);
    int guard = 0;
    while (next && out.size() < payloadSize && guard++ < 1000000) {
        const QByteArray ov = page(next);
        if (ov.size() < 4) {
            if (error)
                *error = tr("Damaged overflow page");
            return QByteArray();
        }
        const qint64 take = qMin<qint64>(payloadSize - out.size(), u - 4);
        out.append(ov.constData() + 4, int(take));
        next = be32(ov.constData());
    }
    return out;
}

bool SqliteReader::walk(quint32 root, bool index, const std::function<bool(const QByteArray &, qint64)> &visit, QString *error) const
{
    QSet<quint32> seen;
    std::function<bool(quint32, int)> go = [&](quint32 number, int depth) -> bool {
        if (depth > 40 || seen.contains(number)) {
            if (error)
                *error = tr("Damaged database: a page loop");
            return false;
        }
        seen.insert(number);
        const QByteArray pg = page(number);
        if (pg.isEmpty()) {
            if (error)
                *error = tr("Page %1 is missing from the copy").arg(number);
            return false;
        }
        const int h = number == 1 ? 100 : 0;
        const char *base = pg.constData();
        const char *end = base + pg.size();
        const uchar type = uchar(pg[h]);
        const int cells = be16(base + h + 3);
        const bool interior = type == 2 || type == 5;
        if (type != 2 && type != 5 && type != 10 && type != 13) {
            if (error)
                *error = tr("Damaged database page %1").arg(number);
            return false;
        }
        const int ptrs = h + (interior ? 12 : 8);
        for (int i = 0; i < cells; ++i) {
            const int cell = be16(base + ptrs + i * 2);
            if (cell <= 0 || cell >= pg.size())
                return false;
            const char *p = base + cell;
            int n = 0;
            if (type == 5) { // table interior: child, key
                if (!go(be32(p), depth + 1))
                    return false;
                continue;
            }
            if (type == 2) { // index interior: child, payload (a row of a WITHOUT ROWID table)
                if (!go(be32(p), depth + 1))
                    return false;
                p += 4;
            }
            const qint64 size = varint(p, end, &n);
            if (!n)
                return false;
            p += n;
            qint64 rowid = 0;
            if (type == 13) {
                rowid = varint(p, end, &n);
                if (!n)
                    return false;
                p += n;
            }
            const QByteArray payload = payloadOf(pg, int(p - base), size, index, error);
            if (payload.size() != size)
                return false;
            if (!visit(payload, rowid))
                return true;
        }
        if (interior)
            return go(be32(base + h + 8), depth + 1);
        return true;
    };
    return go(root, 0);
}

QVariantList SqliteReader::record(const QByteArray &payload) const
{
    QVariantList out;
    const char *base = payload.constData();
    const char *end = base + payload.size();
    int n = 0;
    const qint64 headerSize = varint(base, end, &n);
    if (!n || headerSize > payload.size())
        return out;
    const char *h = base + n;
    const char *body = base + headerSize;
    while (h < base + headerSize) {
        const qint64 st = varint(h, base + headerSize, &n);
        if (!n)
            break;
        h += n;
        auto intOf = [&](int bytes) -> QVariant {
            if (body + bytes > end)
                return QVariant();
            qint64 v = qint8(body[0]);
            for (int i = 1; i < bytes; ++i)
                v = (v << 8) | uchar(body[i]);
            body += bytes;
            return QVariant(v);
        };
        switch (st) {
        case 0: out << QVariant(); break;
        case 1: out << intOf(1); break;
        case 2: out << intOf(2); break;
        case 3: out << intOf(3); break;
        case 4: out << intOf(4); break;
        case 5: out << intOf(6); break;
        case 6: out << intOf(8); break;
        case 7: {
            if (body + 8 > end) {
                out << QVariant();
                break;
            }
            quint64 bits = 0;
            for (int i = 0; i < 8; ++i)
                bits = (bits << 8) | uchar(body[i]);
            double d;
            std::memcpy(&d, &bits, 8);
            body += 8;
            out << QVariant(d);
            break;
        }
        case 8: out << QVariant(qint64(0)); break;
        case 9: out << QVariant(qint64(1)); break;
        default: {
            if (st < 12) {
                out << QVariant();
                break;
            }
            const qint64 len = (st - (st % 2 ? 13 : 12)) / 2;
            if (body + len > end) {
                out << QVariant();
                body = end;
                break;
            }
            if (st % 2 == 0)
                out << QVariant(QByteArray(body, int(len)));
            else if (m_encoding == 1)
                out << QVariant(QString::fromUtf8(body, int(len)));
            else {
                QString s(int(len / 2), Qt::Uninitialized);
                for (int i = 0; i < len / 2; ++i) {
                    const uchar a = uchar(body[i * 2]), b = uchar(body[i * 2 + 1]);
                    s[i] = QChar(m_encoding == 2 ? ushort(a | b << 8) : ushort(a << 8 | b));
                }
                out << QVariant(s);
            }
            body += len;
        }
        }
    }
    return out;
}

bool SqliteReader::rows(const Table &t, int offset, int limit, QList<QVariantList> *out, qint64 *total, QString *error) const
{
    qint64 count = 0;
    if (t.type != QLatin1String("table") || t.rootPage == 0) {
        if (total)
            *total = 0;
        return true;
    }
    // WITHOUT ROWID: the record holds the primary key columns first, then the others in declaration order.
    QList<int> order;
    if (t.withoutRowid) {
        for (int i = 0; i < t.columns.size(); ++i)
            if (t.columns.at(i).primaryKey)
                order << i;
        for (int i = 0; i < t.columns.size(); ++i)
            if (!t.columns.at(i).primaryKey)
                order << i;
    }
    const bool ok = walk(t.rootPage, t.withoutRowid, [&](const QByteArray &payload, qint64 rowid) {
        if (count >= offset && count < qint64(offset) + limit) {
            QVariantList r = record(payload);
            if (t.withoutRowid) {
                QVariantList ordered;
                for (int i = 0; i < t.columns.size(); ++i)
                    ordered << QVariant();
                for (int i = 0; i < r.size() && i < order.size(); ++i)
                    ordered[order.at(i)] = r.at(i);
                r = ordered;
            } else {
                while (r.size() < t.columns.size())
                    r << QVariant();
                if (t.rowidColumn >= 0 && t.rowidColumn < r.size() && r.at(t.rowidColumn).isNull())
                    r[t.rowidColumn] = QVariant(rowid);
            }
            out->append(r);
        }
        ++count;
        return true;
    }, error);
    if (total)
        *total = count;
    return ok;
}

QByteArray SqliteReader::consolidated() const
{
    QByteArray out = m_db.left(qint64(m_pageCount) * m_pageSize);
    if (out.size() < qint64(m_pageCount) * m_pageSize)
        out.append(QByteArray(int(qint64(m_pageCount) * m_pageSize - out.size()), '\0'));
    for (auto it = m_walPages.cbegin(); it != m_walPages.cend(); ++it)
        if (it.key() >= 1 && it.key() <= m_pageCount)
            std::memcpy(out.data() + qint64(it.key() - 1) * m_pageSize, it.value().constData(), m_pageSize);
    if (out.size() >= 100) {
        out[18] = 1; // file format write / read version: 1 rollback journal, 2 WAL
        out[19] = 1;
        // the header's page count (28) must match the file, else SQLite ignores it and uses the size anyway
        const quint32 n = m_pageCount;
        out[28] = char(n >> 24);
        out[29] = char(n >> 16);
        out[30] = char(n >> 8);
        out[31] = char(n);
    }
    return out;
}
