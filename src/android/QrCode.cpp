#include "android/QrCode.h"

#include <climits>
#include <cstdlib>

namespace {
// Error correction level M, versions 1–10: EC codewords per block, then (blocks, data codewords) of the two groups.
struct Blocks {
    int ec, blocks1, data1, blocks2, data2;
};
const Blocks kBlocks[] = {
    {10, 1, 16, 0, 0},  {16, 1, 28, 0, 0},  {26, 1, 44, 0, 0},  {18, 2, 32, 0, 0},  {24, 2, 43, 0, 0},
    {16, 4, 27, 0, 0},  {18, 4, 31, 0, 0},  {22, 2, 38, 2, 39}, {22, 3, 36, 2, 37}, {26, 4, 43, 1, 44},
};
// Alignment pattern centres per version (2–10).
const int kAlign[][3] = {{0, 0, 0},  {6, 18, 0}, {6, 22, 0}, {6, 26, 0}, {6, 30, 0},
                         {6, 34, 0}, {6, 22, 38}, {6, 24, 42}, {6, 26, 46}, {6, 28, 50}};

// GF(256) with the polynomial 0x11D.
int gfMul(int a, int b)
{
    int r = 0;
    for (int i = 7; i >= 0; --i) {
        r = (r << 1) ^ ((r >> 7) * 0x11D);
        r ^= ((b >> i) & 1) * a;
    }
    return r & 0xFF;
}

QByteArray reedSolomon(const QByteArray &data, int degree)
{
    // Generator: (x - α^0)(x - α^1)…, coefficients highest first without the leading 1.
    QVector<int> gen(degree, 0);
    gen[degree - 1] = 1;
    int root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            gen[j] = gfMul(gen[j], root);
            if (j + 1 < degree)
                gen[j] ^= gen[j + 1];
        }
        root = gfMul(root, 2);
    }
    QVector<int> rem(degree, 0);
    for (char c : data) {
        const int factor = (uchar(c) ^ rem[0]);
        rem.removeFirst();
        rem.append(0);
        for (int j = 0; j < degree; ++j)
            rem[j] ^= gfMul(gen[j], factor);
    }
    QByteArray out;
    for (int v : rem)
        out.append(char(v));
    return out;
}

struct Matrix {
    int size;
    QVector<bool> dark, function;
    bool at(int x, int y) const { return dark[y * size + x]; }
    void set(int x, int y, bool d, bool fn = true)
    {
        dark[y * size + x] = d;
        if (fn)
            function[y * size + x] = true;
    }
};

bool maskBit(int mask, int x, int y)
{
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

void drawFormat(Matrix &m, int mask)
{
    const int data = (0 << 3) | mask; // level M = 00
    int rem = data;
    for (int i = 0; i < 10; ++i)
        rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    const int bits = ((data << 10) | rem) ^ 0x5412;
    auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
    for (int i = 0; i <= 5; ++i)
        m.set(8, i, bit(i));
    m.set(8, 7, bit(6));
    m.set(8, 8, bit(7));
    m.set(7, 8, bit(8));
    for (int i = 9; i < 15; ++i)
        m.set(14 - i, 8, bit(i));
    for (int i = 0; i < 8; ++i)
        m.set(m.size - 1 - i, 8, bit(i));
    for (int i = 8; i < 15; ++i)
        m.set(8, m.size - 15 + i, bit(i));
    m.set(8, m.size - 8, true); // the dark module
}

int penalty(const Matrix &m)
{
    const int n = m.size;
    int score = 0;
    // Runs of five or more of one colour, and the finder-like 1:1:3:1:1 pattern with four light modules beside it.
    for (int pass = 0; pass < 2; ++pass) {
        for (int a = 0; a < n; ++a) {
            int run = 1;
            for (int b = 1; b <= n; ++b) {
                const bool same = b < n && (pass ? m.at(a, b) : m.at(b, a)) == (pass ? m.at(a, b - 1) : m.at(b - 1, a));
                if (same) {
                    ++run;
                } else {
                    if (run >= 5)
                        score += 3 + run - 5;
                    run = 1;
                }
            }
            for (int b = 0; b + 10 < n + 1; ++b) {
                auto d = [&](int k) { return pass ? m.at(a, b + k) : m.at(b + k, a); };
                if (b + 10 >= n)
                    break;
                const bool core = d(0) && !d(1) && d(2) && d(3) && d(4) && !d(5) && d(6);
                const bool after = !d(7) && !d(8) && !d(9) && !d(10);
                const bool core2 = d(4) && !d(5) && d(6) && d(7) && d(8) && !d(9) && d(10);
                const bool before = !d(0) && !d(1) && !d(2) && !d(3);
                if ((core && after) || (core2 && before))
                    score += 40;
            }
        }
    }
    // 2×2 blocks of one colour.
    for (int y = 0; y + 1 < n; ++y)
        for (int x = 0; x + 1 < n; ++x) {
            const bool c = m.at(x, y);
            if (c == m.at(x + 1, y) && c == m.at(x, y + 1) && c == m.at(x + 1, y + 1))
                score += 3;
        }
    // The share of dark modules away from half.
    int darkCount = 0;
    for (bool d : m.dark)
        darkCount += d;
    const int total = n * n;
    score += (std::abs(darkCount * 20 - total * 10) + total - 1) / total * 10;
    return score;
}
} // namespace

