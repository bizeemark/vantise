#include "TimeStretch.h"

#include <algorithm>
#include <cmath>

namespace rl {

void TimeStretch::configure(int sampleRate, int channels)
{
    m_channels = std::max(1, channels);
    // 30 ms windows, nudged by up to 10 ms: suits voices and street noise.
    m_window = std::max(64, sampleRate * 30 / 1000) & ~1;
    m_hop = m_window / 2;
    m_tolerance = sampleRate / 100;
    m_hann.resize(static_cast<size_t>(m_window));
    // Periodic Hann: windows half a window apart add up to exactly 1.
    for (int i = 0; i < m_window; ++i)
        m_hann[static_cast<size_t>(i)] =
            0.5f - 0.5f * std::cos(2.0f * float(M_PI) * float(i) / float(m_window));
    reset();
}

void TimeStretch::reset()
{
    m_in.clear();
    m_overlap.assign(static_cast<size_t>(m_hop) * m_channels, 0.0f);
    m_target.clear();
    m_readPos = m_tolerance; // room to nudge the first window back
}

void TimeStretch::process(const float *in, int frames, double speed, std::vector<float> &out)
{
    if (m_window == 0)
        configure(48000, m_channels);
    const int ch = m_channels;
    m_in.insert(m_in.end(), in, in + static_cast<size_t>(frames) * ch);
    const auto inFrames = [&] { return static_cast<long>(m_in.size() / ch); };

    while (true) {
        const long nominal = static_cast<long>(m_readPos);
        if (nominal + m_tolerance + m_window > inFrames())
            break; // wait for more input

        // Nudge: the start whose first half best matches what followed the
        // last window (normalized cross-correlation on a mono mix, every
        // second sample: plenty to find the alignment).
        long best = nominal;
        if (!m_target.empty()) {
            double bestScore = -2;
            const long lo = std::max(0L, nominal - m_tolerance);
            const long hi = nominal + m_tolerance;
            for (long start = lo; start <= hi; start += 2) {
                double dot = 0, energy = 1e-9;
                for (int i = 0; i < m_hop; i += 2) {
                    float a = 0, b = 0;
                    for (int c = 0; c < ch; ++c) {
                        a += m_in[static_cast<size_t>((start + i) * ch + c)];
                        b += m_target[static_cast<size_t>(i * ch + c)];
                    }
                    dot += double(a) * b;
                    energy += double(a) * a;
                }
                const double score = dot / std::sqrt(energy);
                if (score > bestScore) {
                    bestScore = score;
                    best = start;
                }
            }
        }

        // Overlap-add: the window's first half completes the previous one.
        const size_t base = static_cast<size_t>(best) * ch;
        for (int i = 0; i < m_hop; ++i) {
            const float w = m_hann[static_cast<size_t>(i)];
            for (int c = 0; c < ch; ++c) {
                const size_t k = static_cast<size_t>(i * ch + c);
                out.push_back(m_overlap[k] + m_in[base + k] * w);
            }
        }
        for (int i = 0; i < m_hop; ++i) {
            const float w = m_hann[static_cast<size_t>(m_hop + i)];
            for (int c = 0; c < ch; ++c) {
                const size_t k = static_cast<size_t>(i * ch + c);
                m_overlap[k] = m_in[base + static_cast<size_t>(m_hop) * ch + k] * w;
            }
        }
        // What the sound did next, for lining up the following window.
        m_target.assign(m_in.begin() + static_cast<long>(base) + static_cast<long>(m_hop) * ch,
                        m_in.begin() + static_cast<long>(base) + static_cast<long>(m_window) * ch);

        m_readPos += m_hop * speed;
        // Let go of input no later window can reach.
        const long drop = std::min(static_cast<long>(m_readPos) - m_tolerance, inFrames());
        if (drop > 0) {
            m_in.erase(m_in.begin(), m_in.begin() + drop * ch);
            m_readPos -= drop;
        }
    }
}

} // namespace rl
