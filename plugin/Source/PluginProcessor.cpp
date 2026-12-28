#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Config.h"
#include <juce_core/juce_core.h>
#include <juce_audio_formats/juce_audio_formats.h>

using json = nlohmann::json;

namespace
{
juce::String sanitizeBaseName(const juce::String& path)
{
    auto name = juce::File::createFileWithoutCheckingPath(path).getFileNameWithoutExtension();
    if (name.isEmpty())
        name = "voxsend_take_" + juce::String(juce::Time::currentTimeMillis());
    return name.replaceCharacters("/\\:*?\"<>| ", "__________");
}
} // namespace

VoxSendAudioProcessor::VoxSendAudioProcessor()
    : AudioProcessor(BusesProperties()
                     .withInput("Input", juce::AudioChannelSet::stereo(), true)
                     .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    ensureLocalDirectories();
    ix::initNetSystem();
    connectToSupabase();
}

VoxSendAudioProcessor::~VoxSendAudioProcessor()
{
    webSocket.stop();
    workerPool.removeAllJobs(true, 3000);
    ix::uninitNetSystem();
}

const juce::String VoxSendAudioProcessor::getName() const { return "VoxSend"; }
bool VoxSendAudioProcessor::acceptsMidi() const { return false; }
bool VoxSendAudioProcessor::producesMidi() const { return true; }
bool VoxSendAudioProcessor::isMidiEffect() const { return false; }
double VoxSendAudioProcessor::getTailLengthSeconds() const { return 0.0; }
int VoxSendAudioProcessor::getNumPrograms() { return 1; }
int VoxSendAudioProcessor::getCurrentProgram() { return 0; }
void VoxSendAudioProcessor::setCurrentProgram(int) {}
const juce::String VoxSendAudioProcessor::getProgramName(int) { return {}; }
void VoxSendAudioProcessor::changeProgramName(int, const juce::String&) {}

void VoxSendAudioProcessor::prepareToPlay(double, int) {}
void VoxSendAudioProcessor::releaseResources() {}

void VoxSendAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    midiMessages.clear();

    juce::SpinLock::ScopedTryLockType lock(bufferLock);
    if (!lock.isLocked() || !shouldPlayAudio.load())
        return;

    const auto source = activePlaybackSource.load();
    const juce::AudioBuffer<float>& activeBuffer =
        (source == PlaybackSource::Autotuned && hasAutotuned.load()) ? autotunedBuffer : originalBuffer;

    if (activeBuffer.getNumSamples() <= 0)
    {
        shouldPlayAudio.store(false);
        return;
    }

    int numSamples = buffer.getNumSamples();
    int currentIdx = playheadIndex.load();
    int available = activeBuffer.getNumSamples() - currentIdx;

    if (available > 0)
    {
        int toCopy = std::min(numSamples, available);

        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        {
            int sourceChan = std::min(channel, activeBuffer.getNumChannels() - 1);
            buffer.copyFrom(channel, 0, activeBuffer, sourceChan, currentIdx, toCopy);
        }
        playheadIndex.fetch_add(toCopy);
    }
    else
    {
        shouldPlayAudio.store(false);
    }
}

juce::AudioProcessorEditor* VoxSendAudioProcessor::createEditor()
{
    return new VoxSendAudioProcessorEditor(*this);
}

bool VoxSendAudioProcessor::hasEditor() const { return true; }
void VoxSendAudioProcessor::getStateInformation(juce::MemoryBlock&) {}
void VoxSendAudioProcessor::setStateInformation(const void*, int) {}

// =============================================================================
// Local Directory Helpers
// =============================================================================

juce::File VoxSendAudioProcessor::getBaseDirectory() const
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("VoxSend");
}

juce::File VoxSendAudioProcessor::getOriginalsDirectory() const
{
    return getBaseDirectory().getChildFile("originals");
}

juce::File VoxSendAudioProcessor::getAutotunedDirectory() const
{
    return getBaseDirectory().getChildFile("autotuned");
}

juce::File VoxSendAudioProcessor::getMidiDirectory() const
{
    return getBaseDirectory().getChildFile("midi");
}

void VoxSendAudioProcessor::ensureLocalDirectories()
{
    getBaseDirectory().createDirectory();
    getOriginalsDirectory().createDirectory();
    getAutotunedDirectory().createDirectory();
    getMidiDirectory().createDirectory();
}