QrCode QrCode::encode(const QByteArray &data)
{
    // The smallest version that holds the data in byte mode.
    int version = 0;
    for (int v = 1; v <= 10; ++v) {
        const Blocks &b = kBlocks[v - 1];
        const int capacityBits = (b.blocks1 * b.data1 + b.blocks2 * b.data2) * 8;
        if (4 + (v < 10 ? 8 : 16) + int(data.size()) * 8 <= capacityBits) {
            version = v;
            break;
        }
    }
    if (version == 0)
        return QrCode();
    const Blocks &blk = kBlocks[version - 1];
    const int dataCodewords = blk.blocks1 * blk.data1 + blk.blocks2 * blk.data2;

    // Bit stream: mode 0100, count, the bytes, terminator, padding.
    QVector<bool> bits;
    auto put = [&bits](int value, int count) {
        for (int i = count - 1; i >= 0; --i)
            bits.append(((value >> i) & 1) != 0);
    };
    put(0x4, 4);
    put(int(data.size()), version < 10 ? 8 : 16);
    for (char c : data)
        put(uchar(c), 8);
    put(0, qMin(4, dataCodewords * 8 - int(bits.size())));
    while (bits.size() % 8)
        bits.append(false);
    QByteArray codewords;
    for (int i = 0; i < bits.size(); i += 8) {
        int v = 0;
        for (int j = 0; j < 8; ++j)
            v = (v << 1) | int(bits.at(i + j));
        codewords.append(char(v));
    }
    for (bool alt = false; codewords.size() < dataCodewords; alt = !alt)
        codewords.append(char(alt ? 0x11 : 0xEC));

    // Blocks with their error correction, interleaved.
    QList<QByteArray> dataBlocks, ecBlocks;
    int pos = 0;
    for (int g = 0; g < 2; ++g)
        for (int i = 0; i < (g ? blk.blocks2 : blk.blocks1); ++i) {
            const QByteArray d = codewords.mid(pos, g ? blk.data2 : blk.data1);
            pos += int(d.size());
            dataBlocks << d;
            ecBlocks << reedSolomon(d, blk.ec);
        }
    QByteArray stream;
    const int longest = qMax(blk.data1, blk.data2);
    for (int i = 0; i < longest; ++i)
        for (const QByteArray &d : std::as_const(dataBlocks))
            if (i < d.size())
                stream.append(d.at(i));
    for (int i = 0; i < blk.ec; ++i)
        for (const QByteArray &e : std::as_const(ecBlocks))
            stream.append(e.at(i));

    // Function patterns.
    Matrix m;
    m.size = 17 + 4 * version;
    m.dark.fill(false, m.size * m.size);
    m.function.fill(false, m.size * m.size);
    for (int i = 0; i < m.size; ++i) {
        m.set(6, i, i % 2 == 0);
        m.set(i, 6, i % 2 == 0);
    }
    auto finder = [&m](int cx, int cy) {
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx) {
                const int x = cx + dx, y = cy + dy;
                if (x < 0 || y < 0 || x >= m.size || y >= m.size)
                    continue;
                const int dist = qMax(std::abs(dx), std::abs(dy));
                m.set(x, y, dist != 2 && dist != 4);
            }
    };
    finder(3, 3);
    finder(m.size - 4, 3);
    finder(3, m.size - 4);
    if (version >= 2) {
        QVector<int> centres;
        for (int c : kAlign[version - 1])
            if (c)
                centres << c;
        for (int i = 0; i < centres.size(); ++i)
            for (int j = 0; j < centres.size(); ++j) {
                const bool corner = (i == 0 && j == 0) || (i == 0 && j == centres.size() - 1) || (i == centres.size() - 1 && j == 0);
                if (corner)
                    continue;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx)
                        m.set(centres.at(i) + dx, centres.at(j) + dy, qMax(std::abs(dx), std::abs(dy)) != 1);
            }
    }
    drawFormat(m, 0); // reserves the format areas
    if (version >= 7) {
        int rem = version;
        for (int i = 0; i < 12; ++i)
            rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        const int vbits = (version << 12) | rem;
        for (int i = 0; i < 18; ++i) {
            const bool b = ((vbits >> i) & 1) != 0;
            const int a = m.size - 11 + i % 3, c = i / 3;
            m.set(a, c, b);
            m.set(c, a, b);
        }
    }

    // Codewords in the zigzag, two columns at a time from the bottom right, skipping the vertical timing column.
    int bit = 0;
    const int totalBits = int(stream.size()) * 8;
    for (int right = m.size - 1; right >= 1; right -= 2) {
        if (right == 6)
            right = 5;
        for (int vert = 0; vert < m.size; ++vert)
            for (int j = 0; j < 2; ++j) {
                const int x = right - j;
                const bool upward = ((right + 1) & 2) == 0;
                const int y = upward ? m.size - 1 - vert : vert;
                if (m.function[y * m.size + x] || bit >= totalBits)
                    continue;
                m.set(x, y, ((uchar(stream.at(bit >> 3)) >> (7 - (bit & 7))) & 1) != 0, false);
                ++bit;
            }
    }

    // The mask with the lowest penalty.
    auto applyMask = [&m](int mask) {
        for (int y = 0; y < m.size; ++y)
            for (int x = 0; x < m.size; ++x)
                if (!m.function[y * m.size + x] && maskBit(mask, x, y))
                    m.dark[y * m.size + x] = !m.dark[y * m.size + x];
    };
    int best = 0, bestScore = INT_MAX;
    for (int mask = 0; mask < 8; ++mask) {
        applyMask(mask);
        drawFormat(m, mask);
        const int score = penalty(m);
        if (score < bestScore) {
            bestScore = score;
            best = mask;
        }
        applyMask(mask); // undo
    }
    applyMask(best);
    drawFormat(m, best);

    QrCode qr;
    qr.m_size = m.size;
    qr.m_modules = m.dark;
    return qr;
}
