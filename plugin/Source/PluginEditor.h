#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

class DraggableMidiButton : public juce::TextButton {
    bool dragStarted = false;
public:
    DraggableMidiButton(const juce::String& name) : juce::TextButton(name) {}
    std::function<void(const juce::MouseEvent&)> onDrag;
    
    void mouseDown(const juce::MouseEvent& e) override {
        dragStarted = false;
        juce::TextButton::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (!dragStarted && e.mouseWasDraggedSinceMouseDown()) {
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
    VoxSendAudioProcessor& processor;
    juce::Label statusLabel;
    
    juce::TextButton playButton;
    DraggableMidiButton exportAudioButton;
    DraggableMidiButton exportMidiButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoxSendAudioProcessorEditor)
};
