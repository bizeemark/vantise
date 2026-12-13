// DeviceManager's two-way talk: this computer's microphone to a camera's
// speaker, over the native protocol (protocol/BaichuanTalk).
#include "DeviceManager.h"

#include "core/Log.h"
#include "media/MicCapture.h"
#include "protocol/BaichuanTalk.h"

#include <QtConcurrent/QtConcurrent>

namespace rl {

double DeviceManager::micLevel() const
{
    return m_mic ? m_mic->level() : 0.0;
}

void DeviceManager::setTalk(int row, const QString &state)
{
    if (m_talkRow == row && m_talkState == state)
        return;
    m_talkRow = row;
    m_talkState = state;
    emit talkChanged();
}

void DeviceManager::startTalk(int row)
{
    stopTalk();
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || e.password.isEmpty()) {
        emit talkFailed(row, tr("This camera isn't ready for talk yet."));
        return;
    }
    if (!m_mic) {
        m_mic = new MicCapture(this);
        connect(m_mic, &MicCapture::levelChanged, this, &DeviceManager::micLevelChanged);
    }
    const int generation = ++m_talkGeneration;
    BaichuanTalk::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.channel = e.channel;
    // State changes arrive on the talk thread; act on them here, and only
    // for this session (a newer one may have started since).
    QPointer<DeviceManager> self(this);
    auto talk = std::make_shared<BaichuanTalk>(
        p, [self, generation, row](BaichuanTalk::State state, const QString &error) {
            QMetaObject::invokeMethod(
                qApp,
                [self, generation, row, state, error] {
                    if (!self || generation != self->m_talkGeneration)
                        return;
                    switch (state) {
                    case BaichuanTalk::State::Connecting:
                        self->setTalk(row, QStringLiteral("connecting"));
                        break;
                    case BaichuanTalk::State::Talking:
                        // The camera may want another rate than the 16 kHz
                        // the microphone opened at.
                        if (self->m_talk && self->m_mic
                            && self->m_talk->sampleRate() != 16000) {
                            std::weak_ptr<BaichuanTalk> w = self->m_talk;
                            self->m_mic->start(self->m_talk->sampleRate(),
                                               [w](const int16_t *s, int n) {
                                                   if (auto t = w.lock())
                                                       t->pushPcm(s, n);
                                               });
                        }
                        self->setTalk(row, QStringLiteral("talking"));
                        break;
                    case BaichuanTalk::State::Stopped:
                    case BaichuanTalk::State::Failed:
                        if (state == BaichuanTalk::State::Failed)
                            emit self->talkFailed(row, error);
                        self->stopTalk();
                        break;
                    }
                },
                Qt::QueuedConnection);
        });
    m_talk = talk;
    QString error;
    std::weak_ptr<BaichuanTalk> weak = talk;
    if (!m_mic->start(16000,
                      [weak](const int16_t *s, int n) {
                          if (auto t = weak.lock())
                              t->pushPcm(s, n);
                      },
                      &error)) {
        m_talk.reset();
        emit talkFailed(row, error);
        return;
    }
    qCInfo(lcCore).noquote() << "talk: to" << logLabel(row);
    setTalk(row, QStringLiteral("connecting"));
    talk->start();
}

void DeviceManager::stopTalk()
{
    if (m_mic)
        m_mic->stop();
    if (m_talk) {
        ++m_talkGeneration; // its last state reports no longer apply
        // Ending the session waits on the camera: off the GUI thread.
        std::shared_ptr<BaichuanTalk> talk = std::move(m_talk);
        talk->stop();
        m_pending.addFuture(QtConcurrent::run([talk]() mutable { talk.reset(); }));
    }
    setTalk(-1, QString());
}

} // namespace rl
