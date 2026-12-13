#pragma once

#include <vector>

namespace rl {

// Plays audio faster without raising its pitch, for recordings played above
// 1x (WSOLA). Short Hann windows are overlap-added at a fixed output step
// while the input is read `speed` times faster; each window is nudged by up
// to a few milliseconds to where it lines up best with the sound just played,
// so voices stay smooth rather than warbling. Interleaved float samples.
class TimeStretch
{
public:
    void configure(int sampleRate, int channels);
    // Drops buffered sound (a jump, or a change back to 1x).
    void reset();
    // Takes `frames` interleaved frames and appends what is ready to `out`:
    // about frames / speed frames over time (some are held back for the next
    // window). speed <= 1 isn't stretched by callers.
    void process(const float *in, int frames, double speed, std::vector<float> &out);

private:
    int m_channels = 2;
    int m_window = 0;      // frames per window
    int m_hop = 0;         // output step: half a window
    int m_tolerance = 0;   // how far a window may be nudged, each way
    std::vector<float> m_hann;
    std::vector<float> m_in;       // input not yet used up
    double m_readPos = 0;          // where the next window nominally starts in m_in
    std::vector<float> m_overlap;  // second half of the last window, to add to the next
    std::vector<float> m_target;   // what followed the last window in the input
};

} // namespace rl
