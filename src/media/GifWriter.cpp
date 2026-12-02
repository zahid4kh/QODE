#include "media/GifWriter.h"

#include <QHash>
#include <QRect>
#include <QVector>

#include <algorithm>
#include <climits>

namespace {
const int kTransparent = 255;

// 5 bits per channel: the colour key that quantisation works on.
inline int key15(QRgb c)
{
    return ((qRed(c) >> 3) << 10) | ((qGreen(c) >> 3) << 5) | (qBlue(c) >> 3);
}

struct Box {
    QVector<int> keys; // colour keys with their counts in `hist`
    qint64 weight = 0;
};

// Median cut over the frame's 15-bit colours (counted in `hist`) to at most `maxColors` colours.
QVector<QRgb> medianCut(const QVector<int> &used, const QVector<int> &hist, int maxColors)
{
    QList<Box> boxes;
    Box all;
    all.keys = used;
    for (int k : used)
        all.weight += hist[k];
    boxes << all;
    auto channel = [](int k, int c) { return (k >> (10 - 5 * c)) & 31; };
    while (boxes.size() < maxColors) {
        // The box with the widest channel range times its weight.
        int pick = -1, pickChannel = 0;
        qint64 pickScore = 0;
        for (int i = 0; i < boxes.size(); ++i) {
            const Box &b = boxes.at(i);
            if (b.keys.size() < 2)
                continue;
            for (int c = 0; c < 3; ++c) {
                int lo = 31, hi = 0;
                for (int k : b.keys) {
                    lo = qMin(lo, channel(k, c));
                    hi = qMax(hi, channel(k, c));
                }
                const qint64 score = qint64(hi - lo) * (b.weight + 1);
                if (hi > lo && score > pickScore) {
                    pickScore = score;
                    pick = i;
                    pickChannel = c;
                }
            }
        }
        if (pick < 0)
            break;
        Box b = boxes.takeAt(pick);
        std::sort(b.keys.begin(), b.keys.end(), [&](int x, int y) { return channel(x, pickChannel) < channel(y, pickChannel); });
        // Split where half the weight is on each side.
        qint64 acc = 0;
        int cut = 1;
        for (int i = 0; i < b.keys.size() - 1; ++i) {
            acc += hist[b.keys.at(i)];
            if (acc * 2 >= b.weight) {
                cut = i + 1;
                break;
            }
            cut = i + 1;
        }
        Box left, right;
        left.keys = b.keys.mid(0, cut);
        right.keys = b.keys.mid(cut);
        for (int k : std::as_const(left.keys))
            left.weight += hist[k];
        right.weight = b.weight - left.weight;
        boxes << left << right;
    }
    QVector<QRgb> palette;
    for (const Box &b : std::as_const(boxes)) {
        qint64 r = 0, g = 0, bl = 0, w = 0;
        for (int k : b.keys) {
            const qint64 n = hist[k];
            r += qint64((k >> 10) & 31) * n;
            g += qint64((k >> 5) & 31) * n;
            bl += qint64(k & 31) * n;
            w += n;
        }
        if (w == 0)
            continue;
        auto expand = [](qint64 v5) { return int(v5 * 255 / 31); };
        palette << qRgb(expand((r + w / 2) / w), expand((g + w / 2) / w), expand((bl + w / 2) / w));
    }
    return palette;
}

class BitWriter
{
public:
    void put(int code, int bits)
    {
        m_acc |= quint32(code) << m_count;
        m_count += bits;
        while (m_count >= 8) {
            m_bytes.append(char(m_acc & 0xFF));
            m_acc >>= 8;
            m_count -= 8;
        }
    }
    QByteArray finish()
    {
        if (m_count > 0)
            m_bytes.append(char(m_acc & 0xFF));
        return m_bytes;
    }

private:
    QByteArray m_bytes;
    quint32 m_acc = 0;
    int m_count = 0;
};

// LZW with 8-bit pixels (minimum code size 8), as GIF wants it.
QByteArray lzw(const QByteArray &pixels)
{
    const int clear = 256, eoi = 257;
    int codeSize = 9, maxCode = eoi;
    QHash<quint32, int> dict;
    BitWriter out;
    out.put(clear, codeSize);
    int cur = -1;
    for (char ch : pixels) {
        const int v = uchar(ch);
        if (cur < 0) {
            cur = v;
            continue;
        }
        const quint32 key = (quint32(cur) << 8) | quint32(v);
        const auto it = dict.constFind(key);
        if (it != dict.constEnd()) {
            cur = it.value();
            continue;
        }
        out.put(cur, codeSize);
        dict.insert(key, ++maxCode);
        if (maxCode >= (1 << codeSize))
            ++codeSize;
        if (maxCode == 4095) {
            out.put(clear, codeSize);
            dict.clear();
            codeSize = 9;
            maxCode = eoi;
        }
        cur = v;
    }
    if (cur >= 0)
        out.put(cur, codeSize);
    out.put(eoi, codeSize);
    return out.finish();
}

void putShort(QByteArray &out, int v)
{
    out.append(char(v & 0xFF));
    out.append(char((v >> 8) & 0xFF));
}
} // namespace

