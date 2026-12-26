#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Config.h"
#include <juce_core/juce_core.h>
#include <juce_audio_formats/juce_audio_formats.h>

using json = nlohmann::json;

VoxSendAudioProcessor::VoxSendAudioProcessor()
    : AudioProcessor(BusesProperties()
                     .withInput("Input", juce::AudioChannelSet::stereo(), true)
                     .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    ix::initNetSystem();
    connectToSupabase();
}

VoxSendAudioProcessor::~VoxSendAudioProcessor()
{
    webSocket.stop();
    ix::uninitNetSystem();
}

const juce::String VoxSendAudioProcessor::getName() const { return "VoxSend"; }
bool VoxSendAudioProcessor::acceptsMidi() const { return false; }
bool VoxSendAudioProcessor::producesMidi() const { return true; }
bool VoxSendAudioProcessor::isMidiEffect() const { return false; }
double VoxSendAudioProcessor::getTailLengthSeconds() const { return 0.0; }
int VoxSendAudioProcessor::getNumPrograms() { return 1; }
int VoxSendAudioProcessor::getCurrentProgram() { return 0; }
void VoxSendAudioProcessor::setCurrentProgram(int index) {}
const juce::String VoxSendAudioProcessor::getProgramName(int index) { return {}; }
void VoxSendAudioProcessor::changeProgramName(int index, const juce::String& newName) {}

void VoxSendAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    // DSP variables initialized here if needed
}

void VoxSendAudioProcessor::releaseResources() {}

void VoxSendAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    midiMessages.clear();

    juce::SpinLock::ScopedTryLockType lock(bufferLock);
    if (!lock.isLocked()) {
        return;
    }

    if (isAudioReady.load() && shouldPlayAudio.load() && downloadedBuffer.getNumSamples() > 0)
    {
        int numSamples = buffer.getNumSamples();
        int currentIdx = playheadIndex.load();
        int available = downloadedBuffer.getNumSamples() - currentIdx;
        
        if (available > 0)
        {
            int toCopy = std::min(numSamples, available);
            
            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            {
                int sourceChan = std::min(channel, downloadedBuffer.getNumChannels() - 1);
                buffer.copyFrom(channel, 0, downloadedBuffer, sourceChan, currentIdx, toCopy);
            }
            playheadIndex.fetch_add(toCopy);
        }
        else
        {
            // Reached the end of the buffer
            shouldPlayAudio.store(false);
        }
    }
}

juce::AudioProcessorEditor* VoxSendAudioProcessor::createEditor()
{
    return new VoxSendAudioProcessorEditor(*this);
}

bool VoxSendAudioProcessor::hasEditor() const { return true; }
void VoxSendAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {}
void VoxSendAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {}

void VoxSendAudioProcessor::connectToSupabase()
{
    juce::String url = juce::String(ENV_SUPABASE_URL).replace("https://", "wss://") + 
                       "/realtime/v1/websocket?apikey=" + juce::String(ENV_SUPABASE_ANON_KEY) + "&vsn=1.0.0";
    
    webSocket.setUrl(url.toStdString());
    
    webSocket.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
        handleWebSocketMessage(msg);
    });

    // We will let ixwebsocket handle auto-reconnects
    webSocket.start();
}

void VoxSendAudioProcessor::handleWebSocketMessage(const ix::WebSocketMessagePtr& msg)
{
    if (msg->type == ix::WebSocketMessageType::Open)
    {
        statusMessage = "Connected to Supabase. Joining channel...";
        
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
    }
    else if (msg->type == ix::WebSocketMessageType::Message)
    {
        std::cout << "WS MESSAGE: " << msg->str << std::endl;
        try {
            auto j = json::parse(msg->str);
            if (j.contains("event") && j["event"] == "postgres_changes")
            {
                if (j.contains("payload") && j["payload"].contains("data") && j["payload"]["data"].contains("record"))
                {
                    auto record = j["payload"]["data"]["record"];
                    if (record.contains("storage_path"))
                    {
                        std::string path = record["storage_path"].get<std::string>();
                        statusMessage = "Received Memo! Downloading...";
                        downloadAudioMemo(juce::String(path));
                    }
                }
            }
            else if (j.contains("event") && j["event"] == "phx_reply")
            {
                statusMessage = "Listening for Mobile Audio...";
            }
        }
        catch (const std::exception& e) {
            juce::Logger::writeToLog("JSON Parse Error: " + juce::String(e.what()));
        }
    }
}