juce::Array<juce::File> VoxSendAudioProcessor::getLocalOriginalFiles() const
{
    auto files = getOriginalsDirectory().findChildFiles(juce::File::findFiles, false, "*.wav");
    files.sort();
    // Reverse so newest timestamps appear first
    juce::Array<juce::File> reversed;
    for (int i = files.size() - 1; i >= 0; --i)
        reversed.add(files[i]);
    return reversed;
}

void VoxSendAudioProcessor::setStatusMessage(const juce::String& msg)
{
    juce::SpinLock::ScopedLockType lock(statusLock);
    statusMessage = msg;
}

juce::String VoxSendAudioProcessor::getStatusMessage() const
{
    juce::SpinLock::ScopedLockType lock(statusLock);
    return statusMessage;
}

juce::String VoxSendAudioProcessor::getActiveFileName() const
{
    juce::SpinLock::ScopedLockType lock(fileLock);
    return currentOriginalFile.existsAsFile() ? currentOriginalFile.getFileName() : juce::String();
}

juce::File VoxSendAudioProcessor::getOriginalAudioFile() const
{
    juce::SpinLock::ScopedLockType lock(fileLock);
    return currentOriginalFile;
}

juce::File VoxSendAudioProcessor::getAutotunedAudioFile() const
{
    juce::SpinLock::ScopedLockType lock(fileLock);
    return currentAutotunedFile;
}

juce::File VoxSendAudioProcessor::getMidiFile() const
{
    juce::SpinLock::ScopedLockType lock(fileLock);
    return currentMidiFile;
}

// =============================================================================
// Supabase Relay Networking
// =============================================================================

juce::String VoxSendAudioProcessor::getAuthKey() const
{
    juce::String serviceKey(ENV_SUPABASE_SERVICE_ROLE_KEY);
    if (serviceKey.isNotEmpty() && !serviceKey.startsWith("@"))
        return serviceKey;
    return juce::String(ENV_SUPABASE_ANON_KEY);
}

juce::String VoxSendAudioProcessor::buildAuthHeaders() const
{
    const auto key = getAuthKey();
    return "apikey: " + key + "\r\nAuthorization: Bearer " + key + "\r\n";
}

void VoxSendAudioProcessor::connectToSupabase()
{
    juce::String url = juce::String(ENV_SUPABASE_URL).replace("https://", "wss://") +
                       "/realtime/v1/websocket?apikey=" + juce::String(ENV_SUPABASE_ANON_KEY) + "&vsn=1.0.0";

    webSocket.setUrl(url.toStdString());

    webSocket.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
        handleWebSocketMessage(msg);
    });

    webSocket.start();
}

void VoxSendAudioProcessor::handleWebSocketMessage(const ix::WebSocketMessagePtr& msg)
{
    if (msg->type == ix::WebSocketMessageType::Open)
    {
        setStatusMessage("Connected to Supabase. Joining channel...");

        json joinMsg = {
            {"topic", "realtime:public:audio_memos"},
            {"event", "phx_join"},
            {"payload", {
                {"config", {
                    {"postgres_changes", {{
                        {"event", "INSERT"},
                        {"schema", "public"},
                        {"table", "audio_memos"}
                    }}}
                }}
            }},
            {"ref", "1"}
        };

        webSocket.send(joinMsg.dump());

        // Catch up on any recordings sent while plugin was closed
        workerPool.addJob([this]() { fetchPendingMemos(); });
    }
    else if (msg->type == ix::WebSocketMessageType::Message)
    {
        try
        {
            auto j = json::parse(msg->str);
            if (j.contains("event") && j["event"] == "postgres_changes")
            {
                if (j.contains("payload") && j["payload"].contains("data") && j["payload"]["data"].contains("record"))
                {
                    auto record = j["payload"]["data"]["record"];
                    if (record.contains("storage_path") && record["storage_path"].is_string())
                    {
                        juce::String storagePath(record["storage_path"].get<std::string>());
                        juce::String memoId;
                        if (record.contains("id") && record["id"].is_string())
                            memoId = juce::String(record["id"].get<std::string>());

                        setStatusMessage("Incoming recording. Downloading...");
                        workerPool.addJob([this, memoId, storagePath]() {
                            downloadAudioMemo(memoId, storagePath);
                        });
                    }
                }
            }
            else if (j.contains("event") && j["event"] == "phx_reply")
            {
                if (!hasOriginal.load())
                    setStatusMessage("Listening for Mobile Sends...");
            }
        }
        catch (const std::exception& e)
        {
            juce::Logger::writeToLog("JSON Parse Error: " + juce::String(e.what()));
        }
    }
}

