#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <atomic>
#include <mutex>

struct RadioConfig
{
    juce::String host { "127.0.0.1" };
    int port { 8000 };
    juce::String mount { "/radio.ogg" };
    juce::String username { "source" };
    juce::String password { "hackme_discnative" };
    juce::String stationName { "Radio Patiperro Power by DZL" };
    juce::String stationDescription { "Radio Online Automatizada • Power by DZL" };
    juce::String genre { "Electronic / DJ Mix" };
    juce::String publicUrl { "" };
    int qualityIndex { 5 }; // OggVorbisAudioFormat quality (0..10, 5 ~= 160 kbps)
    bool autoReconnect { true };
};

class RadioStreamer : public juce::Thread
{
public:
    RadioStreamer();
    ~RadioStreamer() override;

    // Configuration persistence (settings.json + SecretStore for password)
    static RadioConfig loadConfig();
    static void saveConfig(const RadioConfig& cfg);

    // Control API (UI / Message thread)
    bool startStreaming(const RadioConfig& config, double sampleRate, int numChannels = 2);
    void stopStreaming();

    // Real-time safe: pushes master buffer into lock-free ring buffer (no malloc, no locks)
    void pushAudioBlock(const juce::AudioBuffer<float>& buffer, int numSamples);

    // Async Icecast metadata update (Now Playing + static now_playing.json for OGG web player)
    void updateNowPlaying(const juce::String& artist,
                          const juce::String& title,
                          const juce::String& blockName = {},
                          const juce::String& nextSong = {});

    // Telemetry (thread-safe)
    bool isStreaming() const { return streaming.load(std::memory_order_relaxed); }
    bool isConnected() const { return connected.load(std::memory_order_relaxed); }
    int64_t getBytesSent() const { return bytesSent.load(std::memory_order_relaxed); }
    double getStreamDurationSeconds() const { return durationSeconds.load(std::memory_order_relaxed); }
    double getSampleRate() const { return currentSampleRate; }
    juce::String getLastError() const;
    juce::String getStatusText() const;
    RadioConfig getActiveConfig() const;

    void run() override;

private:
    class IcecastSocketOutputStream;

    bool connectAndHandshake(std::unique_ptr<juce::StreamingSocket>& outSocket, juce::String& outError);
    void setLastError(const juce::String& err);
    void setStatusText(const juce::String& status);

    static constexpr int fifoSize = 131072; // ~2.7s at 48kHz
    juce::AbstractFifo fifo { fifoSize };
    juce::AudioBuffer<float> fifoBuffer;

    RadioConfig activeConfig;
    mutable std::mutex stateMutex;
    juce::String lastError;
    juce::String statusText { "OFFLINE" };
    juce::String lastMetadataSong;

    std::atomic<bool> streaming { false };
    std::atomic<bool> connected { false };
    std::atomic<int64_t> bytesSent { 0 };
    std::atomic<int64_t> totalStreamedSamples { 0 };
    std::atomic<double> durationSeconds { 0.0 };

    double currentSampleRate { 44100.0 };
    int channels { 2 };

    juce::WaitableEvent wakeEvent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RadioStreamer)
};
