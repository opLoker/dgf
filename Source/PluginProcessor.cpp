#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    struct Preset { const char* name; float amount; float speedMs; };

    // Пресеты меняют только силу и скорость. Тональность, лад и режим задержки остаются твоими.
    const Preset kPresets[] =
    {
        { "Off (bypass)",              0.00f,   20.f },
        { "Natural Pop",               0.65f,   55.f },
        { "Subtle Fix (Rock/Indie)",   0.35f,  120.f },
        { "R&B Smooth",                0.75f,   35.f },
        { "Rap (light)",               0.40f,   70.f },
        { "Ballad",                    0.50f,   90.f },
        { "Trap / Hard Tune",          0.90f,    3.f },
        { "T-Pain Style",              1.00f,   12.f },
        { "Hyperpop",                  1.00f,    0.f },
        { "Phonk / Cloud Rap",         0.85f,   15.f },
        { "Choir / Backing",           0.80f,   80.f },
    };
    constexpr int kNumPresets = (int) (sizeof (kPresets) / sizeof (kPresets[0]));

    struct Scale { const char* name; unsigned mask; };

    // бит i = ступень i полутонов выше тоники
    const Scale kScales[] =
    {
        { "Minor",            0x5ADu },
        { "Major",            0xAB5u },
        { "Chromatic",        0xFFFu },
        { "Harmonic Minor",   0x9ADu },
        { "Minor Pentatonic", 0x4A9u },
        { "Major Pentatonic", 0x295u },
    };
    constexpr int kNumScales = (int) (sizeof (kScales) / sizeof (kScales[0]));
}

juce::StringArray VocalTuneProcessor::getPresetNames()
{
    juce::StringArray a;
    for (auto& p : kPresets) a.add (p.name);
    return a;
}

juce::StringArray VocalTuneProcessor::getKeyNames()
{
    return { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
}

juce::StringArray VocalTuneProcessor::getScaleNames()
{
    juce::StringArray a;
    for (auto& s : kScales) a.add (s.name);
    return a;
}

VocalTuneProcessor::VocalTuneProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
}

juce::AudioProcessorValueTreeState::ParameterLayout VocalTuneProcessor::createLayout()
{
    using P = juce::AudioParameterFloat;
    using R = juce::NormalisableRange<float>;
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;

    p.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "preset", 1 }, "Preset", getPresetNames(), 1));
    p.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "key", 1 },    "Key",    getKeyNames(), 0));
    p.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "scale", 1 },  "Scale",  getScaleNames(), 0));
    p.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "range", 1 },  "Voice range",
                    juce::StringArray { "Low voice", "Normal", "High voice" }, 1));
    p.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "lowLat", 1 }, "Low latency", false));

    p.push_back (std::make_unique<P> (juce::ParameterID { "amount", 1 }, "Autotune amount", R (0.f, 1.f, 0.01f), 0.65f));
    p.push_back (std::make_unique<P> (juce::ParameterID { "speed", 1 },  "Retune speed",    R (0.f, 400.f, 1.f, 0.5f), 55.f));
    p.push_back (std::make_unique<P> (juce::ParameterID { "mix", 1 },    "Dry/Wet",         R (0.f, 1.f, 0.01f), 1.f));
    p.push_back (std::make_unique<P> (juce::ParameterID { "out", 1 },    "Output",          R (-12.f, 12.f, 0.1f), 0.f));

    return { p.begin(), p.end() };
}

bool VocalTuneProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in  = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();
    if (in != out) return false;
    return in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void VocalTuneProcessor::prepareToPlay (double sampleRate, int)
{
    engine.prepare (sampleRate, juce::jmax (1, getTotalNumOutputChannels()));

    const bool low = apvts.getRawParameterValue ("lowLat")->load() > 0.5f;
    setLatencySamples (engine.typicalLatencySamples (low));
    lastLowLat = low ? 1 : 0;
    lastOutGain = juce::Decibels::decibelsToGain (apvts.getRawParameterValue ("out")->load());
}

void VocalTuneProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numCh = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();

    for (int i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i)
        buffer.clear (i, 0, numSamples);

    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };

    const bool low = get ("lowLat") > 0.5f;

    PitchCorrector::Settings s;
    s.amount     = get ("amount");
    s.speedMs    = get ("speed");
    s.key        = juce::jlimit (0, 11, (int) get ("key"));
    s.scaleMask  = kScales[juce::jlimit (0, kNumScales - 1, (int) get ("scale"))].mask;
    s.range      = juce::jlimit (0, 2, (int) get ("range"));
    s.lowLatency = low;
    s.mix        = get ("mix");
    engine.setSettings (s);

    // Если переключили режим задержки, сообщаем хосту новое значение (из потока интерфейса)
    if ((int) low != lastLowLat)
    {
        lastLowLat = (int) low;
        pendingLatency = engine.typicalLatencySamples (low);
        triggerAsyncUpdate();
    }

    engine.process (buffer.getArrayOfWritePointers(), numCh, numSamples);

    const float g = juce::Decibels::decibelsToGain (get ("out"));
    buffer.applyGainRamp (0, numSamples, lastOutGain, g);
    lastOutGain = g;

    detMidi = engine.getDetectedMidi();
    tgtMidi = engine.getTargetMidi();
    corrSemis = engine.getCorrectionSemitones();
}

void VocalTuneProcessor::handleAsyncUpdate()
{
    setLatencySamples (pendingLatency.load());
}

// ----------------------------------------------------------------------------
void VocalTuneProcessor::setParam (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
        p->setValueNotifyingHost (p->convertTo0to1 (value));
}

void VocalTuneProcessor::applyPreset (int index)
{
    index = juce::jlimit (0, kNumPresets - 1, index);
    const auto& p = kPresets[index];

    setParam ("preset", (float) index);
    setParam ("amount", p.amount);
    setParam ("speed",  p.speedMs);
    setParam ("mix",    1.0f);
}

juce::AudioProcessorEditor* VocalTuneProcessor::createEditor()
{
    return new VocalTuneEditor (*this);
}

void VocalTuneProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void VocalTuneProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VocalTuneProcessor();
}
