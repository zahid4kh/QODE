#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>

// A read-only SQLite database file (Qt Core, no SQLite library): the App Data window shows an app's Room / SQLite
// databases copied from the device with it. Reads the file format directly: the schema (sqlite_schema), table b-trees
// (rowid tables) and index b-trees (WITHOUT ROWID tables), overflow pages, records, UTF-8 / UTF-16 text. A database in
// WAL mode (Room's default) has its newest changes in the -wal file; the committed frames of it are applied on top of
// the file (frames checked by salt and checksum, as SQLite does), so what the app wrote last shows even before SQLite
// checkpointed it.
class SqliteReader
{
public:
    struct Column {
        QString name, type;
        bool primaryKey = false;
    };
    struct Table {
        QString name, type, sql; // type: "table" or "view"
        quint32 rootPage = 0;
        bool withoutRowid = false;
        int rowidColumn = -1;    // the INTEGER PRIMARY KEY column (stores the rowid), -1 when none
        QList<Column> columns;
    };

    // `wal`: the -wal file's bytes ("" when there is none). False with `error` set when `db` is not an SQLite file.
    bool open(const QByteArray &db, const QByteArray &wal, QString *error);

    QList<Table> tables() const { return m_tables; } // tables and views (sqlite_ internals and Room's room_master_table last)
    const Table *table(const QString &name) const;

    // Rows of `table` from `offset` (a page of `limit` rows); each value is null, qint64, double, QString or QByteArray.
    // `total` gets the table's row count. False with `error` on a damaged file.
    bool rows(const Table &table, int offset, int limit, QList<QVariantList> *out, qint64 *total, QString *error) const;

    // The database as one file without the WAL (its committed pages applied, journal mode set back to rollback), for
    // "Save a Copy…": opens in any SQLite tool.
    QByteArray consolidated() const;

    // Column definitions of a CREATE TABLE statement.
    static QList<Column> parseColumns(const QString &createSql, bool *withoutRowid = nullptr);

private:
    QByteArray page(quint32 number) const;
    bool walk(quint32 root, bool index, const std::function<bool(const QByteArray &payload, qint64 rowid)> &visit, QString *error) const;
    QByteArray payloadOf(const QByteArray &pg, int offset, qint64 payloadSize, bool index, QString *error) const;
    QVariantList record(const QByteArray &payload) const;

    QByteArray m_db;
    QHash<quint32, QByteArray> m_walPages;
    quint32 m_pageSize = 4096, m_usable = 4096, m_pageCount = 0;
    int m_encoding = 1; // 1 UTF-8, 2 UTF-16le, 3 UTF-16be
    QList<Table> m_tables;
};
