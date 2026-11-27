#include "android/DexSize.h"

#include <QCoreApplication>
#include <QHash>

namespace DexSize {

namespace {

struct Reader {
    const QByteArray &d;
    bool ok = true;
    quint32 u32(qint64 off)
    {
        if (off < 0 || off + 4 > d.size()) {
            ok = false;
            return 0;
        }
        const auto *p = reinterpret_cast<const uchar *>(d.constData() + off);
        return quint32(p[0]) | quint32(p[1]) << 8 | quint32(p[2]) << 16 | quint32(p[3]) << 24;
    }
    quint16 u16(qint64 off)
    {
        if (off < 0 || off + 2 > d.size()) {
            ok = false;
            return 0;
        }
        const auto *p = reinterpret_cast<const uchar *>(d.constData() + off);
        return quint16(p[0] | p[1] << 8);
    }
    quint32 uleb(qint64 &off)
    {
        quint32 v = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            if (off >= d.size()) {
                ok = false;
                return 0;
            }
            const uchar b = uchar(d[int(off++)]);
            v |= quint32(b & 0x7f) << shift;
            if (!(b & 0x80))
                break;
        }
        return v;
    }
    qint32 sleb(qint64 &off)
    {
        qint32 v = 0;
        int shift = 0;
        uchar b = 0;
        do {
            if (off >= d.size()) {
                ok = false;
                return 0;
            }
            b = uchar(d[int(off++)]);
            v |= qint32(b & 0x7f) << shift;
            shift += 7;
        } while ((b & 0x80) && shift < 35);
        if (shift < 32 && (b & 0x40))
            v |= -(qint32(1) << shift);
        return v;
    }
    // A string_data_item: uleb128 UTF-16 length, then MUTF-8 up to a NUL.
    QString string(quint32 dataOff)
    {
        qint64 p = dataOff;
        uleb(p);
        const int start = int(p);
        const int end = d.indexOf('\0', start);
        if (!ok || end < 0)
            return QString();
        return QString::fromUtf8(d.constData() + start, end - start);
    }
};

// The bytes of a code_item at `off`: header, instructions, try items and their handler list.
qint64 codeSize(Reader &r, qint64 off)
{
    const quint16 tries = r.u16(off + 6);
    const quint32 insns = r.u32(off + 12);
    qint64 p = off + 16 + qint64(insns) * 2;
    if (tries == 0 || !r.ok)
        return p - off;
    if (insns & 1)
        p += 2;
    p += qint64(tries) * 8;
    const quint32 lists = r.uleb(p);
    for (quint32 i = 0; i < lists && r.ok; ++i) {
        const qint32 n = r.sleb(p);
        for (qint32 k = 0; k < qAbs(n) && r.ok; ++k) {
            r.uleb(p);
            r.uleb(p);
        }
        if (n <= 0)
            r.uleb(p);
    }
    return p - off;
}

// "Lcom/app/User;" → "com.app.User"
QString javaName(const QString &descriptor)
{
    if (descriptor.size() < 3 || !descriptor.startsWith(QLatin1Char('L')) || !descriptor.endsWith(QLatin1Char(';')))
        return descriptor;
    return descriptor.mid(1, descriptor.size() - 2).replace(QLatin1Char('/'), QLatin1Char('.'));
}

} // namespace

QList<Class> classes(const QByteArray &dex, QString *error)
{
    QList<Class> out;
    Reader r{dex};
    if (dex.size() < 0x70 || !dex.startsWith("dex\n")) {
        if (error)
            *error = QCoreApplication::translate("DexSize", "Not a dex file");
        return out;
    }
    const quint32 stringIdsOff = r.u32(60), typeIdsSize = r.u32(64), typeIdsOff = r.u32(68);
    const quint32 fieldIdsSize = r.u32(80), fieldIdsOff = r.u32(84), methodIdsSize = r.u32(88), methodIdsOff = r.u32(92);
    const quint32 classDefsSize = r.u32(96), classDefsOff = r.u32(100);
    if (!r.ok || qint64(classDefsOff) + qint64(classDefsSize) * 32 > dex.size()) {
        if (error)
            *error = QCoreApplication::translate("DexSize", "Damaged dex file");
        return out;
    }
    // Ids declared per class (type index → count): 8 bytes each.
    QHash<quint32, int> fieldIds, methodIds;
    for (quint32 i = 0; i < fieldIdsSize; ++i)
        ++fieldIds[r.u16(fieldIdsOff + qint64(i) * 8)];
    for (quint32 i = 0; i < methodIdsSize; ++i)
        ++methodIds[r.u16(methodIdsOff + qint64(i) * 8)];

    QList<qint64> owned;
    owned.reserve(int(classDefsSize));
    out.reserve(int(classDefsSize));
    qint64 ownedTotal = 0;
    for (quint32 i = 0; i < classDefsSize && r.ok; ++i) {
        const qint64 def = classDefsOff + qint64(i) * 32;
        const quint32 typeIdx = r.u32(def);
        const quint32 classDataOff = r.u32(def + 24), staticValuesOff = r.u32(def + 28);
        Class c;
        if (typeIdx < typeIdsSize)
            c.name = javaName(r.string(r.u32(stringIdsOff + qint64(r.u32(typeIdsOff + qint64(typeIdx) * 4)) * 4)));
        qint64 bytes = 32 + qint64(fieldIds.value(typeIdx)) * 8 + qint64(methodIds.value(typeIdx)) * 8;
        if (classDataOff) {
            qint64 p = classDataOff;
            const quint32 sf = r.uleb(p), inf = r.uleb(p), dm = r.uleb(p), vm = r.uleb(p);
            for (quint32 k = 0; k < sf + inf && r.ok; ++k) {
                r.uleb(p);
                r.uleb(p);
            }
            for (quint32 k = 0; k < dm + vm && r.ok; ++k) {
                r.uleb(p);
                r.uleb(p);
                const quint32 code = r.uleb(p);
                if (code)
                    bytes += codeSize(r, code);
            }
            bytes += p - classDataOff;
            c.methods = int(dm + vm);
        }
        if (staticValuesOff) {
            // encoded_array: a rough share (the values' bytes are not walked).
            qint64 p = staticValuesOff;
            bytes += 1 + qint64(r.uleb(p)) * 2;
        }
        if (!r.ok)
            break;
        owned.append(bytes);
        ownedTotal += bytes;
        out.append(c);
    }
    if (!r.ok && out.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("DexSize", "Damaged dex file");
        return out;
    }
    // The shared part, split in proportion; the rounding rest goes to the largest class.
    const qint64 total = dex.size();
    qint64 given = 0;
    int largest = -1;
    for (int i = 0; i < out.size(); ++i) {
        out[i].size = ownedTotal > 0 ? qint64(double(owned.at(i)) * double(total) / double(ownedTotal)) : 0;
        given += out.at(i).size;
        if (largest < 0 || out.at(i).size > out.at(largest).size)
            largest = i;
    }
    if (largest >= 0)
        out[largest].size += total - given;
    return out;
}

} // namespace DexSize