void VoxSendAudioProcessor::fetchPendingMemos()
{
    juce::String queryUrl = juce::String(ENV_SUPABASE_URL) +
                            "/rest/v1/audio_memos?select=id,storage_path,created_at&order=created_at.asc";

    int statusCode = 0;
    auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                       .withHttpRequestCmd("GET")
                       .withExtraHeaders(buildAuthHeaders())
                       .withStatusCode(&statusCode)
                       .withConnectionTimeoutMs(10000);

    std::unique_ptr<juce::InputStream> stream(juce::URL(queryUrl).createInputStream(options));
    if (stream == nullptr || statusCode < 200 || statusCode >= 300)
        return;

    const auto body = stream->readEntireStreamAsString().toStdString();
    try
    {
        auto rows = json::parse(body);
        if (!rows.is_array())
            return;

        for (const auto& row : rows)
        {
            if (row.contains("storage_path") && row["storage_path"].is_string())
            {
                juce::String storagePath(row["storage_path"].get<std::string>());
                juce::String memoId;
                if (row.contains("id") && row["id"].is_string())
                    memoId = juce::String(row["id"].get<std::string>());

                downloadAudioMemo(memoId, storagePath);
            }
        }
    }
    catch (const std::exception& e)
    {
        juce::Logger::writeToLog("Catch-up JSON Parse Error: " + juce::String(e.what()));
    }
}

void VoxSendAudioProcessor::downloadAudioMemo(const juce::String& memoId, const juce::String& storagePath)
{
    ensureLocalDirectories();
    double startTime = juce::Time::getMillisecondCounterHiRes();

    juce::String dlUrl = juce::String(ENV_SUPABASE_URL) +
                         "/storage/v1/object/" + juce::String(ENV_SUPABASE_STORAGE_BUCKET) + "/" + storagePath;

    int statusCode = 0;
    auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                       .withHttpRequestCmd("GET")
                       .withExtraHeaders(buildAuthHeaders())
                       .withStatusCode(&statusCode)
                       .withConnectionTimeoutMs(15000);

    std::unique_ptr<juce::InputStream> httpStream(juce::URL(dlUrl).createInputStream(options));
    if (httpStream == nullptr || statusCode < 200 || statusCode >= 300)
    {
        if (statusCode == 404)
            return; // Already downloaded & cleaned up by another instance
        setStatusMessage("Failed to download from Supabase (HTTP " + juce::String(statusCode) + ").");
        return;
    }

    juce::MemoryBlock memBlock;
    httpStream->readIntoMemoryBlock(memBlock);
    if (memBlock.getSize() == 0)
    {
        setStatusMessage("Downloaded file was empty. Cloud copy kept.");
        return;
    }

    // Validate WAV payload before saving or deleting from cloud
    std::unique_ptr<juce::InputStream> wavStream = std::make_unique<juce::MemoryInputStream>(memBlock, false);
    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::AudioFormatReader> reader(wavFormat.createReaderFor(wavStream.release(), true));

    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        setStatusMessage("Invalid WAV payload. Cloud copy kept for safety.");
        return;
    }

    // Atomic local save to ~/Music/VoxSend/originals/<baseName>.wav
    const juce::String baseName = sanitizeBaseName(storagePath);
    const juce::File targetFile = getOriginalsDirectory().getChildFile(baseName + ".wav");
    const juce::File tempFile = getOriginalsDirectory().getChildFile(baseName + ".wav.tmp");

    bool writeOk = false;
    {
        if (tempFile.existsAsFile())
            tempFile.deleteFile();
        juce::FileOutputStream outStream(tempFile);
        if (outStream.openedOk())
        {
            outStream.write(memBlock.getData(), memBlock.getSize());
            outStream.flush();
            writeOk = outStream.getStatus().wasOk() && tempFile.getSize() > 0;
        }
    }

    if (!writeOk)
    {
        tempFile.deleteFile();
        setStatusMessage("Local disk save failed. Cloud copy kept.");
        return;
    }

    if (targetFile.existsAsFile())
        targetFile.deleteFile();
    if (!tempFile.moveFileTo(targetFile))
    {
        tempFile.deleteFile();
        setStatusMessage("Could not finalize local WAV file. Cloud copy kept.");
        return;
    }

    // Load original audio into memory WITHOUT running autotune or MIDI extraction
    juce::AudioBuffer<float> loadedOriginal((int)reader->numChannels, (int)reader->lengthInSamples);
    reader->read(&loadedOriginal, 0, (int)reader->lengthInSamples, 0, true, true);
    const double loadedSampleRate = reader->sampleRate > 0 ? reader->sampleRate : 44100.0;

    {
        juce::SpinLock::ScopedLockType lock(bufferLock);
        shouldPlayAudio.store(false);
        playheadIndex.store(0);
        originalBuffer = std::move(loadedOriginal);
        originalSampleRate = loadedSampleRate;
        autotunedBuffer.setSize(0, 0);
        hasOriginal.store(true);
        hasAutotuned.store(false);
        hasMidi.store(false);
        activePlaybackSource.store(PlaybackSource::Original);
    }

    {
        juce::SpinLock::ScopedLockType lock(fileLock);
        currentOriginalFile = targetFile;
        currentAutotunedFile = juce::File();
        currentMidiFile = juce::File();
    }

    // Local save is verified -> delete ephemeral copy from Supabase cloud relay
    deleteFromCloud(memoId, storagePath);

    double elapsedMs = juce::Time::getMillisecondCounterHiRes() - startTime;
    setStatusMessage("Saved locally (" + juce::String(elapsedMs, 0) + " ms)\n" +
                     targetFile.getFileName() + " — choose an action.");
}

