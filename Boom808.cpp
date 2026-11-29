// Boom808 v1 — barebones 808 drum machine instrument.
// 8 channels, 16-step sequencer, all sounds synthesized (no samples).
// Channels: Kick, Snare, Clap, Closed Hat, Open Hat, Tom, Rim, Crash.
// MIDI notes C1..G1 (36..43) trigger the 8 sounds.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <cmath>

static constexpr int kNumChannels = 8;
static constexpr int kNumSteps = 16;
static const char* kChannelNames[kNumChannels] =
    { "Kick", "Snare", "Clap", "Hat C", "Hat O", "Tom", "Rim", "Crash" };

static inline float onePoleLP (float x, float& state, float coef)
{
    state += coef * (x - state);
    return state;
}

static inline float onePoleHP (float x, float& state, float& prev, float coef)
{
    float y = coef * (state + x - prev);
    prev = x;
    state = y;
    return y;
}

struct DrumVoice
{
    bool active = false;
    double t = 0.0;      // seconds since trigger
    double phase = 0.0;  // oscillator phase
    float velocity = 1.0f;
    uint32_t rng = 0x9E3779B9u;
    float lpState = 0.0f, hpState = 0.0f, hpPrev = 0.0f;

    float noise()
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float) ((rng >> 9) & 0x7FFFFF) / 4194304.0f - 1.0f;
    }
};

class Boom808Editor;

class Boom808Processor : public juce::AudioProcessor
{
public:
    Boom808Processor()
        : AudioProcessor (BusesProperties()
                              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          apvts (*this, nullptr, "STATE", createLayout())
    {
        bpmParam = apvts.getRawParameterValue ("bpm");
        masterParam = apvts.getRawParameterValue ("master");
        playingParam = apvts.getRawParameterValue ("playing");

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            volParam[ch] = apvts.getRawParameterValue ("vol" + juce::String (ch));
            muteParam[ch] = apvts.getRawParameterValue ("mute" + juce::String (ch));
        }

        // Starter groove so it makes sound on first play.
        setStep (0, 0, true);  setStep (0, 10, true);   // kick
        setStep (1, 4, true);  setStep (1, 12, true);   // snare
        for (int s = 0; s < 16; s += 2) setStep (3, s, true); // closed hats
        setStep (4, 14, true);                           // open hat
        setStep (7, 0, true);                            // crash
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sampleRateHz = sampleRate;

        auto lp = [] (double fc, double sr)
            { return (float) (1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * fc / sr)); };
        auto hp = [] (double fc, double sr)
            { return (float) std::exp (-2.0 * juce::MathConstants<double>::pi * fc / sr); };

        hpSnare = hp (1200.0, sampleRate);  lpSnare = lp (4500.0, sampleRate);
        hpClap  = hp (700.0, sampleRate);   lpClap  = lp (3200.0, sampleRate);
        hpHat   = hp (7800.0, sampleRate);
        hpRim   = hp (2500.0, sampleRate);
        hpCrash = hp (5200.0, sampleRate);

        samplesToNextStep = 0.0;
        currentStep = 0;
        wasPlaying = false;
    }

    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        auto out = layouts.getMainOutputChannelSet();
        return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    const juce::String getName() const override { return "Boom808 v1"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 1.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int size) override;

    void setStep (int ch, int step, bool on)
    {
        if (ch >= 0 && ch < kNumChannels && step >= 0 && step < kNumSteps)
            pattern[ch][step] = on;
    }

    void clearPattern()
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int s = 0; s < kNumSteps; ++s)
                pattern[ch][s] = false;
    }

    bool pattern[kNumChannels][kNumSteps] = {};
    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "playing", 1 }, "Playing", false));
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "bpm", 1 }, "BPM",
            juce::NormalisableRange<float> (60.0f, 200.0f, 1.0f), 140.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "master", 1 }, "Master",
            juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.8f));

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "vol" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " Vol",
                juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.8f));
            layout.add (std::make_unique<juce::AudioParameterBool> (
                juce::ParameterID { "mute" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " Mute", false));
        }

        return layout;
    }

    void triggerVoice (int ch, float velocity)
    {
        if (ch == 3) voices[4].active = false; // closed hat chokes open hat
        auto& v = voices[ch];
        v.active = true;
        v.t = 0.0;
        v.phase = 0.0;
        v.velocity = velocity;
        v.lpState = 0.0f;
        v.hpState = 0.0f;
        v.hpPrev = 0.0f;
    }

    float renderVoice (int ch, DrumVoice& v);

    std::atomic<float>* bpmParam = nullptr;
    std::atomic<float>* masterParam = nullptr;
    std::atomic<float>* playingParam = nullptr;
    std::atomic<float>* volParam[kNumChannels] = {};
    std::atomic<float>* muteParam[kNumChannels] = {};

    DrumVoice voices[kNumChannels];
    double sampleRateHz = 44100.0;
    double samplesToNextStep = 0.0;
    int currentStep = 0;
    bool wasPlaying = false;

    float hpSnare = 0.0f, lpSnare = 0.0f;
    float hpClap = 0.0f, lpClap = 0.0f;
    float hpHat = 0.0f, hpRim = 0.0f, hpCrash = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Boom808Processor)
};

