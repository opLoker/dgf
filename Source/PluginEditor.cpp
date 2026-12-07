#include "PluginEditor.h"

VocalTuneEditor::VocalTuneEditor (VocalTuneProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    // --- Пресеты (применяются только когда ты сам выбрал пункт в списке) ---
    presetLabel.setText ("Preset", juce::dontSendNotification);
    presetLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (presetLabel);

    presetBox.addItemList (VocalTuneProcessor::getPresetNames(), 1);
    presetBox.setSelectedItemIndex ((int) proc.apvts.getRawParameterValue ("preset")->load(), juce::dontSendNotification);
    presetBox.onChange = [this] { proc.applyPreset (presetBox.getSelectedItemIndex()); };
    addAndMakeVisible (presetBox);

    // --- Низкая задержка ---
    lowLatButton.setButtonText ("LOW LATENCY (recording)");
    lowLatAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "lowLat", lowLatButton);
    addAndMakeVisible (lowLatButton);

    // --- Тональность, лад, диапазон голоса ---
    keyCombo   = addCombo ("key",   "Key",         VocalTuneProcessor::getKeyNames());
    scaleCombo = addCombo ("scale", "Scale",       VocalTuneProcessor::getScaleNames());
    rangeCombo = addCombo ("range", "Voice range", juce::StringArray { "Low voice", "Normal", "High voice" });

    // --- Ручки ---
    amountKnob = addKnob ("amount", "AUTOTUNE AMOUNT", "");
    amountKnob->slider.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
    amountKnob->slider.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue() / 100.0; };
    amountKnob->slider.updateText();

    speedKnob = addKnob ("speed", "Retune speed", " ms");
    mixKnob   = addKnob ("mix",   "Dry/Wet", "");
    outKnob   = addKnob ("out",   "Output", " dB");

    // --- Индикатор ноты ---
    noteDisplay.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (noteDisplay);

    setSize (640, 460);
    startTimerHz (15);
}

VocalTuneEditor::Knob* VocalTuneEditor::addKnob (const juce::String& paramId, const juce::String& text, const juce::String& suffix)
{
    auto k = std::make_unique<Knob>();
    k->slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    k->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 90, 20);
    k->slider.setTextValueSuffix (suffix);
    k->label.setText (text, juce::dontSendNotification);
    k->label.setJustificationType (juce::Justification::centred);
    k->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, paramId, k->slider);

    addAndMakeVisible (k->slider);
    addAndMakeVisible (k->label);

    auto* raw = k.get();
    knobs.push_back (std::move (k));
    return raw;
}

VocalTuneEditor::Combo* VocalTuneEditor::addCombo (const juce::String& paramId, const juce::String& text, const juce::StringArray& items)
{
    auto c = std::make_unique<Combo>();
    c->label.setText (text, juce::dontSendNotification);
    c->label.setJustificationType (juce::Justification::centredLeft);
    c->box.addItemList (items, 1);
    c->attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, paramId, c->box);

    addAndMakeVisible (c->label);
    addAndMakeVisible (c->box);

    auto* raw = c.get();
    combos.push_back (std::move (c));
    return raw;
}

juce::String VocalTuneEditor::noteName (float midi)
{
    if (midi < 0.f) return "--";
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int n = juce::roundToInt (midi);
    return juce::String (names[((n % 12) + 12) % 12]) + juce::String (n / 12 - 1);
}

void VocalTuneEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff1b1b22));

    g.setColour (juce::Colours::white.withAlpha (0.12f));
    g.drawHorizontalLine (118, 15.f, (float) getWidth() - 15.f);
    g.drawHorizontalLine (168, 15.f, (float) getWidth() - 15.f);
}

void VocalTuneEditor::resized()
{
    auto area = getLocalBounds().reduced (15);

    // строка 1: пресет + низкая задержка
    auto row1 = area.removeFromTop (34);
    presetLabel.setBounds (row1.removeFromLeft (60));
    presetBox.setBounds (row1.removeFromLeft (250).reduced (6, 3));
    row1.removeFromLeft (20);
    lowLatButton.setBounds (row1.removeFromLeft (260));

    area.removeFromTop (14);

    // строка 2: тональность / лад / диапазон
    auto row2 = area.removeFromTop (60);
    const int cw = row2.getWidth() / 3;
    Combo* cs[3] = { keyCombo, scaleCombo, rangeCombo };
    for (int i = 0; i < 3; ++i)
    {
        auto cell = row2.removeFromLeft (cw).reduced (6, 0);
        cs[i]->label.setBounds (cell.removeFromTop (22));
        cs[i]->box.setBounds (cell.removeFromTop (30));
    }

    area.removeFromTop (6);

    // строка 3: индикатор ноты
    noteDisplay.setBounds (area.removeFromTop (40));

    area.removeFromTop (10);

    // нижняя часть: большая ручка Amount слева, остальные справа
    auto bigArea = area.removeFromLeft (260);
    amountKnob->label.setBounds (bigArea.removeFromTop (22));
    amountKnob->slider.setBounds (bigArea);

    const int kw = area.getWidth() / 3;
    Knob* ks[3] = { speedKnob, mixKnob, outKnob };
    for (int i = 0; i < 3; ++i)
    {
        auto cell = area.removeFromLeft (kw).reduced (4, 30);
        ks[i]->label.setBounds (cell.removeFromTop (20));
        ks[i]->slider.setBounds (cell);
    }
}

void VocalTuneEditor::timerCallback()
{
    // Если параметр "preset" поменял хост, просто обновляем надпись в списке
    const int idx = (int) proc.apvts.getRawParameterValue ("preset")->load();
    if (presetBox.getSelectedItemIndex() != idx)
        presetBox.setSelectedItemIndex (idx, juce::dontSendNotification);

    const float det = proc.getDetectedMidi();
    const float tgt = proc.getTargetMidi();
    const float cor = proc.getCorrection();

    if (det < 0.f)
    {
        noteDisplay.setText ("Listening...", juce::dontSendNotification);
    }
    else
    {
        const int cents = juce::roundToInt (cor * 100.f);
        noteDisplay.setText ("Heard: " + noteName (det) + "     Tuned to: " + noteName (tgt)
                                 + "     (" + (cents >= 0 ? "+" : "") + juce::String (cents) + " cents)",
                             juce::dontSendNotification);
    }
}