void VoxSendAudioProcessor::deleteFromCloud(const juce::String& memoId, const juce::String& storagePath)
{
    const auto headers = buildAuthHeaders();

    // 1. Delete WAV object from Supabase Storage
    {
        juce::String storageDeleteUrl = juce::String(ENV_SUPABASE_URL) +
                                        "/storage/v1/object/" + juce::String(ENV_SUPABASE_STORAGE_BUCKET) + "/" + storagePath;
        int statusCode = 0;
        auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                           .withHttpRequestCmd("DELETE")
                           .withExtraHeaders(headers)
                           .withStatusCode(&statusCode)
                           .withConnectionTimeoutMs(10000);
        std::unique_ptr<juce::InputStream> stream(juce::URL(storageDeleteUrl).createInputStream(options));
        if (statusCode != 200 && statusCode != 204 && statusCode != 404)
        {
            juce::Logger::writeToLog("Cloud storage delete warning (HTTP " + juce::String(statusCode) + ") for " + storagePath);
        }
    }

    // 2. Delete relay queue row from public.audio_memos
    if (memoId.isNotEmpty())
    {
        juce::String rowDeleteUrl = juce::String(ENV_SUPABASE_URL) +
                                    "/rest/v1/audio_memos?id=eq." + memoId;
        int statusCode = 0;
        auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                           .withHttpRequestCmd("DELETE")
                           .withExtraHeaders(headers)
                           .withStatusCode(&statusCode)
                           .withConnectionTimeoutMs(10000);
        std::unique_ptr<juce::InputStream> stream(juce::URL(rowDeleteUrl).createInputStream(options));
        if (statusCode != 200 && statusCode != 204 && statusCode != 404)
        {
            juce::Logger::writeToLog("Cloud DB row delete warning (HTTP " + juce::String(statusCode) + ") for id " + memoId);
        }
    }
}

