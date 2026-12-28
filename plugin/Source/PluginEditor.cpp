#include "PluginProcessor.h"
#include "PluginEditor.h"

VoxSendAudioProcessorEditor::VoxSendAudioProcessorEditor(VoxSendAudioProcessor& p)
    : AudioProcessorEditor(&p), processor(p)
{
    setSize(440, 470);

    const auto teal = juce::Colour(0xff14b8a6);
    const auto surface = juce::Colour(0xff1e1e24);
    const auto textPrimary = juce::Colour(0xffe4e4e7);
    const auto textMuted = juce::Colour(0xffa1a1aa);
    const auto darkBg = juce::Colour(0xff121212);

    titleLabel.setText("VOXSEND", juce::dontSendNotification);
    titleLabel.setColour(juce::Label::textColourId, textPrimary);
    titleLabel.setFont(juce::FontOptions(16.0f).withStyle("Bold"));
    addAndMakeVisible(titleLabel);

    statusLabel.setJustificationType(juce::Justification::centredLeft);
    statusLabel.setColour(juce::Label::textColourId, textMuted);
    statusLabel.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(statusLabel);

    librarySelector.setTextWhenNothingSelected("No local recordings yet");
    librarySelector.setColour(juce::ComboBox::backgroundColourId, surface);
    librarySelector.setColour(juce::ComboBox::textColourId, textPrimary);
    librarySelector.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff27272a));
    librarySelector.onChange = [this]() {
        const int idx = librarySelector.getSelectedItemIndex();
        if (idx >= 0 && idx < cachedLibraryFiles.size())
            processor.loadOriginalFromFile(cachedLibraryFiles[idx]);
    };
    addAndMakeVisible(librarySelector);

    auto setupSectionLabel = [&](juce::Label& label, const juce::String& text) {
        label.setText(text, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, textMuted);
        label.setFont(juce::FontOptions(11.0f).withStyle("Bold"));
        addAndMakeVisible(label);
    };

    setupSectionLabel(processSectionLabel, "PROCESSING (ON-DEMAND)");
    styleButton(autotuneButton, surface, textPrimary);
    styleButton(extractMidiButton, surface, textPrimary);
    styleButton(autotuneAndMidiButton, teal, darkBg);

    autotuneButton.onClick = [this]() { processor.processAutotuneOnly(); };
    extractMidiButton.onClick = [this]() { processor.processExtractMidiOnly(); };
    autotuneAndMidiButton.onClick = [this]() { processor.processAutotuneAndExtractMidi(); };

    addAndMakeVisible(autotuneButton);
    addAndMakeVisible(extractMidiButton);
    addAndMakeVisible(autotuneAndMidiButton);

    setupSectionLabel(playbackSectionLabel, "PREVIEW");
    styleButton(playOriginalButton, surface, textPrimary);
    styleButton(playAutotunedButton, surface, textPrimary);

    playOriginalButton.onClick = [this]() { processor.playOriginalAudio(); };
    playAutotunedButton.onClick = [this]() { processor.playAutotunedAudio(); };

    addAndMakeVisible(playOriginalButton);
    addAndMakeVisible(playAutotunedButton);

    setupSectionLabel(exportSectionLabel, "DRAG TO DAW");
    styleButton(dragOriginalButton, surface, textPrimary);
    styleButton(dragAutotunedButton, surface, teal);
    styleButton(dragMidiButton, surface, teal);

    dragOriginalButton.onDrag = [this](const juce::MouseEvent&) {
        juce::File audioFile = processor.getOriginalAudioFile();
        if (audioFile.existsAsFile())
        {
            juce::StringArray files;
            files.add(audioFile.getFullPathName());
            this->performExternalDragDropOfFiles(files, false, &dragOriginalButton);
        }
    };

    dragAutotunedButton.onDrag = [this](const juce::MouseEvent&) {
        juce::File audioFile = processor.getAutotunedAudioFile();
        if (audioFile.existsAsFile())
        {
            juce::StringArray files;
            files.add(audioFile.getFullPathName());
            this->performExternalDragDropOfFiles(files, false, &dragAutotunedButton);
        }
    };

    dragMidiButton.onDrag = [this](const juce::MouseEvent&) {
        juce::File midiFile = processor.getMidiFile();
        if (midiFile.existsAsFile())
        {
            juce::StringArray files;
            files.add(midiFile.getFullPathName());
            this->performExternalDragDropOfFiles(files, false, &dragMidiButton);
        }
    };

    addAndMakeVisible(dragOriginalButton);
    addAndMakeVisible(dragAutotunedButton);
    addAndMakeVisible(dragMidiButton);

    refreshLocalLibraryMenu(true);
    updateButtonStates();
    startTimerHz(10);
}

VoxSendAudioProcessorEditor::~VoxSendAudioProcessorEditor()
{
    stopTimer();
}

