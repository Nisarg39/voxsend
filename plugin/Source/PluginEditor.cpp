#include "PluginProcessor.h"
#include "PluginEditor.h"

VoxSendAudioProcessorEditor::VoxSendAudioProcessorEditor(VoxSendAudioProcessor& p)
    : AudioProcessorEditor(&p), processor(p), exportAudioButton("Drag Autotuned Audio to DAW"), exportMidiButton("Drag MIDI to DAW")
{
    setSize(400, 310);

    statusLabel.setJustificationType(juce::Justification::centred);
    statusLabel.setColour(juce::Label::textColourId, juce::Colours::white);
    statusLabel.setFont(juce::FontOptions(18.0f).withStyle("Bold"));
    addAndMakeVisible(statusLabel);
    
    playButton.setButtonText("Play Autotuned Audio");
    playButton.onClick = [this]() { processor.playAudio(); };
    addAndMakeVisible(playButton);
    
    addAndMakeVisible(exportAudioButton);
    exportAudioButton.onDrag = [this](const juce::MouseEvent&) {
        juce::File audioFile = processor.generateAudioFile();
        if (audioFile.existsAsFile()) {
            juce::StringArray files;
            files.add(audioFile.getFullPathName());
            this->performExternalDragDropOfFiles(files, false, &exportAudioButton);
        }
    };
    
    addAndMakeVisible(exportMidiButton);
    exportMidiButton.onDrag = [this](const juce::MouseEvent&) {
        juce::File midiFile = processor.generateMidiFile();
        if (midiFile.existsAsFile()) {
            juce::StringArray files;
            files.add(midiFile.getFullPathName());
            this->performExternalDragDropOfFiles(files, false, &exportMidiButton);
        }
    };

    startTimerHz(10); // Check status 10 times a second
}

VoxSendAudioProcessorEditor::~VoxSendAudioProcessorEditor()
{
    stopTimer();
}

void VoxSendAudioProcessorEditor::paint(juce::Graphics& g)
{
    // Minimalist Dark UI
    g.fillAll(juce::Colour(0xff121212)); 
    
    g.setColour(juce::Colours::teal);
    g.drawRect(getLocalBounds(), 2);
}

void VoxSendAudioProcessorEditor::resized()
{
    auto bounds = getLocalBounds().reduced(20);
    
    statusLabel.setBounds(bounds.removeFromTop(60));
    bounds.removeFromTop(10); // spacing
    
    int buttonHeight = 40;
    playButton.setBounds(bounds.removeFromTop(buttonHeight));
    
    bounds.removeFromTop(20); // spacing
    
    exportAudioButton.setBounds(bounds.removeFromTop(buttonHeight));
    
    bounds.removeFromTop(20); // spacing
    
    exportMidiButton.setBounds(bounds.removeFromTop(buttonHeight));
}

void VoxSendAudioProcessorEditor::timerCallback()
{
    juce::String currentStatus = processor.getStatusMessage();
    if (statusLabel.getText() != currentStatus)
    {
        statusLabel.setText(currentStatus, juce::dontSendNotification);
    }
}