void VoxSendAudioProcessor::loadOriginalFromFile(const juce::File& file)
{
    if (!file.existsAsFile() || isProcessing.load())
        return;

    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::AudioFormatReader> reader(wavFormat.createReaderFor(file.createInputStream().release(), true));
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        setStatusMessage("Failed to load local WAV: " + file.getFileName());
        return;
    }

    juce::AudioBuffer<float> loadedOriginal((int)reader->numChannels, (int)reader->lengthInSamples);
    reader->read(&loadedOriginal, 0, (int)reader->lengthInSamples, 0, true, true);
    const double loadedSampleRate = reader->sampleRate > 0 ? reader->sampleRate : 44100.0;

    // Check if previously generated outputs exist for this local recording
    const auto baseName = file.getFileNameWithoutExtension();
    const auto existingAutotuned = getAutotunedDirectory().getChildFile(baseName + "_autotuned.wav");
    const auto existingAutotunedMidi = getMidiDirectory().getChildFile(baseName + "_autotuned.mid");
    const auto existingOriginalMidi = getMidiDirectory().getChildFile(baseName + "_original.mid");

    juce::AudioBuffer<float> loadedAutotuned;
    double loadedAutotunedSR = loadedSampleRate;
    bool foundAutotuned = false;
    if (existingAutotuned.existsAsFile())
    {
        std::unique_ptr<juce::AudioFormatReader> tunedReader(wavFormat.createReaderFor(existingAutotuned.createInputStream().release(), true));
        if (tunedReader != nullptr && tunedReader->lengthInSamples > 0)
        {
            loadedAutotuned.setSize((int)tunedReader->numChannels, (int)tunedReader->lengthInSamples);
            tunedReader->read(&loadedAutotuned, 0, (int)tunedReader->lengthInSamples, 0, true, true);
            loadedAutotunedSR = tunedReader->sampleRate > 0 ? tunedReader->sampleRate : 44100.0;
            foundAutotuned = true;
        }
    }

    juce::File foundMidi;
    if (existingAutotunedMidi.existsAsFile())
        foundMidi = existingAutotunedMidi;
    else if (existingOriginalMidi.existsAsFile())
        foundMidi = existingOriginalMidi;

    {
        juce::SpinLock::ScopedLockType lock(bufferLock);
        shouldPlayAudio.store(false);
        playheadIndex.store(0);
        originalBuffer = std::move(loadedOriginal);
        originalSampleRate = loadedSampleRate;
        autotunedBuffer = std::move(loadedAutotuned);
        autotunedSampleRate = loadedAutotunedSR;
        hasOriginal.store(true);
        hasAutotuned.store(foundAutotuned);
        hasMidi.store(foundMidi.existsAsFile());
        activePlaybackSource.store(PlaybackSource::Original);
    }

    {
        juce::SpinLock::ScopedLockType lock(fileLock);
        currentOriginalFile = file;
        currentAutotunedFile = foundAutotuned ? existingAutotuned : juce::File();
        currentMidiFile = foundMidi;
    }

    setStatusMessage("Loaded local take:\n" + file.getFileName());
}

// =============================================================================
// Playback Controls
// =============================================================================

void VoxSendAudioProcessor::playOriginalAudio()
{
    if (!hasOriginal.load()) return;
    activePlaybackSource.store(PlaybackSource::Original);
    playheadIndex.store(0);
    shouldPlayAudio.store(true);
}

void VoxSendAudioProcessor::playAutotunedAudio()
{
    if (!hasAutotuned.load()) return;
    activePlaybackSource.store(PlaybackSource::Autotuned);
    playheadIndex.store(0);
    shouldPlayAudio.store(true);
}

void VoxSendAudioProcessor::stopAudio()
{
    shouldPlayAudio.store(false);
    playheadIndex.store(0);
}

// =============================================================================
// Core DSP Helpers (existing POC math preserved verbatim)
// =============================================================================

