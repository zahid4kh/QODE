#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

class QIODevice;

// Reads a zip (jar, aar, apk, aab) entry by entry with zlib: the list from the central directory, and one entry (stored
// or deflated) at a time. Works on any seekable device, so a jar inside an aar can be read from memory (QBuffer). No
// zip64, no encryption. ZipExtract unpacks whole archives.
namespace ZipReader {

struct Entry {
    QString name;
    quint16 method = 0;         // 0 stored, 8 deflated
    quint32 crc = 0;
    quint32 compressedSize = 0; // the bytes it takes in the archive
    quint32 size = 0;           // unpacked
    quint32 localOffset = 0;
};

bool list(QIODevice *zip, QList<Entry> *out, QString *error = nullptr);
bool list(const QString &path, QList<Entry> *out, QString *error = nullptr);

// One entry's bytes; entries larger than `maxSize` are refused.
bool read(QIODevice *zip, const Entry &entry, QByteArray *out, QString *error = nullptr, qint64 maxSize = 256ll * 1024 * 1024);
bool read(const QString &path, const QString &name, QByteArray *out, QString *error = nullptr, qint64 maxSize = 256ll * 1024 * 1024);

} // namespace ZipReader
