#pragma once

#include <atomic>
#include <cstdint>

struct pw_thread_loop;
struct pw_stream;

class AudioReactiveMonitor
{
public:
    AudioReactiveMonitor() = default;
    ~AudioReactiveMonitor();

    AudioReactiveMonitor(const AudioReactiveMonitor &) = delete;
    AudioReactiveMonitor &operator=(const AudioReactiveMonitor &) = delete;

    void setActive(bool active);
    void setSensitivity(float sensitivity);

    bool isActive() const { return m_active; }
    float level() const { return m_level.load(std::memory_order_relaxed); }
    float bass() const { return m_bass.load(std::memory_order_relaxed); }

    static constexpr bool isSupported()
    {
#if LINUX_SNOW_HAS_PIPEWIRE
        return true;
#else
        return false;
#endif
    }

    // Real-time stream callback entry point
    void handleProcess();
    void updateNegotiatedFormat(uint32_t sampleRate, uint32_t channels);

private:
    void startCapture();
    void stopCapture();

    bool m_active = false;
    bool m_loggedError = false;
    std::atomic<float> m_sensitivity{1.0f};
    std::atomic<float> m_level{0.0f};
    std::atomic<float> m_bass{0.0f};

    std::atomic<uint32_t> m_sampleRate{48000};
    std::atomic<uint32_t> m_channels{2};
    float m_lpState = 0.0f;
    float m_autoGainPeak = 0.12f;
    float m_envLevel = 0.0f;
    float m_envBass = 0.0f;

    pw_thread_loop *m_loop = nullptr;
    pw_stream *m_stream = nullptr;
};