juce::AudioBuffer<float> VoxSendAudioProcessor::runAutotune(const juce::AudioBuffer<float>& source, double sampleRate) const
{
    const int totalSamples = source.getNumSamples();
    const int numChannels = source.getNumChannels();
    juce::AudioBuffer<float> autotunedResult(numChannels, totalSamples);
    autotunedResult.clear();

    const double sr = sampleRate > 0 ? sampleRate : 44100.0;

    if (totalSamples > 2048)
    {
        adamski::PitchYIN localPitchDetector(sr, 1024);
        signalsmith::stretch::SignalsmithStretch<float> localStretch;
        localStretch.presetDefault(numChannels, sr);

        const float* readPtr = source.getReadPointer(0);
        float lastValidOfflinePitch = 0.0f;

        int chunkSize = 1024;
        for (int i = 0; i < totalSamples; i += chunkSize)
        {
            int toCopy = std::min(chunkSize, totalSamples - i);

            // Pitch Detection
            float detectedPitch = lastValidOfflinePitch;
            if (i <= totalSamples - 2048)
            {
                float pitch = localPitchDetector.getPitchInHz(readPtr + i);
                if (pitch > 50.0f && pitch < 2000.0f)
                {
                    detectedPitch = pitch;
                    lastValidOfflinePitch = pitch;
                }
            }
            else if (lastValidOfflinePitch > 0.0f)
            {
                detectedPitch = lastValidOfflinePitch;
            }

            // Pitch Correction Ratio
            float shiftRatio = 1.0f;
            if (detectedPitch > 50.0f && detectedPitch < 2000.0f)
            {
                float midiFloat = 69.0f + 12.0f * std::log2(detectedPitch / 440.0f);
                float snappedMidi = std::round(midiFloat);
                float targetFreq = 440.0f * std::pow(2.0f, (snappedMidi - 69.0f) / 12.0f);
                shiftRatio = targetFreq / detectedPitch;
            }

            // Process Autotune Chunk
            localStretch.setTransposeFactor(shiftRatio);

            std::vector<const float*> readPointers;
            std::vector<float*> writePointers;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                readPointers.push_back(source.getReadPointer(ch, i));
                writePointers.push_back(autotunedResult.getWritePointer(ch, i));
            }

            localStretch.process(readPointers.data(), toCopy, writePointers.data(), toCopy);
        }
    }
    else
    {
        for (int ch = 0; ch < numChannels; ++ch)
            autotunedResult.copyFrom(ch, 0, source, ch, 0, totalSamples);
    }

    return autotunedResult;
}

bool VoxSendAudioProcessor::saveWavBufferToFile(const juce::AudioBuffer<float>& buffer, double sampleRate, const juce::File& targetFile) const
{
    if (buffer.getNumSamples() <= 0)
        return false;

    const juce::File tempFile = targetFile.getSiblingFile(targetFile.getFileName() + ".tmp");
    if (tempFile.existsAsFile())
        tempFile.deleteFile();

    bool ok = false;
    {
        juce::WavAudioFormat wavFormat;
        std::unique_ptr<juce::FileOutputStream> outStream(tempFile.createOutputStream());
        if (outStream != nullptr)
        {
            const double sr = sampleRate > 0 ? sampleRate : 44100.0;
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(outStream.get(), sr, (unsigned int)buffer.getNumChannels(), 16, {}, 0));
            if (writer != nullptr)
            {
                outStream.release(); // writer takes ownership
                ok = writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples());
            }
        }
    }

    if (!ok)
    {
        tempFile.deleteFile();
        return false;
    }

    if (targetFile.existsAsFile())
        targetFile.deleteFile();
    return tempFile.moveFileTo(targetFile);
}

