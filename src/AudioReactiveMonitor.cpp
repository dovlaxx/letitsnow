#include "AudioReactiveMonitor.h"

#include <QDebug>
#include <algorithm>
#include <cmath>

#if LINUX_SNOW_HAS_PIPEWIRE
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#pragma GCC diagnostic pop

namespace {

void onStreamParamChanged(void *userdata, uint32_t id, const struct spa_pod *param)
{
    if (!userdata || !param || id != SPA_PARAM_Format) {
        return;
    }
    struct spa_audio_info_raw info {};
    if (spa_format_audio_raw_parse(param, &info) >= 0) {
        const uint32_t rate = (info.rate > 0) ? info.rate : 48000u;
        const uint32_t chans = (info.channels > 0) ? info.channels : 2u;
        static_cast<AudioReactiveMonitor *>(userdata)->updateNegotiatedFormat(rate, chans);
    }
}

void onStreamProcess(void *userdata)
{
    if (userdata) {
        static_cast<AudioReactiveMonitor *>(userdata)->handleProcess();
    }
}

} // namespace
#endif

AudioReactiveMonitor::~AudioReactiveMonitor()
{
    stopCapture();
}

void AudioReactiveMonitor::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    if (m_active) {
        startCapture();
    } else {
        stopCapture();
    }
}

void AudioReactiveMonitor::setSensitivity(float sensitivity)
{
    m_sensitivity.store(std::clamp(sensitivity, 0.25f, 2.5f), std::memory_order_relaxed);
}

void AudioReactiveMonitor::updateNegotiatedFormat(uint32_t sampleRate, uint32_t channels)
{
    m_sampleRate.store(std::clamp(sampleRate, 8000u, 384000u), std::memory_order_relaxed);
    m_channels.store(std::clamp(channels, 1u, 16u), std::memory_order_relaxed);
}

void AudioReactiveMonitor::handleProcess()
{
#if LINUX_SNOW_HAS_PIPEWIRE
    if (!m_stream) {
        return;
    }
    struct pw_buffer *pwBuf = pw_stream_dequeue_buffer(m_stream);
    if (!pwBuf) {
        return;
    }

    struct spa_buffer *spaBuf = pwBuf->buffer;
    if (spaBuf && spaBuf->n_datas > 0 && spaBuf->datas[0].data && spaBuf->datas[0].chunk) {
        const auto *samples = static_cast<const float *>(spaBuf->datas[0].data);
        const uint32_t byteSize = spaBuf->datas[0].chunk->size;
        const uint32_t chans = m_channels.load(std::memory_order_relaxed);
        const uint32_t rate = m_sampleRate.load(std::memory_order_relaxed);
        const uint32_t stride = sizeof(float) * chans;
        const uint32_t frameCount = (stride > 0) ? (byteSize / stride) : 0u;

        if (frameCount > 0) {
            constexpr float kTwoPi = 6.283185307f;
            const float lpAlpha = 1.0f - std::exp(-kTwoPi * 140.0f / static_cast<float>(rate));

            double sumSq = 0.0;
            double bassSq = 0.0;
            for (uint32_t f = 0; f < frameCount; ++f) {
                float mono = 0.0f;
                const uint32_t base = f * chans;
                for (uint32_t c = 0; c < chans; ++c) {
                    mono += samples[base + c];
                }
                mono /= static_cast<float>(chans);
                m_lpState += (mono - m_lpState) * lpAlpha;

                sumSq += static_cast<double>(mono) * static_cast<double>(mono);
                bassSq += static_cast<double>(m_lpState) * static_cast<double>(m_lpState);
            }

            const float invN = 1.0f / static_cast<float>(frameCount);
            const float rms = std::sqrt(static_cast<float>(sumSq) * invN);
            const float bassRms = std::sqrt(static_cast<float>(bassSq) * invN);
            const float dt = static_cast<float>(frameCount) / static_cast<float>(rate);
            const float sens = m_sensitivity.load(std::memory_order_relaxed);

            constexpr float kNoiseFloor = 0.0025f;
            float rawLevel = 0.0f;
            float rawBass = 0.0f;
            if (rms > kNoiseFloor) {
                const float peakInput = std::max(rms, bassRms * 1.15f);
                if (peakInput > m_autoGainPeak) {
                    m_autoGainPeak += (peakInput - m_autoGainPeak) * (1.0f - std::exp(-18.0f * dt));
                } else {
                    m_autoGainPeak = std::max(0.06f, m_autoGainPeak * std::exp(-0.22f * dt));
                }
                const float norm = std::max(0.06f, m_autoGainPeak);
                rawLevel = std::clamp(((rms - kNoiseFloor) / norm) * sens, 0.0f, 1.0f);
                rawBass = std::clamp(((bassRms - kNoiseFloor * 0.8f) / norm) * sens * 1.15f, 0.0f, 1.0f);
            } else {
                m_autoGainPeak = std::max(0.06f, m_autoGainPeak * std::exp(-0.15f * dt));
            }

            const float lvlAlpha = 1.0f - std::exp(-((rawLevel > m_envLevel) ? 28.0f : 7.5f) * dt);
            const float bassAlpha = 1.0f - std::exp(-((rawBass > m_envBass) ? 32.0f : 6.2f) * dt);
            m_envLevel += (rawLevel - m_envLevel) * lvlAlpha;
            m_envBass += (rawBass - m_envBass) * bassAlpha;
            if (m_envLevel < 0.004f) m_envLevel = 0.0f;
            if (m_envBass < 0.004f) m_envBass = 0.0f;

            m_level.store(std::clamp(m_envLevel, 0.0f, 1.0f), std::memory_order_relaxed);
            m_bass.store(std::clamp(m_envBass, 0.0f, 1.0f), std::memory_order_relaxed);
        }
    }

    pw_stream_queue_buffer(m_stream, pwBuf);
#endif
}

