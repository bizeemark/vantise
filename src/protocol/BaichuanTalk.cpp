#include "BaichuanTalk.h"

#include "core/Log.h"
#include "media/ImaAdpcm.h"
#include "protocol/BaichuanControl.h"

#include <QRegularExpression>

namespace rl {

namespace {

constexpr quint32 kTalkAbility = 10;
constexpr quint32 kTalkReset = 11;
constexpr quint32 kTalkConfig = 201;
constexpr quint32 kTalk = 202;

// The first <tag>value</tag> in xml, or def.
QString field(const QByteArray &xml, const char *tag, const QString &def)
{
    const QRegularExpression re(QStringLiteral("<%1>([^<]*)</%1>").arg(QLatin1String(tag)));
    const QRegularExpressionMatch m = re.match(QString::fromUtf8(xml));
    return m.hasMatch() ? m.captured(1).trimmed() : def;
}

} // namespace

BaichuanTalk::BaichuanTalk(Params params, StateCallback onState)
    : m_p(std::move(params)), m_onState(std::move(onState))
{
}

BaichuanTalk::~BaichuanTalk()
{
    stop();
    if (m_thread.joinable())
        m_thread.join();
}

void BaichuanTalk::start()
{
    m_thread = std::thread([this] { run(); });
}

void BaichuanTalk::stop()
{
    m_stop.store(true);
    QMutexLocker lock(&m_mutex);
    m_wake.wakeAll();
}

void BaichuanTalk::pushPcm(const int16_t *samples, int count)
{
    QMutexLocker lock(&m_mutex);
    m_pcm.insert(m_pcm.end(), samples, samples + count);
    // Never more than two seconds behind: a stalled connection mustn't
    // build up a backlog that plays long after it was said.
    const size_t cap = static_cast<size_t>(m_rate.load()) * 2;
    if (m_pcm.size() > cap)
        m_pcm.erase(m_pcm.begin(), m_pcm.end() - static_cast<long>(cap));
    m_wake.wakeAll();
}

QByteArray BaichuanTalk::talkConfigXml(int channel, const QString &duplex,
                                       const QString &streamMode, int sampleRate,
                                       int lengthPerEncoder)
{
    return QStringLiteral(
               "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
               "<TalkConfig version=\"1.1\">\n<channelId>%1</channelId>\n"
               "<duplex>%2</duplex>\n<audioStreamMode>%3</audioStreamMode>\n"
               "<audioConfig>\n<audioType>adpcm</audioType>\n<sampleRate>%4</sampleRate>\n"
               "<samplePrecision>16</samplePrecision>\n"
               "<lengthPerEncoder>%5</lengthPerEncoder>\n<soundTrack>mono</soundTrack>\n"
               "</audioConfig>\n</TalkConfig>\n</body>\n")
        .arg(channel)
        .arg(duplex, streamMode)
        .arg(sampleRate)
        .arg(lengthPerEncoder)
        .toUtf8();
}

void BaichuanTalk::run()
{
    const auto report = [this](State s, const QString &error = {}) {
        if (m_onState)
            m_onState(s, error);
    };
    report(State::Connecting);
    BaichuanControl::Params cp;
    cp.host = m_p.host;
    cp.port = m_p.port;
    cp.username = m_p.username;
    cp.password = m_p.password;
    BaichuanControl bc(cp);
    if (!bc.open()) {
        report(State::Failed, QObject::tr("Couldn't connect to the camera for talk (port %1).")
                                  .arg(m_p.port));
        return;
    }

    // What the camera takes. Reolink's talk is IMA ADPCM; the rate and block
    // length come from the camera (defaults: what the doorbell reported).
    quint16 status = 0;
    const QByteArray ability = bc.transact(kTalkAbility, m_p.channel, {}, &status);
    if (status != 200 || !ability.contains("adpcm")) {
        qCWarning(lcProto).noquote() << m_p.host << "talk: no talk ability (status" << status << ")";
        report(State::Failed, QObject::tr("This camera doesn't take two-way talk."));
        return;
    }
    const int rate = field(ability, "sampleRate", QStringLiteral("16000")).toInt();
    const int lengthPerEncoder = field(ability, "lengthPerEncoder", QStringLiteral("1024")).toInt();
    const QString duplex = field(ability, "duplex", QStringLiteral("FDX"));
    const QString mode = field(ability, "audioStreamMode", QStringLiteral("followVideoStream"));
    if (rate <= 0 || lengthPerEncoder <= 0 || lengthPerEncoder % 2) {
        report(State::Failed, QObject::tr("The camera asked for an audio format Vantise can't send."));
        return;
    }
    m_rate.store(rate);

    const QByteArray config = talkConfigXml(m_p.channel, duplex, mode, rate, lengthPerEncoder);
    bc.transact(kTalkConfig, m_p.channel, config, &status);
    if (status == 422) { // someone (or a session that didn't end) is talking
        bc.transact(kTalkReset, m_p.channel, {}, &status);
        bc.transact(kTalkConfig, m_p.channel, config, &status);
    }
    if (status != 200) {
        qCWarning(lcProto).noquote() << m_p.host << "talk: TalkConfig refused, status" << status;
        report(State::Failed, status == 422
                                  ? QObject::tr("Someone else is talking through this camera.")
                                  : QObject::tr("The camera refused to start talk (%1).").arg(status));
        return;
    }
    qCInfo(lcProto).noquote() << m_p.host << "talk: started," << rate << "Hz, blocks of"
                              << lengthPerEncoder + 1 << "samples";
    report(State::Talking);

    // A block of n code bytes carries 2n + 1 samples; n = lengthPerEncoder / 2.
    const int perBlock = lengthPerEncoder + 1;
    adpcm::Encoder encoder;
    const quint32 messId = bc.newMessId();
    std::vector<int16_t> block(static_cast<size_t>(perBlock));
    bool failed = false;
    while (true) {
        bool last = false;
        {
            QMutexLocker lock(&m_mutex);
            while (!m_stop.load() && m_pcm.size() < block.size())
                m_wake.wait(&m_mutex, 200);
            if (m_pcm.size() >= block.size()) {
                std::copy(m_pcm.begin(), m_pcm.begin() + perBlock, block.begin());
                m_pcm.erase(m_pcm.begin(), m_pcm.begin() + perBlock);
            } else {
                // Stopping: the rest, padded with silence (nothing left: done).
                if (m_pcm.empty())
                    break;
                std::fill(block.begin(), block.end(), 0);
                std::copy(m_pcm.begin(), m_pcm.end(), block.begin());
                m_pcm.clear();
                last = true;
            }
        }
        if (!bc.sendBinary(kTalk, m_p.channel, messId,
                           adpcm::talkFrame(encoder.encodeBlock(block.data(), perBlock)))) {
            failed = true;
            break;
        }
        if (last)
            break;
    }
    // Let the camera play what it has before ending the session.
    if (!failed)
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    bc.transact(kTalkReset, m_p.channel, {}, &status);
    qCInfo(lcProto).noquote() << m_p.host << "talk: ended" << (failed ? "(connection lost)" : "");
    if (failed)
        report(State::Failed, QObject::tr("The connection to the camera dropped."));
    else
        report(State::Stopped);
}

} // namespace rl
