#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <ixwebsocket/IXWebSocket.h>
#include <nlohmann/json.hpp>
#include <pitch_detector.h>
#include <signalsmith-stretch.h>
#include <vector>

class VoxSendAudioProcessor : public juce::AudioProcessor
{
public:
    enum class PlaybackSource
    {
        Original,
        Autotuned
    };

    VoxSendAudioProcessor();
    ~VoxSendAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Supabase Methods
    void connectToSupabase();

    // Local library & playback control
    juce::Array<juce::File> getLocalOriginalFiles() const;
    void loadOriginalFromFile(const juce::File& file);
    void playOriginalAudio();
    void playAutotunedAudio();
    void stopAudio();

    // On-demand 3-mode processing (async on worker thread)
    void processAutotuneOnly();
    void processExtractMidiOnly();
    void processAutotuneAndExtractMidi();

    // Export file getters (persistent local files on disk)
    juce::File getOriginalAudioFile() const;
    juce::File getAutotunedAudioFile() const;
    juce::File getMidiFile() const;

    // State queries for UI
    bool hasOriginalReady() const { return hasOriginal.load(); }
    bool hasAutotunedReady() const { return hasAutotuned.load(); }
    bool hasMidiReady() const { return hasMidi.load(); }
    bool isBusyProcessing() const { return isProcessing.load(); }
    juce::String getStatusMessage() const;
    juce::String getActiveFileName() const;

private:
    // Local directory setup
    void ensureLocalDirectories();
    juce::File getBaseDirectory() const;
    juce::File getOriginalsDirectory() const;
    juce::File getAutotunedDirectory() const;
    juce::File getMidiDirectory() const;

    // Cloud relay helpers
    juce::String getAuthKey() const;
    juce::String buildAuthHeaders() const;
    void handleWebSocketMessage(const ix::WebSocketMessagePtr& msg);
    void fetchPendingMemos();
    void downloadAudioMemo(const juce::String& memoId, const juce::String& storagePath);
    void deleteFromCloud(const juce::String& memoId, const juce::String& storagePath);

    // Core DSP helpers (existing POC math preserved verbatim)
    juce::AudioBuffer<float> runAutotune(const juce::AudioBuffer<float>& source, double sampleRate) const;
    bool extractMidiFromBuffer(const juce::AudioBuffer<float>& source, double sampleRate, const juce::File& targetMidiFile) const;
    bool saveWavBufferToFile(const juce::AudioBuffer<float>& buffer, double sampleRate, const juce::File& targetFile) const;

    // Thread-safe setters
    void setStatusMessage(const juce::String& msg);

    ix::WebSocket webSocket;
    juce::ThreadPool workerPool { 1 };

    mutable juce::SpinLock statusLock;
    juce::String statusMessage { "Disconnected" };

    // Audio buffers guarded by bufferLock
    juce::SpinLock bufferLock;
    juce::AudioBuffer<float> originalBuffer;
    double originalSampleRate = 44100.0;
    juce::AudioBuffer<float> autotunedBuffer;
    double autotunedSampleRate = 44100.0;

    // Active file paths guarded by fileLock
    mutable juce::SpinLock fileLock;
    juce::File currentOriginalFile;
    juce::File currentAutotunedFile;
    juce::File currentMidiFile;

    std::atomic<PlaybackSource> activePlaybackSource { PlaybackSource::Original };
    std::atomic<bool> hasOriginal { false };
    std::atomic<bool> hasAutotuned { false };
    std::atomic<bool> hasMidi { false };
    std::atomic<bool> isProcessing { false };
    std::atomic<int> playheadIndex { 0 };
    std::atomic<bool> shouldPlayAudio { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoxSendAudioProcessor)
};