// ---- Sound synthesis: one sample of one voice. ----
float Boom808Processor::renderVoice (int ch, DrumVoice& v)
{
    const double dt = 1.0 / sampleRateHz;
    const double twoPi = juce::MathConstants<double>::twoPi;
    v.t += dt;
    const float t = (float) v.t;
    float out = 0.0f;

    switch (ch)
    {
        case 0: // Kick: sine, pitch drops 150 -> 45 Hz, fast click at the start.
        {
            double freq = 45.0 + 105.0 * std::exp (-v.t / 0.03);
            v.phase += twoPi * freq * dt;
            out = std::sin ((float) v.phase) * std::exp (-t / 0.12f);
            if (t < 0.008f)
                out += v.noise() * 0.4f * std::exp (-t / 0.002f);
            if (t > 0.6f) v.active = false;
            break;
        }
        case 1: // Snare: bandpassed noise + 180 Hz body.
        {
            float bp = onePoleLP (onePoleHP (v.noise(), v.hpState, v.hpPrev, hpSnare),
                                  v.lpState, lpSnare);
            v.phase += twoPi * 180.0 * dt;
            float body = std::sin ((float) v.phase) * std::exp (-t / 0.09f);
            out = bp * std::exp (-t / 0.055f) * 0.9f + body * 0.6f;
            if (t > 0.35f) v.active = false;
            break;
        }
        case 2: // Clap: 3 noise bursts, then a tail.
        {
            float bp = onePoleLP (onePoleHP (v.noise(), v.hpState, v.hpPrev, hpClap),
                                  v.lpState, lpClap);
            float env = 0.0f;
            const float bursts[3] = { 0.0f, 0.011f, 0.022f };
            for (float b : bursts)
                if (t >= b && t < b + 0.009f)
                    env = std::max (env, std::exp (-(t - b) / 0.003f));
            if (t >= 0.031f)
                env = std::max (env, 0.7f * std::exp (-(t - 0.031f) / 0.06f));
            out = bp * env;
            if (t > 0.4f) v.active = false;
            break;
        }
        case 3: // Closed hat: highpassed noise, very short.
        {
            float hp = onePoleHP (v.noise(), v.hpState, v.hpPrev, hpHat);
            out = hp * std::exp (-t / 0.012f) * 0.8f;
            if (t > 0.12f) v.active = false;
            break;
        }
        case 4: // Open hat: same, longer decay.
        {
            float hp = onePoleHP (v.noise(), v.hpState, v.hpPrev, hpHat);
            out = hp * std::exp (-t / 0.09f) * 0.8f;
            if (t > 0.6f) v.active = false;
            break;
        }
        case 5: // Tom: sine, pitch drops 210 -> 100 Hz.
        {
            double freq = 100.0 + 110.0 * std::exp (-v.t / 0.06);
            v.phase += twoPi * freq * dt;
            out = std::sin ((float) v.phase) * std::exp (-t / 0.09f);
            if (t > 0.5f) v.active = false;
            break;
        }
        case 6: // Rim: short click, 820 Hz tone + highpassed noise.
        {
            float hp = onePoleHP (v.noise(), v.hpState, v.hpPrev, hpRim);
            v.phase += twoPi * 820.0 * dt;
            float body = std::sin ((float) v.phase);
            out = (hp * 0.7f + body * 0.5f) * std::exp (-t / 0.008f);
            if (t > 0.08f) v.active = false;
            break;
        }
        case 7: // Crash: highpassed noise, long decay.
        {
            float hp = onePoleHP (v.noise(), v.hpState, v.hpPrev, hpCrash);
            out = hp * std::exp (-t / 0.25f) * 0.7f;
            if (t > 1.2f) v.active = false;
            break;
        }
        default:
            break;
    }

    return out * v.velocity;
}