bool VoxSendAudioProcessor::extractMidiFromBuffer(const juce::AudioBuffer<float>& source, double sampleRate, const juce::File& targetMidiFile) const
{
    const int totalSamples = source.getNumSamples();
    if (totalSamples <= 0)
        return false;

    const double sr = sampleRate > 0 ? sampleRate : 44100.0;
    const int chunkSize = 1024;

    // Detect pitch profile directly on the provided source buffer
    // (raw original for Option 2, newly autotuned audio for Option 3)
    std::vector<float> localPitchProfile;
    if (totalSamples > 2048)
    {
        adamski::PitchYIN localPitchDetector(sr, 1024);
        const float* readPtr = source.getReadPointer(0);
        for (int i = 0; i <= totalSamples - 2048; i += chunkSize)
            localPitchProfile.push_back(localPitchDetector.getPitchInHz(readPtr + i));
    }

    if (localPitchProfile.empty())
        return false;

    juce::MidiMessageSequence midiSequence;

    // Set Tempo to 120 BPM
    juce::MidiMessage tempoEvent = juce::MidiMessage::tempoMetaEvent(500000);
    tempoEvent.setTimeStamp(0.0);
    midiSequence.addEvent(tempoEvent, 0.0);

    float currentMidiNote = 0.0f;
    bool isNoteOn = false;
    float envelopeFollower = 0.0f;
    int samplesSinceLastMidiEvent = 0;
    float lastValidPitchOffline = 0.0f;

    // Ticks calculation for 120 BPM (960 ticks per quarter note -> 1920 ticks per second)
    double ticksPerSecond = 1920.0;

    for (int i = 0; i < totalSamples; i += chunkSize)
    {
        int toCopy = std::min(chunkSize, totalSamples - i);

        float rms = source.getRMSLevel(0, i, toCopy);
        envelopeFollower = 0.1f * rms + 0.9f * envelopeFollower;
        float threshold = juce::Decibels::decibelsToGain(-40.0f);

        size_t pitchIndex = (size_t)(i / 1024);
        float detectedPitch = lastValidPitchOffline;
        if (pitchIndex < localPitchProfile.size())
        {
            float p = localPitchProfile[pitchIndex];
            if (p > 50.0f && p < 2000.0f)
            {
                detectedPitch = p;
                lastValidPitchOffline = p;
            }
        }

        if (detectedPitch > 50.0f && detectedPitch < 2000.0f)
        {
            float midiFloat = 69.0f + 12.0f * std::log2(detectedPitch / 440.0f);
            float snappedMidi = std::round(midiFloat);

            samplesSinceLastMidiEvent += toCopy;
            double timestamp = ((double)i / sr) * ticksPerSecond;

            if (samplesSinceLastMidiEvent > 2205)
            {
                if (envelopeFollower > threshold && !isNoteOn)
                {
                    currentMidiNote = snappedMidi;
                    isNoteOn = true;
                    midiSequence.addEvent(juce::MidiMessage::noteOn(1, (int)currentMidiNote, 1.0f), timestamp);
                    samplesSinceLastMidiEvent = 0;
                }
                else if (envelopeFollower <= (threshold * 0.8f) && isNoteOn)
                {
                    isNoteOn = false;
                    midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
                    samplesSinceLastMidiEvent = 0;
                }
                else if (isNoteOn && std::abs(snappedMidi - currentMidiNote) >= 0.5f)
                {
                    midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
                    currentMidiNote = snappedMidi;
                    midiSequence.addEvent(juce::MidiMessage::noteOn(1, (int)currentMidiNote, 1.0f), timestamp);
                    samplesSinceLastMidiEvent = 0;
                }
            }
        }
        else if (isNoteOn)
        {
            isNoteOn = false;
            double timestamp = ((double)i / sr) * ticksPerSecond;
            midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
        }
    }

    if (isNoteOn)
    {
        double timestamp = ((double)totalSamples / sr) * ticksPerSecond;
        midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
    }

    midiSequence.updateMatchedPairs();

    juce::MidiFile midiFile;
    midiFile.setTicksPerQuarterNote(960);
    midiFile.addTrack(midiSequence);

    const juce::File tempFile = targetMidiFile.getSiblingFile(targetMidiFile.getFileName() + ".tmp");
    if (tempFile.existsAsFile())
        tempFile.deleteFile();

    bool ok = false;
    {
        juce::FileOutputStream stream(tempFile);
        if (stream.openedOk())
            ok = midiFile.writeTo(stream, 1);
    }

    if (!ok)
    {
        tempFile.deleteFile();
        return false;
    }

    if (targetMidiFile.existsAsFile())
        targetMidiFile.deleteFile();
    return tempFile.moveFileTo(targetMidiFile);
}

// =============================================================================
// On-Demand 3-Mode Processing Actions
// =============================================================================

void VoxSendAudioProcessor::processAutotuneOnly()
{
    if (!hasOriginal.load() || isProcessing.exchange(true))
        return;

    workerPool.addJob([this]() {
        setStatusMessage("Autotuning original recording...");

        juce::AudioBuffer<float> sourceCopy;
        double sr = 44100.0;
        juce::File origFile;
        {
            juce::SpinLock::ScopedLockType lock(bufferLock);
            sourceCopy = originalBuffer;
            sr = originalSampleRate;
        }
        {
            juce::SpinLock::ScopedLockType lock(fileLock);
            origFile = currentOriginalFile;
        }

        ensureLocalDirectories();
        const auto targetWav = getAutotunedDirectory().getChildFile(origFile.getFileNameWithoutExtension() + "_autotuned.wav");
        auto tuned = runAutotune(sourceCopy, sr);
        const bool saved = saveWavBufferToFile(tuned, sr, targetWav);

        if (saved)
        {
            {
                juce::SpinLock::ScopedLockType lock(bufferLock);
                autotunedBuffer = std::move(tuned);
                autotunedSampleRate = sr;
                hasAutotuned.store(true);
            }
            {
                juce::SpinLock::ScopedLockType lock(fileLock);
                currentAutotunedFile = targetWav;
            }
            setStatusMessage("Autotuned audio saved:\n" + targetWav.getFileName());
        }
        else
        {
            setStatusMessage("Failed to save autotuned audio.");
        }

        isProcessing.store(false);
    });
}

