#include "ImaAdpcm.h"

#include <QtEndian>

#include <algorithm>
#include <vector>

namespace rl::adpcm {

namespace {

// The standard IMA ADPCM tables.
constexpr int kIndexTable[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
constexpr int kStepTable[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
    25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
    307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
    1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
    3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

// One step of the codec: the code's effect on the predictor and step index.
void apply(int code, int &predictor, int &index)
{
    const int step = kStepTable[index];
    int diff = step >> 3;
    if (code & 4)
        diff += step;
    if (code & 2)
        diff += step >> 1;
    if (code & 1)
        diff += step >> 2;
    predictor += (code & 8) ? -diff : diff;
    predictor = std::clamp(predictor, -32768, 32767);
    index = std::clamp(index + kIndexTable[code], 0, 88);
}

} // namespace

QByteArray Encoder::encodeBlock(const int16_t *samples, int count)
{
    QByteArray out;
    if (count < 1)
        return out;
    int predictor = samples[0];
    char head[4];
    qToLittleEndian<qint16>(static_cast<qint16>(predictor), head);
    head[2] = static_cast<char>(m_index);
    head[3] = 0;
    out.append(head, 4);
    quint8 byte = 0;
    bool high = false;
    for (int i = 1; i < count; ++i) {
        const int step = kStepTable[m_index];
        int diff = samples[i] - predictor;
        int code = 0;
        if (diff < 0) {
            code = 8;
            diff = -diff;
        }
        // Three magnitude bits, the way the decoder adds them back.
        if (diff >= step) {
            code |= 4;
            diff -= step;
        }
        if (diff >= step >> 1) {
            code |= 2;
            diff -= step >> 1;
        }
        if (diff >= step >> 2)
            code |= 1;
        apply(code, predictor, m_index);
        if (!high) {
            byte = static_cast<quint8>(code);
        } else {
            byte |= static_cast<quint8>(code << 4);
            out.append(static_cast<char>(byte));
        }
        high = !high;
    }
    if (high) // an even sample count: pad the last nibble
        out.append(static_cast<char>(byte));
    return out;
}

void decodeBlock(const QByteArray &block, std::vector<int16_t> &out)
{
    if (block.size() < 4)
        return;
    int predictor = qFromLittleEndian<qint16>(block.constData());
    int index = std::clamp<int>(static_cast<quint8>(block[2]), 0, 88);
    out.push_back(static_cast<int16_t>(predictor));
    for (int i = 4; i < block.size(); ++i) {
        const quint8 b = static_cast<quint8>(block[i]);
        for (int code : {b & 0x0F, b >> 4}) {
            apply(code, predictor, index);
            out.push_back(static_cast<int16_t>(predictor));
        }
    }
}

QByteArray talkFrame(const QByteArray &block)
{
    QByteArray f;
    char t[4];
    qToLittleEndian<quint32>(0x62773130, t); // "01wb"
    f.append(t, 4);
    const quint16 size = static_cast<quint16>(block.size() + 4);
    qToLittleEndian<quint16>(size, t);
    f.append(t, 2);
    f.append(t, 2);
    qToLittleEndian<quint16>(0x0100, t);
    f.append(t, 2);
    qToLittleEndian<quint16>(static_cast<quint16>((block.size() - 4) / 2), t);
    f.append(t, 2);
    f.append(block);
    const int pad = (8 - block.size() % 8) % 8;
    f.append(QByteArray(pad, '\0'));
    return f;
}

} // namespace rl::adpcm