// ---- Audio + sequencer. ----
void Boom808Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    for (const auto meta : midi)
    {
        auto msg = meta.getMessage();
        if (msg.isNoteOn())
        {
            int note = msg.getNoteNumber();
            if (note >= 36 && note <= 43)
                triggerVoice (note - 36, msg.getFloatVelocity());
        }
    }

    double bpm = bpmParam->load();
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto b = pos->getBpm())
                bpm = *b;

    const double samplesPerStep = (60.0 / bpm / 4.0) * sampleRateHz;
    const float master = masterParam->load();
    const bool playing = playingParam->load() > 0.5f;

    if (playing && ! wasPlaying)
    {
        currentStep = 0;
        samplesToNextStep = samplesPerStep;
        for (int ch = 0; ch < kNumChannels; ++ch)
            if (pattern[ch][0] && ! muteParam[ch]->load())
                triggerVoice (ch, 1.0f);
    }
    wasPlaying = playing;

    auto* outL = buffer.getWritePointer (0);
    auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int s = 0; s < buffer.getNumSamples(); ++s)
    {
        if (playing)
        {
            if (--samplesToNextStep <= 0.0)
            {
                samplesToNextStep += samplesPerStep;
                currentStep = (currentStep + 1) % kNumSteps;
                for (int ch = 0; ch < kNumChannels; ++ch)
                    if (pattern[ch][currentStep] && ! muteParam[ch]->load())
                        triggerVoice (ch, 1.0f);
            }
        }

        float out = 0.0f;
        for (int ch = 0; ch < kNumChannels; ++ch)
            if (voices[ch].active)
                out += renderVoice (ch, voices[ch]) * volParam[ch]->load();

        out = std::tanh (out * master * 0.9f);
        outL[s] = out;
        if (outR != nullptr)
            outR[s] = out;
    }
}

void Boom808Processor::getStateInformation (juce::MemoryBlock& destData)
{
    auto xml = apvts.copyState().createXml();
    auto* pat = new juce::XmlElement ("PATTERN");
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        juce::String row;
        for (int s = 0; s < kNumSteps; ++s)
            row += pattern[ch][s] ? "1" : "0";
        pat->setAttribute ("ch" + juce::String (ch), row);
    }
    xml->addChildElement (pat);
    copyXmlToBinary (*xml, destData);
}

// ---- Barebones editor: 8 x 16 step grid, mute + volume per row. ----
class Boom808Editor : public juce::AudioProcessorEditor
{
public:
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    Boom808Editor (Boom808Processor& p)
        : AudioProcessorEditor (p), processor (p)
    {
        setSize (980, 440);

        title.setText ("BOOM808  —  barebones 808 drum machine", juce::dontSendNotification);
        title.setFont (juce::Font (22.0f, juce::Font::bold));
        addAndMakeVisible (title);

        playButton.setButtonText ("PLAY");
        playButton.setClickingTogglesState (true);
        addAndMakeVisible (playButton);
        playAttachment = std::make_unique<ButtonAttachment> (processor.apvts, "playing", playButton);

        bpmLabel.setText ("BPM", juce::dontSendNotification);
        addAndMakeVisible (bpmLabel);
        bpmSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        bpmSlider.setRange (60.0, 200.0, 1.0);
        bpmSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 50, 20);
        addAndMakeVisible (bpmSlider);
        bpmAttachment = std::make_unique<SliderAttachment> (processor.apvts, "bpm", bpmSlider);