void VoxSendAudioProcessor::downloadAudioMemo(const juce::String& storagePath)
{
    double startTime = juce::Time::getMillisecondCounterHiRes();
    
    juce::String dlUrl = juce::String(ENV_SUPABASE_URL) + "/storage/v1/object/public/" + juce::String(ENV_SUPABASE_STORAGE_BUCKET) + "/" + storagePath;
    
    juce::URL url(dlUrl);
    juce::MemoryBlock memBlock;
    
    if (url.readEntireBinaryStream(memBlock))
    {
        std::unique_ptr<juce::InputStream> stream = std::make_unique<juce::MemoryInputStream>(memBlock, false);
        
        juce::WavAudioFormat wavFormat;
        std::unique_ptr<juce::AudioFormatReader> reader(wavFormat.createReaderFor(stream.release(), true));
        
        if (reader != nullptr)
        {
            juce::AudioBuffer<float> tempBuffer((int)reader->numChannels, (int)reader->lengthInSamples);
            reader->read(&tempBuffer, 0, (int)reader->lengthInSamples, 0, true, true);
            
            // --- Offline Pitch Detection & Autotuning ---
            int totalSamples = (int)reader->lengthInSamples;
            std::vector<float> tempPitchProfile;
            
            juce::AudioBuffer<float> autotunedBuffer((int)reader->numChannels, totalSamples);
            autotunedBuffer.clear();
            
            if (totalSamples > 2048) {
                adamski::PitchYIN localPitchDetector(getSampleRate() > 0 ? getSampleRate() : 44100.0, 1024);
                signalsmith::stretch::SignalsmithStretch<float> localStretch;
                localStretch.presetDefault((int)reader->numChannels, getSampleRate() > 0 ? getSampleRate() : 44100.0);
                
                const float* readPtr = tempBuffer.getReadPointer(0);
                float lastValidOfflinePitch = 0.0f;
                
                int chunkSize = 1024;
                for (int i = 0; i < totalSamples; i += chunkSize) {
                    int toCopy = std::min(chunkSize, totalSamples - i);
                    
                    // Pitch Detection
                    float detectedPitch = lastValidOfflinePitch;
                    if (i <= totalSamples - 2048) {
                        float pitch = localPitchDetector.getPitchInHz(readPtr + i);
                        tempPitchProfile.push_back(pitch);
                        if (pitch > 50.0f && pitch < 2000.0f) {
                            detectedPitch = pitch;
                            lastValidOfflinePitch = pitch;
                        }
                    } else if (!tempPitchProfile.empty()) {
                        detectedPitch = lastValidOfflinePitch;
                    }
                    
                    // Pitch Correction Ratio
                    float shiftRatio = 1.0f;
                    if (detectedPitch > 50.0f && detectedPitch < 2000.0f) {
                        float midiFloat = 69.0f + 12.0f * std::log2(detectedPitch / 440.0f);
                        float snappedMidi = std::round(midiFloat);
                        float targetFreq = 440.0f * std::pow(2.0f, (snappedMidi - 69.0f) / 12.0f);
                        shiftRatio = targetFreq / detectedPitch;
                    }
                    
                    // Process Autotune Chunk
                    localStretch.setTransposeFactor(shiftRatio);
                    
                    std::vector<const float*> readPointers;
                    std::vector<float*> writePointers;
                    for (int ch = 0; ch < tempBuffer.getNumChannels(); ++ch) {
                        readPointers.push_back(tempBuffer.getReadPointer(ch, i));
                        writePointers.push_back(autotunedBuffer.getWritePointer(ch, i));
                    }
                    
                    localStretch.process(readPointers.data(), toCopy, writePointers.data(), toCopy);
                }
            } else {
                for (int ch = 0; ch < tempBuffer.getNumChannels(); ++ch) {
                    autotunedBuffer.copyFrom(ch, 0, tempBuffer, ch, 0, totalSamples);
                }
            }
            
            float rms = autotunedBuffer.getRMSLevel(0, 0, autotunedBuffer.getNumSamples());
            
            {
                juce::SpinLock::ScopedLockType lock(bufferLock);
                downloadedBuffer = std::move(autotunedBuffer);
                pitchProfile = std::move(tempPitchProfile);
                playheadIndex.store(0);
                isAudioReady.store(true);
            }
            
            double elapsedMs = juce::Time::getMillisecondCounterHiRes() - startTime;
            statusMessage = "Audio Downloaded in " + juce::String(elapsedMs, 1) + " ms\n" +
                            "Samples: " + juce::String(reader->lengthInSamples) + " | RMS: " + juce::String(rms, 3);
        }
        else
        {
            statusMessage = "Failed to parse WAV file. Size: " + juce::String(memBlock.getSize());
        }
    }
    else
    {
        statusMessage = "Failed to download from Supabase.";
    }
}

void VoxSendAudioProcessor::playAudio()
{
    playheadIndex.store(0);
    shouldPlayAudio.store(true);
}

