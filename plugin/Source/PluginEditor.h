#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

class DraggableMidiButton : public juce::TextButton
{
    bool dragStarted = false;
public:
    explicit DraggableMidiButton(const juce::String& name) : juce::TextButton(name) {}
    std::function<void(const juce::MouseEvent&)> onDrag;

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragStarted = false;
        juce::TextButton::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!dragStarted && e.mouseWasDraggedSinceMouseDown() && isEnabled())
        {
            dragStarted = true;
            if (onDrag) onDrag(e);
        }
        juce::TextButton::mouseDrag(e);
    }
};

class VoxSendAudioProcessorEditor : public juce::AudioProcessorEditor,
                                    public juce::DragAndDropContainer,
                                    private juce::Timer
{
public:
    explicit VoxSendAudioProcessorEditor(VoxSendAudioProcessor&);
    ~VoxSendAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;

private:
    void refreshLocalLibraryMenu(bool forceSelectActive = false);
    void updateButtonStates();
    void styleButton(juce::TextButton& btn, juce::Colour bg, juce::Colour textCol);

    VoxSendAudioProcessor& processor;

    juce::Label titleLabel;
    juce::Label statusLabel;
    juce::ComboBox librarySelector;
    juce::Array<juce::File> cachedLibraryFiles;

    // 3 explicit processing modes
    juce::Label processSectionLabel;
    juce::TextButton autotuneButton { "Autotune" };
    juce::TextButton extractMidiButton { "Extract MIDI" };
    juce::TextButton autotuneAndMidiButton { "Autotune & Extract MIDI" };

    // Playback controls
    juce::Label playbackSectionLabel;
    juce::TextButton playOriginalButton { "Play Original" };
    juce::TextButton playAutotunedButton { "Play Autotuned" };

    // DAW Drag-and-Drop controls
    juce::Label exportSectionLabel;
    DraggableMidiButton dragOriginalButton { "Drag Original" };
    DraggableMidiButton dragAutotunedButton { "Drag Autotuned" };
    DraggableMidiButton dragMidiButton { "Drag MIDI" };

    int lastLibraryCount = -1;
    juce::String lastActiveFileName;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoxSendAudioProcessorEditor)
};