void VoxSendAudioProcessor::processExtractMidiOnly()
{
    if (!hasOriginal.load() || isProcessing.exchange(true))
        return;

    workerPool.addJob([this]() {
        setStatusMessage("Extracting MIDI from original recording...");

        juce::AudioBuffer<float> sourceCopy;
        double sr = 44100.0;
        juce::File origFile;
        {
            juce::SpinLock::ScopedLockType lock(bufferLock);
            sourceCopy = originalBuffer;
            sr = originalSampleRate;
        }
        {
            juce::SpinLock::ScopedLockType lock(fileLock);
            origFile = currentOriginalFile;
        }

        ensureLocalDirectories();
        const auto targetMidi = getMidiDirectory().getChildFile(origFile.getFileNameWithoutExtension() + "_original.mid");
        const bool saved = extractMidiFromBuffer(sourceCopy, sr, targetMidi);

        if (saved)
        {
            {
                juce::SpinLock::ScopedLockType lock(fileLock);
                currentMidiFile = targetMidi;
            }
            hasMidi.store(true);
            setStatusMessage("MIDI extracted from original:\n" + targetMidi.getFileName());
        }
        else
        {
            setStatusMessage("Failed to extract MIDI from original.");
        }

        isProcessing.store(false);
    });
}

void VoxSendAudioProcessor::processAutotuneAndExtractMidi()
{
    if (!hasOriginal.load() || isProcessing.exchange(true))
        return;

    workerPool.addJob([this]() {
        setStatusMessage("Step 1/2: Autotuning original recording...");

        juce::AudioBuffer<float> sourceCopy;
        double sr = 44100.0;
        juce::File origFile;
        {
            juce::SpinLock::ScopedLockType lock(bufferLock);
            sourceCopy = originalBuffer;
            sr = originalSampleRate;
        }
        {
            juce::SpinLock::ScopedLockType lock(fileLock);
            origFile = currentOriginalFile;
        }

        ensureLocalDirectories();
        const auto baseName = origFile.getFileNameWithoutExtension();
        const auto targetWav = getAutotunedDirectory().getChildFile(baseName + "_autotuned.wav");
        const auto targetMidi = getMidiDirectory().getChildFile(baseName + "_autotuned.mid");

        // Step 1: Autotune original and save new autotuned .wav file
        auto tuned = runAutotune(sourceCopy, sr);
        const bool wavSaved = saveWavBufferToFile(tuned, sr, targetWav);

        if (!wavSaved)
        {
            setStatusMessage("Failed to save autotuned audio.");
            isProcessing.store(false);
            return;
        }

        // Step 2: Extract MIDI using the newly autotuned audio buffer
        setStatusMessage("Step 2/2: Extracting MIDI from autotuned audio...");
        const bool midiSaved = extractMidiFromBuffer(tuned, sr, targetMidi);

        {
            juce::SpinLock::ScopedLockType lock(bufferLock);
            autotunedBuffer = std::move(tuned);
            autotunedSampleRate = sr;
            hasAutotuned.store(true);
        }
        {
            juce::SpinLock::ScopedLockType lock(fileLock);
            currentAutotunedFile = targetWav;
            if (midiSaved)
                currentMidiFile = targetMidi;
        }

        if (midiSaved)
        {
            hasMidi.store(true);
            setStatusMessage("Autotuned audio & MIDI saved:\n" + targetMidi.getFileName());
        }
        else
        {
            setStatusMessage("Autotuned saved; MIDI extraction failed.");
        }

        isProcessing.store(false);
    });
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VoxSendAudioProcessor();
}