juce::File VoxSendAudioProcessor::generateAudioFile()
{
    juce::File outputFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("VoxSend_Export.wav");
    if (outputFile.existsAsFile()) outputFile.deleteFile();

    juce::SpinLock::ScopedTryLockType lock(bufferLock);
    if (lock.isLocked() && downloadedBuffer.getNumSamples() > 0)
    {
        juce::WavAudioFormat wavFormat;
        std::unique_ptr<juce::FileOutputStream> outStream(outputFile.createOutputStream());
        if (outStream != nullptr)
        {
            std::unique_ptr<juce::AudioFormatWriter> writer(wavFormat.createWriterFor(outStream.get(), 
                                                            getSampleRate() > 0 ? getSampleRate() : 44100.0,
                                                            (unsigned int)downloadedBuffer.getNumChannels(),
                                                            16, {}, 0));
            if (writer != nullptr)
            {
                outStream.release(); // The writer takes ownership of the stream
                writer->writeFromAudioSampleBuffer(downloadedBuffer, 0, downloadedBuffer.getNumSamples());
            }
        }
    }
    return outputFile;
}

juce::File VoxSendAudioProcessor::generateMidiFile()
{
    juce::MidiMessageSequence midiSequence;
    
    // Set Tempo to 120 BPM
    juce::MidiMessage tempoEvent = juce::MidiMessage::tempoMetaEvent(500000);
    tempoEvent.setTimeStamp(0.0);
    midiSequence.addEvent(tempoEvent, 0.0);
    
    int totalSamples = downloadedBuffer.getNumSamples();
    if (totalSamples == 0 || pitchProfile.empty()) return {};

    float sampleRate = getSampleRate() > 0 ? getSampleRate() : 44100.0;
    int chunkSize = 1024;
    
    float currentMidiNote = 0.0f;
    bool isNoteOn = false;
    float envelopeFollower = 0.0f;
    int samplesSinceLastMidiEvent = 0;
    float lastValidPitchOffline = 0.0f;
    
    // Ticks calculation for 120 BPM (960 ticks per quarter note -> 1920 ticks per second)
    double ticksPerSecond = 1920.0;
    
    for (int i = 0; i < totalSamples; i += chunkSize) {
        int toCopy = std::min(chunkSize, totalSamples - i);
        
        float rms = downloadedBuffer.getRMSLevel(0, i, toCopy);
        envelopeFollower = 0.1f * rms + 0.9f * envelopeFollower;
        float threshold = juce::Decibels::decibelsToGain(-40.0f);
        
        int pitchIndex = i / 1024;
        float detectedPitch = lastValidPitchOffline;
        if (pitchIndex < pitchProfile.size()) {
            float p = pitchProfile[pitchIndex];
            if (p > 50.0f && p < 2000.0f) {
                detectedPitch = p;
                lastValidPitchOffline = p;
            }
        }
        
        if (detectedPitch > 50.0f && detectedPitch < 2000.0f) {
            float midiFloat = 69.0f + 12.0f * std::log2(detectedPitch / 440.0f);
            float snappedMidi = std::round(midiFloat);
            
            samplesSinceLastMidiEvent += toCopy;
            double timestamp = ((double)i / sampleRate) * ticksPerSecond;
            
            if (samplesSinceLastMidiEvent > 2205) {
                if (envelopeFollower > threshold && !isNoteOn) {
                    currentMidiNote = snappedMidi;
                    isNoteOn = true;
                    midiSequence.addEvent(juce::MidiMessage::noteOn(1, (int)currentMidiNote, 1.0f), timestamp);
                    samplesSinceLastMidiEvent = 0;
                }
                else if (envelopeFollower <= (threshold * 0.8f) && isNoteOn) {
                    isNoteOn = false;
                    midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
                    samplesSinceLastMidiEvent = 0;
                }
                else if (isNoteOn && std::abs(snappedMidi - currentMidiNote) >= 0.5f) {
                    midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
                    currentMidiNote = snappedMidi;
                    midiSequence.addEvent(juce::MidiMessage::noteOn(1, (int)currentMidiNote, 1.0f), timestamp);
                    samplesSinceLastMidiEvent = 0;
                }
            }
        } else if (isNoteOn) {
            isNoteOn = false;
            double timestamp = ((double)i / sampleRate) * ticksPerSecond;
            midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
        }
    }
    
    if (isNoteOn) {
        double timestamp = ((double)totalSamples / sampleRate) * ticksPerSecond;
        midiSequence.addEvent(juce::MidiMessage::noteOff(1, (int)currentMidiNote, 1.0f), timestamp);
    }
    
    midiSequence.updateMatchedPairs();
    
    juce::MidiFile midiFile;
    midiFile.setTicksPerQuarterNote(960);
    midiFile.addTrack(midiSequence);
    
    juce::File outputFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("VoxSend_Export.mid");
    if (outputFile.existsAsFile()) outputFile.deleteFile();
    
    juce::FileOutputStream stream(outputFile);
    if (stream.openedOk()) {
        midiFile.writeTo(stream, 1);
    }
    
    return outputFile;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VoxSendAudioProcessor();
}