QByteArray GifWriter::encode(const QList<QImage> &framesIn, const QList<int> &delaysIn)
{
    if (framesIn.isEmpty())
        return {};
    const QSize size = framesIn.first().size();
    QByteArray out("GIF89a");
    putShort(out, size.width());
    putShort(out, size.height());
    out.append(char(0x00)); // no global colour table
    out.append(char(0x00));
    out.append(char(0x00));
    // Loop forever.
    out.append("\x21\xFF\x0B" "NETSCAPE2.0" "\x03\x01\x00\x00\x00", 19);

    QImage previous;
    QVector<int> hist(1 << 15, 0);
    // Frames that change nothing add their time to the frame before (written once the next change is known).
    struct Pending {
        QByteArray image; // descriptor + table + data
        int flags;
        int delay;
    };
    QList<Pending> pending;
    for (int f = 0; f < framesIn.size(); ++f) {
        const QImage img = framesIn.at(f).convertToFormat(QImage::Format_RGB32);
        const int delay = qMax(2, f < delaysIn.size() ? delaysIn.at(f) : 10);
        // The rectangle that changed since the previous frame (in 15-bit colour: noise below that is not a change).
        QRect changed(QPoint(0, 0), size);
        if (!previous.isNull()) {
            int left = size.width(), top = size.height(), right = -1, bottom = -1;
            for (int y = 0; y < size.height(); ++y) {
                const QRgb *a = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                const QRgb *b = reinterpret_cast<const QRgb *>(previous.constScanLine(y));
                for (int x = 0; x < size.width(); ++x)
                    if (key15(a[x]) != key15(b[x])) {
                        left = qMin(left, x);
                        right = qMax(right, x);
                        top = qMin(top, y);
                        bottom = qMax(bottom, y);
                    }
            }
            if (right < 0) {
                if (!pending.isEmpty())
                    pending.last().delay += delay;
                continue;
            }
            changed = QRect(QPoint(left, top), QPoint(right, bottom));
        }
        // Palette of the changed pixels.
        std::fill(hist.begin(), hist.end(), 0);
        QVector<int> used;
        for (int y = changed.top(); y <= changed.bottom(); ++y) {
            const QRgb *a = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            const QRgb *b = previous.isNull() ? nullptr : reinterpret_cast<const QRgb *>(previous.constScanLine(y));
            for (int x = changed.left(); x <= changed.right(); ++x) {
                const int k = key15(a[x]);
                if (b && key15(b[x]) == k)
                    continue;
                if (hist[k]++ == 0)
                    used << k;
            }
        }
        const QVector<QRgb> palette = medianCut(used, hist, 255);
        // Each used colour key → its nearest palette entry.
        QHash<int, int> nearest;
        for (int k : std::as_const(used)) {
            const int r = ((k >> 10) & 31) * 255 / 31, g = ((k >> 5) & 31) * 255 / 31, bl = (k & 31) * 255 / 31;
            int best = 0, bestD = INT_MAX;
            for (int i = 0; i < palette.size(); ++i) {
                const int dr = qRed(palette.at(i)) - r, dg = qGreen(palette.at(i)) - g, db = qBlue(palette.at(i)) - bl;
                const int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                if (d < bestD) {
                    bestD = d;
                    best = i;
                }
            }
            nearest.insert(k, best);
        }
        QByteArray indices;
        indices.reserve(changed.width() * changed.height());
        for (int y = changed.top(); y <= changed.bottom(); ++y) {
            const QRgb *a = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            const QRgb *b = previous.isNull() ? nullptr : reinterpret_cast<const QRgb *>(previous.constScanLine(y));
            for (int x = changed.left(); x <= changed.right(); ++x) {
                const int k = key15(a[x]);
                indices.append(char(b && key15(b[x]) == k ? kTransparent : nearest.value(k)));
            }
        }
        // The previous frame stays the base for the next comparison only where it was drawn: what is on screen.
        if (previous.isNull()) {
            previous = img;
        } else {
            for (int y = changed.top(); y <= changed.bottom(); ++y) {
                const QRgb *a = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                QRgb *b = reinterpret_cast<QRgb *>(previous.scanLine(y));
                for (int x = changed.left(); x <= changed.right(); ++x)
                    b[x] = a[x];
            }
        }

        QByteArray block;
        block.append(char(0x2C));
        putShort(block, changed.left());
        putShort(block, changed.top());
        putShort(block, changed.width());
        putShort(block, changed.height());
        block.append(char(0x80 | 7)); // a local colour table of 256 entries
        for (int i = 0; i < 256; ++i) {
            const QRgb c = i < palette.size() ? palette.at(i) : qRgb(0, 0, 0);
            block.append(char(qRed(c)));
            block.append(char(qGreen(c)));
            block.append(char(qBlue(c)));
        }
        block.append(char(8));
        const QByteArray data = lzw(indices);
        for (int i = 0; i < data.size(); i += 255) {
            const int n = qMin(255, int(data.size()) - i);
            block.append(char(n));
            block.append(data.constData() + i, n);
        }
        block.append(char(0x00));
        // Disposal 1 (leave the frame in place); transparency after the first frame.
        pending << Pending{block, (1 << 2) | (f > 0 ? 1 : 0), delay};
    }
    for (const Pending &p : std::as_const(pending)) {
        out.append("\x21\xF9\x04", 3);
        out.append(char(p.flags));
        putShort(out, p.delay);
        out.append(char(kTransparent));
        out.append(char(0x00));
        out.append(p.image);
    }
    out.append(char(0x3B));
    return out;
}
