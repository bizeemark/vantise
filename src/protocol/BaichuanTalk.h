#pragma once

#include <QByteArray>
#include <QMutex>
#include <QString>
#include <QWaitCondition>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace rl {

// Two-way talk: sends this computer's microphone to a camera's speaker over
// the native Baichuan protocol (TCP 9000), which is the only way Reolink
// cameras take it. Flow, as verified on a Reolink Video Doorbell WiFi:
//   cmd 10 TalkAbility  -> what the camera takes (IMA ADPCM, 16 kHz mono,
//                          1024 samples a block, on that doorbell)
//   cmd 201 TalkConfig  -> 200, or 422 while another talk session is open
//                          (cmd 11 resets it, then try once more)
//   cmd 202             -> the audio, one ADPCM block a message, all under
//                          one message id, binary payload unciphered
//   cmd 11 TalkReset    -> ends it
// Protocol facts from the documented wire format; no AGPL neolink code.
//
// Runs on its own thread. Feed it 16-bit mono PCM at sampleRate() with
// pushPcm() (the rate is only known once the camera has answered: until then
// it is 16000, and samples pushed meanwhile are kept).
class BaichuanTalk
{
public:
    struct Params {
        QString host;
        int port = 9000;
        QString username;
        QString password;
        int channel = 0;
    };
    enum class State { Connecting, Talking, Stopped, Failed };
    // Called on the talk thread.
    using StateCallback = std::function<void(State, const QString &error)>;

    BaichuanTalk(Params params, StateCallback onState);
    ~BaichuanTalk();

    void start();
    // Sends what's left, then ends the session (TalkReset). Doesn't block.
    void stop();
    int sampleRate() const { return m_rate.load(); }
    void pushPcm(const int16_t *samples, int count);

    // Builds the cmd-201 TalkConfig body (exposed for tests).
    static QByteArray talkConfigXml(int channel, const QString &duplex, const QString &streamMode,
                                    int sampleRate, int lengthPerEncoder);

private:
    void run();

    Params m_p;
    StateCallback m_onState;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<int> m_rate{16000};
    QMutex m_mutex;
    QWaitCondition m_wake;
    std::vector<int16_t> m_pcm; // waiting to be sent
};

} // namespace rl