void AudioReactiveMonitor::startCapture()
{
#if LINUX_SNOW_HAS_PIPEWIRE
    if (m_loop || m_stream) {
        return;
    }

    static bool s_pwInitialized = false;
    if (!s_pwInitialized) {
        pw_init(nullptr, nullptr);
        s_pwInitialized = true;
    }

    m_loop = pw_thread_loop_new("linux-snow-audio", nullptr);
    if (!m_loop) {
        if (!m_loggedError) {
            m_loggedError = true;
            qWarning() << "[linux-snow] Failed to create PipeWire thread loop for audio-reactive lights.";
        }
        m_active = false;
        return;
    }

    static struct pw_stream_events s_streamEvents {};
    s_streamEvents.version = PW_VERSION_STREAM_EVENTS;
    s_streamEvents.param_changed = onStreamParamChanged;
    s_streamEvents.process = onStreamProcess;

    pw_thread_loop_lock(m_loop);
    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Music",
        PW_KEY_STREAM_CAPTURE_SINK, "true",
        PW_KEY_NODE_NAME, "linux-snow-audio-reactive",
        nullptr);

    m_stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(m_loop),
        "linux-snow-audio",
        props,
        &s_streamEvents,
        this);

    if (!m_stream) {
        pw_thread_loop_unlock(m_loop);
        stopCapture();
        if (!m_loggedError) {
            m_loggedError = true;
            qWarning() << "[linux-snow] Failed to create PipeWire audio monitor stream.";
        }
        m_active = false;
        return;
    }

    uint8_t podBuf[512];
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wold-style-cast"
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(podBuf, sizeof(podBuf));
    struct spa_audio_info_raw rawInfo {};
    rawInfo.format = SPA_AUDIO_FORMAT_F32;
    rawInfo.rate = 48000;
    rawInfo.channels = 2;
    const struct spa_pod *params[1] = {
        spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &rawInfo),
    };
#pragma GCC diagnostic pop

    const int res = pw_stream_connect(
        m_stream,
        PW_DIRECTION_INPUT,
        PW_ID_ANY,
        static_cast<enum pw_stream_flags>(
            PW_STREAM_FLAG_AUTOCONNECT |
            PW_STREAM_FLAG_MAP_BUFFERS |
            PW_STREAM_FLAG_RT_PROCESS),
        params,
        1);

    pw_thread_loop_unlock(m_loop);

    if (res < 0 || pw_thread_loop_start(m_loop) < 0) {
        stopCapture();
        if (!m_loggedError) {
            m_loggedError = true;
            qWarning() << "[linux-snow] PipeWire stream unavailable; audio-reactive lights staying idle.";
        }
        m_active = false;
        return;
    }
    m_loggedError = false;
#else
    m_active = false;
#endif
}

void AudioReactiveMonitor::stopCapture()
{
#if LINUX_SNOW_HAS_PIPEWIRE
    if (m_loop) {
        pw_thread_loop_stop(m_loop);
    }
    if (m_stream) {
        pw_stream_disconnect(m_stream);
        pw_stream_destroy(m_stream);
        m_stream = nullptr;
    }
    if (m_loop) {
        pw_thread_loop_destroy(m_loop);
        m_loop = nullptr;
    }
#endif
    m_lpState = 0.0f;
    m_autoGainPeak = 0.12f;
    m_envLevel = 0.0f;
    m_envBass = 0.0f;
    m_level.store(0.0f, std::memory_order_relaxed);
    m_bass.store(0.0f, std::memory_order_relaxed);
}
