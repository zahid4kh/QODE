#pragma once

#include <QByteArray>
#include <QVector>

// A QR code for short text (the wireless debugging pairing string): byte mode, error correction level M, versions 1–10
// (up to 213 bytes), the mask with the lowest penalty. Written from ISO/IEC 18004; no library.
class QrCode
{
public:
    // Empty (size() == 0) when the data does not fit version 10.
    static QrCode encode(const QByteArray &data);

    int size() const { return m_size; }   // modules per side, without the quiet zone
    bool dark(int x, int y) const { return m_modules.at(y * m_size + x); }

private:
    int m_size = 0;
    QVector<bool> m_modules;
};
