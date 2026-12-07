#pragma once

#include "PluginProcessor.h"
#include <memory>
#include <vector>

class VocalTuneEditor : public juce::AudioProcessorEditor,
                        private juce::Timer
{
public:
    explicit VocalTuneEditor (VocalTuneProcessor&);
    ~VocalTuneEditor() override = default;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    struct Combo
    {
        juce::Label label;
        juce::ComboBox box;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment;
    };

    Knob* addKnob (const juce::String& paramId, const juce::String& text, const juce::String& suffix);
    Combo* addCombo (const juce::String& paramId, const juce::String& text, const juce::StringArray& items);

    static juce::String noteName (float midi);

    VocalTuneProcessor& proc;

    juce::Label presetLabel;
    juce::ComboBox presetBox;
    juce::ToggleButton lowLatButton;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lowLatAttach;
    juce::Label noteDisplay;

    Knob* amountKnob = nullptr;
    Knob* speedKnob = nullptr;
    Knob* mixKnob = nullptr;
    Knob* outKnob = nullptr;
    Combo* keyCombo = nullptr;
    Combo* scaleCombo = nullptr;
    Combo* rangeCombo = nullptr;

    std::vector<std::unique_ptr<Knob>> knobs;
    std::vector<std::unique_ptr<Combo>> combos;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalTuneEditor)
};
