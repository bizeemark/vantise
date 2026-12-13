#pragma once

#include <QAudioFormat>
#include <QObject>

#include <cstdint>
#include <functional>
#include <vector>

class QAudioSource;
class QIODevice;
struct SwrContext;

namespace rl {

// This computer's microphone (the default input), as 16-bit mono PCM at the
// rate asked for, handed to a callback on the GUI thread. Converts from what
// the device gives when it can't record that format directly.
class MicCapture : public QObject
{
    Q_OBJECT
public:
    using Sink = std::function<void(const int16_t *samples, int count)>;

    explicit MicCapture(QObject *parent = nullptr);
    ~MicCapture() override;

    // False (with why) when there's no microphone or it can't be opened.
    bool start(int sampleRate, Sink sink, QString *error = nullptr);
    void stop();
    bool running() const { return m_source != nullptr; }
    // 0..1, the loudness of the last stretch of sound (for a level meter).
    double level() const { return m_level; }

signals:
    void levelChanged();

private:
    void readAvailable();

    QAudioSource *m_source = nullptr;
    QIODevice *m_device = nullptr;
    QAudioFormat m_inFormat;
    int m_outRate = 16000;
    SwrContext *m_swr = nullptr;
    Sink m_sink;
    std::vector<int16_t> m_out;
    double m_level = 0;
};

} // namespace rl
