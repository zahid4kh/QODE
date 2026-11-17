#include "filesystem/ZipExtract.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <zlib.h>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("ZipExtract", text);
}

quint16 u16(const QByteArray &b, qsizetype off)
{
    return quint16(quint8(b[off])) | quint16(quint8(b[off + 1])) << 8;
}

quint32 u32(const QByteArray &b, qsizetype off)
{
    return quint32(u16(b, off)) | quint32(u16(b, off + 2)) << 16;
}

// A name that stays inside the target folder: relative, no "..", no drive letter, '/' separators.
bool safeName(const QString &name)
{
    if (name.isEmpty() || name.startsWith(QLatin1Char('/')) || name.startsWith(QLatin1Char('\\')) || name.contains(QLatin1Char(':')))
        return false;
    for (const QString &part : QString(name).replace(QLatin1Char('\\'), QLatin1Char('/')).split(QLatin1Char('/'), Qt::SkipEmptyParts))
        if (part == QLatin1String(".."))
            return false;
    return true;
}

} // namespace

namespace ZipExtract {

bool extract(const QString &zip, const QString &dir, QString *error, const std::function<bool(qint64, qint64)> &progress)
{
    QString ignored;
    QString &err = error ? *error : ignored;
    QFile f(zip);
    if (!f.open(QIODevice::ReadOnly)) {
        err = tr("Cannot open %1: %2").arg(QDir::toNativeSeparators(zip), f.errorString());
        return false;
    }
    // End of central directory: the last 22 bytes plus an optional comment of up to 64 KiB.
    const qint64 size = f.size();
    const qint64 tail = qMin<qint64>(size, 22 + 65535);
    f.seek(size - tail);
    const QByteArray end = f.read(tail);
    qsizetype eocd = -1;
    for (qsizetype i = end.size() - 22; i >= 0; --i)
        if (u32(end, i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd < 0) {
        err = tr("%1 is not a zip archive.").arg(QFileInfo(zip).fileName());
        return false;
    }
    const quint32 cdSize = u32(end, eocd + 12), cdOffset = u32(end, eocd + 16);
    if (cdOffset == 0xFFFFFFFFu || cdSize == 0xFFFFFFFFu || qint64(cdOffset) + cdSize > size) {
        err = tr("%1 is a zip64 archive, which QODE cannot unpack.").arg(QFileInfo(zip).fileName());
        return false;
    }
    f.seek(cdOffset);
    const QByteArray cd = f.read(cdSize);
    const QDir out(dir);
    QByteArray in(256 * 1024, Qt::Uninitialized), buf(256 * 1024, Qt::Uninitialized);
    qint64 done = 0;
    qsizetype p = 0;
    while (p + 46 <= cd.size() && u32(cd, p) == 0x02014b50) {
        const quint16 madeBy = u16(cd, p + 4), flags = u16(cd, p + 8), method = u16(cd, p + 10);
        const quint32 crcWanted = u32(cd, p + 16), compSize = u32(cd, p + 20), rawSize = u32(cd, p + 24);
        const quint16 nameLen = u16(cd, p + 28), extraLen = u16(cd, p + 30), commentLen = u16(cd, p + 32);
        const quint32 attrs = u32(cd, p + 38), local = u32(cd, p + 42);
        if (p + 46 + nameLen > cd.size())
            break;
        const QString name = QString::fromUtf8(cd.constData() + p + 46, nameLen);
        p += 46 + nameLen + extraLen + commentLen;

        if (!safeName(name)) {
            err = tr("The archive holds an unsafe entry name: %1").arg(name);
            return false;
        }
        const bool unixHost = (madeBy >> 8) == 3;
        const quint32 mode = unixHost ? attrs >> 16 : 0;
        if ((mode & 0170000) == 0120000) {
            err = tr("The archive holds a symbolic link (%1), which QODE does not unpack.").arg(name);
            return false;
        }
        const QString target = out.filePath(name);
        if (name.endsWith(QLatin1Char('/'))) {
            if (!QDir().mkpath(target)) {
                err = tr("Cannot create %1").arg(QDir::toNativeSeparators(target));
                return false;
            }
            continue;
        }
        if (flags & 1) {
            err = tr("%1 is encrypted.").arg(name);
            return false;
        }
        if (method != 0 && method != 8) {
            err = tr("%1 uses a compression method QODE cannot unpack (%2).").arg(name).arg(method);
            return false;
        }
        f.seek(local);
        const QByteArray lh = f.read(30);
        if (lh.size() < 30 || u32(lh, 0) != 0x04034b50) {
            err = tr("The archive is corrupt (entry %1).").arg(name);
            return false;
        }
        f.seek(qint64(local) + 30 + u16(lh, 26) + u16(lh, 28));
        QDir().mkpath(QFileInfo(target).absolutePath());
        QFile o(target);
        if (!o.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            err = tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(target), o.errorString());
            return false;
        }

        z_stream z{};
        if (method == 8 && inflateInit2(&z, -MAX_WBITS) != Z_OK) {
            err = tr("zlib failure");
            return false;
        }
        quint32 crc = quint32(crc32(0, nullptr, 0));
        quint32 left = compSize, written = 0;
        bool ok = true, streamEnd = method == 0 && compSize == 0;
        while (left > 0 && ok) {
            const qint64 n = f.read(in.data(), qMin<qint64>(in.size(), left));
            if (n <= 0) {
                ok = false;
                break;
            }
            left -= quint32(n);
            done += n;
            if (method == 0) {
                crc = quint32(crc32(crc, reinterpret_cast<const Bytef *>(in.constData()), uInt(n)));
                ok = o.write(in.constData(), n) == n;
                written += quint32(n);
                streamEnd = left == 0;
            } else {
                z.next_in = reinterpret_cast<Bytef *>(in.data());
                z.avail_in = uInt(n);
                while (z.avail_in > 0 && ok && !streamEnd) {
                    z.next_out = reinterpret_cast<Bytef *>(buf.data());
                    z.avail_out = uInt(buf.size());
                    const int rc = inflate(&z, Z_NO_FLUSH);
                    if (rc != Z_OK && rc != Z_STREAM_END) {
                        ok = false;
                        break;
                    }
                    const qsizetype got = buf.size() - qsizetype(z.avail_out);
                    crc = quint32(crc32(crc, reinterpret_cast<const Bytef *>(buf.constData()), uInt(got)));
                    ok = o.write(buf.constData(), got) == got;
                    written += quint32(got);
                    streamEnd = rc == Z_STREAM_END;
                }
            }
            if (progress && !progress(done, size)) {
                if (method == 8)
                    inflateEnd(&z);
                err = tr("Cancelled");
                return false;
            }
        }
        if (method == 8)
            inflateEnd(&z);
        o.close();
        if (!ok || !streamEnd || written != rawSize || crc != crcWanted) {
            err = tr("The archive is corrupt (entry %1).").arg(name);
            return false;
        }
        if (mode & 0111) // executable for someone: keep it so (the Windows half has no such bits and ignores this)
            o.setPermissions(o.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser
                             | ((mode & 0010) ? QFileDevice::ExeGroup : QFileDevice::Permissions())
                             | ((mode & 0001) ? QFileDevice::ExeOther : QFileDevice::Permissions()));
    }
    return true;
}

} // namespace ZipExtract
