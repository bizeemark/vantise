#include "MicCapture.h"

#include "core/Log.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QMediaDevices>

#include <cmath>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

namespace rl {

MicCapture::MicCapture(QObject *parent) : QObject(parent) {}

MicCapture::~MicCapture()
{
    stop();
}

bool MicCapture::start(int sampleRate, Sink sink, QString *error)
{
    stop();
    const QAudioDevice dev = QMediaDevices::defaultAudioInput();
    if (dev.isNull()) {
        if (error)
            *error = tr("No microphone found.");
        return false;
    }
    m_outRate = sampleRate;
    m_sink = std::move(sink);
    QAudioFormat want;
    want.setSampleRate(sampleRate);
    want.setChannelCount(1);
    want.setSampleFormat(QAudioFormat::Int16);
    m_inFormat = dev.isFormatSupported(want) ? want : dev.preferredFormat();
    if (m_inFormat != want) {
        // Convert: any rate, channels and sample format to 16-bit mono.
        AVChannelLayout inLayout{}, outLayout{};
        av_channel_layout_default(&inLayout, m_inFormat.channelCount());
        av_channel_layout_default(&outLayout, 1);
        AVSampleFormat inFmt = AV_SAMPLE_FMT_S16;
        switch (m_inFormat.sampleFormat()) {
        case QAudioFormat::UInt8: inFmt = AV_SAMPLE_FMT_U8; break;
        case QAudioFormat::Int32: inFmt = AV_SAMPLE_FMT_S32; break;
        case QAudioFormat::Float: inFmt = AV_SAMPLE_FMT_FLT; break;
        default: break;
        }
        const int rc = swr_alloc_set_opts2(&m_swr, &outLayout, AV_SAMPLE_FMT_S16, sampleRate,
                                           &inLayout, inFmt, m_inFormat.sampleRate(), 0, nullptr);
        av_channel_layout_uninit(&inLayout);
        av_channel_layout_uninit(&outLayout);
        if (rc < 0 || swr_init(m_swr) < 0) {
            swr_free(&m_swr);
            if (error)
                *error = tr("The microphone's sound format isn't supported.");
            return false;
        }
    }
    m_source = new QAudioSource(dev, m_inFormat, this);
    m_source->setBufferSize(m_inFormat.bytesForDuration(100000));
    m_device = m_source->start();
    if (!m_device) {
        if (error)
            *error = tr("Couldn't open the microphone.");
        stop();
        return false;
    }
    connect(m_device, &QIODevice::readyRead, this, &MicCapture::readAvailable);
    qCInfo(lcMedia).noquote() << "microphone on:" << dev.description() << m_inFormat.sampleRate()
                              << "Hz" << m_inFormat.channelCount() << "ch"
                              << (m_swr ? "(converted)" : "");
    return true;
}

void MicCapture::stop()
{
    if (m_source) {
        m_source->stop();
        delete m_source;
        m_source = nullptr;
        m_device = nullptr;
        qCInfo(lcMedia) << "microphone off";
    }
    swr_free(&m_swr);
    if (m_level != 0) {
        m_level = 0;
        emit levelChanged();
    }
}

void MicCapture::readAvailable()
{
    if (!m_device)
        return;
    const QByteArray data = m_device->readAll();
    const int bpf = m_inFormat.bytesPerFrame();
    if (data.isEmpty() || bpf <= 0)
        return;
    const int frames = static_cast<int>(data.size() / bpf);
    const int16_t *out = nullptr;
    int count = 0;
    if (!m_swr) {
        out = reinterpret_cast<const int16_t *>(data.constData());
        count = frames;
    } else {
        const int max = swr_get_out_samples(m_swr, frames);
        m_out.resize(static_cast<size_t>(qMax(0, max)));
        auto *o = reinterpret_cast<uint8_t *>(m_out.data());
        const auto *in = reinterpret_cast<const uint8_t *>(data.constData());
        count = swr_convert(m_swr, &o, max, &in, frames);
        out = m_out.data();
    }
    if (count <= 0)
        return;
    double sum = 0;
    for (int i = 0; i < count; ++i)
        sum += double(out[i]) * out[i];
    m_level = qMin(1.0, std::sqrt(sum / count) / 8000.0);
    emit levelChanged();
    if (m_sink)
        m_sink(out, count);
}

} // namespace rl
