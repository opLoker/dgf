#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include "PitchCorrector.h"

class VocalTuneProcessor : public juce::AudioProcessor,
                           private juce::AsyncUpdater
{
public:
    VocalTuneProcessor();
    ~VocalTuneProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Vocal Tune"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static juce::StringArray getPresetNames();
    static juce::StringArray getKeyNames();
    static juce::StringArray getScaleNames();
    void applyPreset (int index);          // вызывать из потока интерфейса

    // Для индикатора в окне плагина
    float getDetectedMidi() const { return detMidi.load(); }
    float getTargetMidi() const   { return tgtMidi.load(); }
    float getCorrection() const   { return corrSemis.load(); }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void setParam (const juce::String& id, float value);
    void handleAsyncUpdate() override;     // обновляет задержку, о которой знает хост

    PitchCorrector engine;

    std::atomic<float> detMidi { -1.f }, tgtMidi { -1.f }, corrSemis { 0.f };
    std::atomic<int> pendingLatency { 0 };
    int lastLowLat = -1;
    float lastOutGain = 1.f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalTuneProcessor)
};