void VoxSendAudioProcessorEditor::styleButton(juce::TextButton& btn, juce::Colour bg, juce::Colour textCol)
{
    btn.setColour(juce::TextButton::buttonColourId, bg);
    btn.setColour(juce::TextButton::textColourOffId, textCol);
    btn.setColour(juce::TextButton::textColourOnId, textCol);
}

void VoxSendAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff121212));

    // Subtle hairline dividers matching the Studio Dark Mode aesthetic
    g.setColour(juce::Colour(0xff27272a));
    g.drawHorizontalLine(50, 20.0f, (float)getWidth() - 20.0f);
    g.drawHorizontalLine(152, 20.0f, (float)getWidth() - 20.0f);
    g.drawHorizontalLine(298, 20.0f, (float)getWidth() - 20.0f);
    g.drawHorizontalLine(378, 20.0f, (float)getWidth() - 20.0f);

    g.setColour(juce::Colour(0xff14b8a6).withAlpha(0.55f));
    g.drawRect(getLocalBounds(), 1);
}

void VoxSendAudioProcessorEditor::resized()
{
    auto bounds = getLocalBounds().reduced(20, 14);

    titleLabel.setBounds(bounds.removeFromTop(28));
    bounds.removeFromTop(14);

    statusLabel.setBounds(bounds.removeFromTop(42));
    bounds.removeFromTop(6);
    librarySelector.setBounds(bounds.removeFromTop(32));
    bounds.removeFromTop(24);

    processSectionLabel.setBounds(bounds.removeFromTop(18));
    bounds.removeFromTop(6);
    auto processRow = bounds.removeFromTop(36);
    const int halfGap = 6;
    const int halfWidth = (processRow.getWidth() - halfGap) / 2;
    autotuneButton.setBounds(processRow.removeFromLeft(halfWidth));
    processRow.removeFromLeft(halfGap);
    extractMidiButton.setBounds(processRow);

    bounds.removeFromTop(8);
    autotuneAndMidiButton.setBounds(bounds.removeFromTop(38));
    bounds.removeFromTop(24);

    playbackSectionLabel.setBounds(bounds.removeFromTop(18));
    bounds.removeFromTop(6);
    auto playRow = bounds.removeFromTop(34);
    const int playHalf = (playRow.getWidth() - halfGap) / 2;
    playOriginalButton.setBounds(playRow.removeFromLeft(playHalf));
    playRow.removeFromLeft(halfGap);
    playAutotunedButton.setBounds(playRow);
    bounds.removeFromTop(22);

    exportSectionLabel.setBounds(bounds.removeFromTop(18));
    bounds.removeFromTop(6);
    auto exportRow = bounds.removeFromTop(36);
    const int gap = 6;
    const int colW = (exportRow.getWidth() - gap * 2) / 3;
    dragOriginalButton.setBounds(exportRow.removeFromLeft(colW));
    exportRow.removeFromLeft(gap);
    dragAutotunedButton.setBounds(exportRow.removeFromLeft(colW));
    exportRow.removeFromLeft(gap);
    dragMidiButton.setBounds(exportRow);
}

void VoxSendAudioProcessorEditor::refreshLocalLibraryMenu(bool forceSelectActive)
{
    auto files = processor.getLocalOriginalFiles();
    const auto activeName = processor.getActiveFileName();

    if (!forceSelectActive && files.size() == lastLibraryCount && activeName == lastActiveFileName)
        return;

    lastLibraryCount = files.size();
    lastActiveFileName = activeName;
    cachedLibraryFiles = files;

    librarySelector.clear(juce::dontSendNotification);
    int selectedId = 0;
    for (int i = 0; i < files.size(); ++i)
    {
        librarySelector.addItem(files[i].getFileName(), i + 1);
        if (files[i].getFileName() == activeName)
            selectedId = i + 1;
    }

    if (selectedId > 0)
        librarySelector.setSelectedId(selectedId, juce::dontSendNotification);
}

void VoxSendAudioProcessorEditor::updateButtonStates()
{
    const bool hasOrig = processor.hasOriginalReady();
    const bool hasTuned = processor.hasAutotunedReady();
    const bool hasMidi = processor.hasMidiReady();
    const bool busy = processor.isBusyProcessing();

    autotuneButton.setEnabled(hasOrig && !busy);
    extractMidiButton.setEnabled(hasOrig && !busy);
    autotuneAndMidiButton.setEnabled(hasOrig && !busy);
    librarySelector.setEnabled(!busy);

    playOriginalButton.setEnabled(hasOrig);
    playAutotunedButton.setEnabled(hasTuned);

    dragOriginalButton.setEnabled(hasOrig);
    dragAutotunedButton.setEnabled(hasTuned);
    dragMidiButton.setEnabled(hasMidi);
}

void VoxSendAudioProcessorEditor::timerCallback()
{
    juce::String currentStatus = processor.getStatusMessage();
    if (statusLabel.getText() != currentStatus)
        statusLabel.setText(currentStatus, juce::dontSendNotification);

    refreshLocalLibraryMenu(false);
    updateButtonStates();
}