        masterLabel.setText ("MASTER", juce::dontSendNotification);
        addAndMakeVisible (masterLabel);
        masterSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        masterSlider.setRange (0.0, 1.0, 0.01);
        masterSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 50, 20);
        addAndMakeVisible (masterSlider);
        masterAttachment = std::make_unique<SliderAttachment> (processor.apvts, "master", masterSlider);

        clearButton.setButtonText ("CLEAR");
        clearButton.onClick = [this] { processor.clearPattern(); refreshSteps(); };
        addAndMakeVisible (clearButton);

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            labels[ch].setText (kChannelNames[ch], juce::dontSendNotification);
            addAndMakeVisible (labels[ch]);

            for (int s = 0; s < kNumSteps; ++s)
            {
                auto b = std::make_unique<juce::TextButton>();
                b->setClickingTogglesState (true);
                b->setToggleState (processor.pattern[ch][s], juce::dontSendNotification);
                b->onClick = [this, ch, s]
                {
                    processor.setStep (ch, s, stepButtons[ch][s]->getToggleState());
                    updateStepColour (ch, s);
                };
                addAndMakeVisible (b.get());
                stepButtons[ch][s] = std::move (b);
            }

            muteButtons[ch].setButtonText ("M");
            muteButtons[ch].setClickingTogglesState (true);
            addAndMakeVisible (muteButtons[ch]);
            muteAttachments[ch] = std::make_unique<ButtonAttachment> (
                processor.apvts, "mute" + juce::String (ch), muteButtons[ch]);

            volSliders[ch].setSliderStyle (juce::Slider::LinearHorizontal);
            volSliders[ch].setRange (0.0, 1.0, 0.01);
            volSliders[ch].setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            addAndMakeVisible (volSliders[ch]);
            volAttachments[ch] = std::make_unique<SliderAttachment> (
                processor.apvts, "vol" + juce::String (ch), volSliders[ch]);
        }

        refreshSteps();
    }

    void resized() override
    {
        title.setBounds (10, 8, 500, 28);
        playButton.setBounds (10, 44, 90, 30);
        bpmLabel.setBounds (110, 44, 40, 30);
        bpmSlider.setBounds (150, 44, 170, 30);
        masterLabel.setBounds (330, 44, 60, 30);
        masterSlider.setBounds (390, 44, 170, 30);
        clearButton.setBounds (880, 44, 90, 30);

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            int y = 90 + ch * 42;
            labels[ch].setBounds (10, y, 60, 40);
            for (int s = 0; s < kNumSteps; ++s)
                stepButtons[ch][s]->setBounds (75 + s * 47, y, 44, 40);
            muteButtons[ch].setBounds (835, y, 30, 40);
            volSliders[ch].setBounds (870, y, 100, 40);
        }
    }

    void refreshSteps()
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int s = 0; s < kNumSteps; ++s)
            {
                stepButtons[ch][s]->setToggleState (processor.pattern[ch][s],
                                                    juce::dontSendNotification);
                updateStepColour (ch, s);
            }
    }

    void updateStepColour (int ch, int s)
    {
        auto* b = stepButtons[ch][s].get();
        bool downbeat = (s % 4 == 0);
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xFFFF7A1A));
        b->setColour (juce::TextButton::buttonColourId,
                      downbeat ? juce::Colour (0xFF3A3A3A) : juce::Colour (0xFF242424));
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::white);
        b->setColour (juce::TextButton::textColourOffId, juce::Colours::grey);
    }

private:
    Boom808Processor& processor;
    juce::Label title, bpmLabel, masterLabel;
    juce::TextButton playButton, clearButton;
    juce::Slider bpmSlider, masterSlider;
    std::array<juce::Label, kNumChannels> labels;
    std::array<std::array<std::unique_ptr<juce::TextButton>, kNumSteps>, kNumChannels> stepButtons;
    std::array<juce::TextButton, kNumChannels> muteButtons;
    std::array<juce::Slider, kNumChannels> volSliders;
    std::unique_ptr<ButtonAttachment> playAttachment;
    std::unique_ptr<SliderAttachment> bpmAttachment, masterAttachment;
    std::array<std::unique_ptr<ButtonAttachment>, kNumChannels> muteAttachments;
    std::array<std::unique_ptr<SliderAttachment>, kNumChannels> volAttachments;
};

juce::AudioProcessorEditor* Boom808Processor::createEditor()
{
    return new Boom808Editor (*this);
}

void Boom808Processor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
    {
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));

        if (auto* pat = xml->getChildByName ("PATTERN"))
        {
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                auto row = pat->getStringAttribute ("ch" + juce::String (ch));
                for (int s = 0; s < kNumSteps && s < row.length(); ++s)
                    pattern[ch][s] = (row[s] == '1');
            }
        }

        if (auto* ed = dynamic_cast<Boom808Editor*> (getActiveEditor()))
            ed->refreshSteps();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Boom808Processor();
}
