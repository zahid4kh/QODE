#include "filesystem/ZipReader.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>

#include <zlib.h>

namespace ZipReader {

namespace {

quint16 u16(const QByteArray &b, int off) { return quint16(quint8(b[off])) | quint16(quint8(b[off + 1])) << 8; }
quint32 u32(const QByteArray &b, int off) { return quint32(u16(b, off)) | quint32(u16(b, off + 2)) << 16; }

void fail(QString *error, const QString &text)
{
    if (error)
        *error = text;
}

} // namespace

bool list(QIODevice *zip, QList<Entry> *out, QString *error)
{
    const qint64 size = zip->size();
    const qint64 tail = qMin<qint64>(size, 22 + 65535);
    if (tail < 22 || !zip->seek(size - tail)) {
        fail(error, QCoreApplication::translate("ZipReader", "Not a zip file"));
        return false;
    }
    const QByteArray end = zip->read(tail);
    int eocd = -1;
    for (int i = int(end.size()) - 22; i >= 0; --i)
        if (u32(end, i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd < 0) {
        fail(error, QCoreApplication::translate("ZipReader", "Not a zip file"));
        return false;
    }
    const quint32 cdSize = u32(end, eocd + 12), cdOffset = u32(end, eocd + 16);
    if (cdOffset == 0xFFFFFFFFu || cdSize == 0xFFFFFFFFu || qint64(cdOffset) + cdSize > size) {
        fail(error, QCoreApplication::translate("ZipReader", "zip64 archives are not supported"));
        return false;
    }
    zip->seek(cdOffset);
    const QByteArray cd = zip->read(cdSize);
    int p = 0;
    while (p + 46 <= cd.size() && u32(cd, p) == 0x02014b50) {
        const quint16 nameLen = u16(cd, p + 28), extraLen = u16(cd, p + 30), commentLen = u16(cd, p + 32);
        if (p + 46 + nameLen > cd.size())
            break;
        Entry e;
        e.name = QString::fromUtf8(cd.constData() + p + 46, nameLen);
        e.method = u16(cd, p + 10);
        e.crc = u32(cd, p + 16);
        e.compressedSize = u32(cd, p + 20);
        e.size = u32(cd, p + 24);
        e.localOffset = u32(cd, p + 42);
        out->append(e);
        p += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool list(const QString &path, QList<Entry> *out, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        fail(error, QCoreApplication::translate("ZipReader", "Cannot open %1").arg(path));
        return false;
    }
    return list(&f, out, error);
}

bool read(QIODevice *zip, const Entry &entry, QByteArray *out, QString *error, qint64 maxSize)
{
    if (qint64(entry.size) > maxSize) {
        fail(error, QCoreApplication::translate("ZipReader", "%1 is too large").arg(entry.name));
        return false;
    }
    if (!zip->seek(entry.localOffset)) {
        fail(error, QCoreApplication::translate("ZipReader", "Corrupt zip entry"));
        return false;
    }
    const QByteArray lh = zip->read(30);
    if (lh.size() < 30 || u32(lh, 0) != 0x04034b50) {
        fail(error, QCoreApplication::translate("ZipReader", "Corrupt zip entry"));
        return false;
    }
    zip->seek(qint64(entry.localOffset) + 30 + u16(lh, 26) + u16(lh, 28));
    const QByteArray data = zip->read(entry.compressedSize);
    if (data.size() != qint64(entry.compressedSize)) {
        fail(error, QCoreApplication::translate("ZipReader", "Corrupt zip entry"));
        return false;
    }
    if (entry.method == 0) {
        *out = data;
        return true;
    }
    if (entry.method != 8) {
        fail(error, QCoreApplication::translate("ZipReader", "Unsupported compression method"));
        return false;
    }
    out->resize(int(entry.size));
    z_stream z{};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) {
        fail(error, QStringLiteral("zlib failure"));
        return false;
    }
    z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
    z.avail_in = uInt(data.size());
    z.next_out = reinterpret_cast<Bytef *>(out->data());
    z.avail_out = uInt(out->size());
    const int rc = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    if (rc != Z_STREAM_END && !(rc == Z_BUF_ERROR && entry.size == 0)) {
        fail(error, QCoreApplication::translate("ZipReader", "Corrupt zip entry"));
        return false;
    }
    return true;
}

bool read(const QString &path, const QString &name, QByteArray *out, QString *error, qint64 maxSize)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        fail(error, QCoreApplication::translate("ZipReader", "Cannot open %1").arg(path));
        return false;
    }
    QList<Entry> entries;
    if (!list(&f, &entries, error))
        return false;
    for (const Entry &e : std::as_const(entries))
        if (e.name == name)
            return read(&f, e, out, error, maxSize);
    fail(error, QCoreApplication::translate("ZipReader", "%1 is not in %2").arg(name, QFileInfo(path).fileName()));
    return false;
}

} // namespace ZipReader
