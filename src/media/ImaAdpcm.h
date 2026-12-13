#pragma once

#include <QByteArray>

#include <cstdint>
#include <vector>

namespace rl::adpcm {

// IMA (DVI-4) ADPCM, the format Reolink cameras take for two-way talk.
// Encoded in blocks: a 4-byte header (the block's first sample as a
// little-endian int16, the step index, a zero byte), then two 4-bit codes a
// byte, low nibble first. A block of n code bytes carries 2n + 1 samples.
class Encoder
{
public:
    // Encodes `count` samples (must be odd: 2 x bytes + 1) into one block.
    QByteArray encodeBlock(const int16_t *samples, int count);
    void reset() { m_index = 0; }

private:
    int m_index = 0; // carried from block to block, as a continuous stream
};

// Decodes one block (for tests): appends its samples to `out`.
void decodeBlock(const QByteArray &block, std::vector<int16_t> &out);

// Wraps one ADPCM block in the camera's media frame for talk: magic
// "01wb", the frame's size (twice), a 0x0100 marker, the block's size in
// 16-bit words, the block, then zero padding to 8 bytes. Little-endian.
QByteArray talkFrame(const QByteArray &block);

} // namespace rl::adpcm
