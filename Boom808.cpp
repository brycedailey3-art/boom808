// Boom808 v6 — barebones 808 drum machine instrument.
// 8 channels, 16-step sequencer, one fixed embedded 808 kit (real TR-808
// samples, Michael Fischer set, free). No sample switching in v6.
// Per channel: volume + tilt EQ. PATTERN button: hover shows the preset
// list, mouse wheel steps through the presets — clicking never changes
// the pattern. FREEZE locks all sequencer steps + CLEAR + pattern
// changes, so a good pattern survives accidents. All patterns start
// blank. MIDI notes C1..G1 (36..43) trigger the 8 sounds.
// "MIDI DRAG" button drags the current pattern out as a .mid file.
// v5 — GLOBAL SLOTS: 4 slots (A-D), each stores all 8 channels.
// Live workflow: keep Boom808 live in Studio One and edit steps in the
// plugin while the song plays; drag MIDI only at the end, once the
// pattern is final. MIDI notes 24..27 (C1..D#1 in JUCE numbering)
// select slots A..D, so a trigger note on the Studio One timeline
// switches the whole kit pattern for a section. One edit to a slot
// updates every section that uses that slot — no delete + re-drag.
// FREEZE blocks UI slot changes, but MIDI slot triggers still switch,
// so an arrangement keeps playing while edits stay protected.
// v6 — QUANTIZED START: PLAY arms the pattern and waits for the next
// beat from Studio One. The DAW playhead gives ppqPosition (quarter
// notes). PLAY on a beat starts at once; PLAY off a beat waits for
// ceil(ppq), then starts step 1. PLAY while Studio One stops arms
// until Studio One plays, then waits for the next beat. No playhead
// (standalone test) starts at once. The PLAY button shows WAIT while
// it waits. Once the pattern starts it runs on the internal clock
// at the DAW BPM, as in v5.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <functional>

#include "Boom808Samples.h"

static constexpr int kNumChannels = 8;
static constexpr int kNumSteps = 16;
static constexpr int kNumSlots = 4;
static constexpr int kSlotTriggerBase = 24; // MIDI 24..27 select slots A..D
static const char* kSlotNames[kNumSlots] = { "A", "B", "C", "D" };
static const char* kChannelNames[kNumChannels] =
    { "Kick", "Snare", "Clap", "Hat C", "Hat O", "Tom", "Rim", "Crash" };

// Pattern presets: index 0 = blank, 1..3 = the 3 most common patterns.
// Each row is 16 steps, "1" = hit.
static const char* kPresetPatterns[kNumChannels][4] =
{
    { "0000000000000000", "1000100010001000", "1000000000100000", "1000000100100000" }, // Kick
    { "0000000000000000", "0000000010000000", "0001000000010000", "0001000000010001" }, // Snare
    { "0000000000000000", "0001000000010000", "0000000010000000", "0010001000100010" }, // Clap
    { "0000000000000000", "1010101010101010", "1111111111111111", "0010001000100010" }, // Hat C
    { "0000000000000000", "0000000000000010", "0001000000010000", "0010000010000000" }, // Hat O
    { "0000000000000000", "0000000000000011", "0000000000001111", "1000000010000000" }, // Tom
    { "0000000000000000", "0001000000010000", "1000100010001000", "0010001000100010" }, // Rim
    { "0000000000000000", "1000000000000000", "1000000010000000", "1000100010001000" }, // Crash
};

static const char* kPresetNames[kNumChannels][3] =
{
    { "Four", "Trap", "Boom bap" },        // Kick
    { "Halftime", "Backbeat", "Trap" },    // Snare
    { "Backbeat", "Halftime", "Offbeat" }, // Clap
    { "8ths", "16ths", "Offbeat" },       // Hat C
    { "Last 16th", "Backbeat", "Offbeat" },// Hat O
    { "Pickup", "Fill", "Steady" },       // Tom
    { "Backbeat", "Four", "Offbeat" },     // Rim
    { "Downbeat", "Half", "Four" },       // Crash
};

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
    double samplePos = 0.0; // position in the embedded sample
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
            eqParam[ch] = apvts.getRawParameterValue ("eq" + juce::String (ch));
        }
        // All patterns start blank; the pattern button fills one in.
    }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override
    {
        sampleRateHz = sampleRate;
        loadSamples();

        auto lp = [] (double fc, double sr)
            { return (float) (1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * fc / sr)); };
        auto hp = [] (double fc, double sr)
            { return (float) std::exp (-2.0 * juce::MathConstants<double>::pi * fc / sr); };

        hpSnare = hp (1200.0, sampleRate);  lpSnare = lp (4500.0, sampleRate);
        hpClap  = hp (700.0, sampleRate);   lpClap  = lp (3200.0, sampleRate);
        hpHat   = hp (7800.0, sampleRate);
        hpRim   = hp (2500.0, sampleRate);
        hpCrash = hp (5200.0, sampleRate);

        juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) samplesPerBlock, 1 };
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            eqLow[ch].prepare (spec);
            eqHigh[ch].prepare (spec);
            eqLow[ch].reset();
            eqHigh[ch].reset();
            eqSmooth[ch] = 0.0f;
            updateEqCoefficients (ch, 0.0f);
        }

        samplesToNextStep = 0.0;
        currentStep = 0;
        wasPlaying = false;
        pendingStart = false;
        waitingForBeat = false;
        waitingFlag.store (false);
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

    const juce::String getName() const override { return "Boom808 v6"; }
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

    // Wheel only: dir +1 = next preset, -1 = previous. Clicking never
    // changes the pattern, and FREEZE blocks this from the editor side.
    void stepPreset (int ch, int dir)
    {
        if (ch < 0 || ch >= kNumChannels) return;
        presetIndex[ch] = (presetIndex[ch] + dir + 4) % 4;
        applyPreset (ch);
    }

    // ---- Global slots (v5) ----
    // Each slot stores the full kit pattern (all 8 channels). `pattern`
    // is always the live view of the current slot. Switching saves the
    // live pattern into the old slot, then loads the new slot.
    void selectSlot (int s)
    {
        if (s < 0 || s >= kNumSlots || s == currentSlot) return;
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int st = 0; st < kNumSteps; ++st)
                slotPatterns[currentSlot][ch][st] = pattern[ch][st];
        currentSlot = s;
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            for (int st = 0; st < kNumSteps; ++st)
                pattern[ch][st] = slotPatterns[s][ch][st];
            presetIndex[ch] = 0; // a slot pattern is custom, not a preset
        }
    }

    void stepSlot (int dir)
    {
        selectSlot ((currentSlot + dir + kNumSlots) % kNumSlots);
    }

    int getCurrentSlot() const { return currentSlot; }

    void applyPreset (int ch)
    {
        const char* p = kPresetPatterns[ch][presetIndex[ch]];
        for (int s = 0; s < kNumSteps; ++s)
            pattern[ch][s] = (p[s] == '1');
    }

    const char* getPresetName (int ch) const
    {
        return presetIndex[ch] == 0 ? "PATTERN" : kPresetNames[ch][presetIndex[ch] - 1];
    }

    double getBpmValue() const
    {
        return bpmParam != nullptr ? (double) bpmParam->load() : 140.0;
    }

    // v6: true while PLAY waits for the next DAW beat (editor shows WAIT).
    bool isWaitingForBeat() const { return waitingFlag.load(); }
    bool getPlayingState() const
    {
        return playingParam != nullptr && playingParam->load() > 0.5f;
    }

    bool isChannelMuted (int ch) const
    {
        return ch >= 0 && ch < kNumChannels
            && muteParam[ch] != nullptr && muteParam[ch]->load() > 0.5f;
    }

    // Build a 1-bar MIDI file from the live pattern. 16 steps = 16th notes,
    // notes 36..43 (C1..G1), velocity 100, ~90% step length. Muted channels
    // are left out. Tempo comes from the BPM parameter.
    juce::MidiFile buildPatternMidiFile() const
    {
        juce::MidiMessageSequence seq;
        double bpm = getBpmValue();
        if (bpm <= 0.0) bpm = 140.0;
        seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / bpm)), 0.0);

        const int ticksPerQuarter = 960;
        const int ticksPerStep = ticksPerQuarter / 4;
        const int noteLength = (int) (ticksPerStep * 0.9);

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            if (isChannelMuted (ch)) continue;
            for (int s = 0; s < kNumSteps; ++s)
            {
                if (! pattern[ch][s]) continue;
                double on = (double) (s * ticksPerStep);
                seq.addEvent (juce::MidiMessage::noteOn (1, 36 + ch, (juce::uint8) 100), on);
                seq.addEvent (juce::MidiMessage::noteOff (1, 36 + ch), on + noteLength);
            }
        }
        seq.updateMatchedPairs();

        juce::MidiFile file;
        file.setTicksPerQuarterNote (ticksPerQuarter);
        file.addTrack (seq);
        return file;
    }

    juce::File writePatternMidiFile() const
    {
        auto f = juce::File::getSpecialLocation (juce::File::tempDirectory)
                     .getChildFile ("boom808-pattern.mid");
        if (auto stream = f.createOutputStream())
            buildPatternMidiFile().writeTo (*stream);
        return f;
    }

    bool pattern[kNumChannels][kNumSteps] = {};
    bool slotPatterns[kNumSlots][kNumChannels][kNumSteps] = {};
    int currentSlot = 0;
    int presetIndex[kNumChannels] = {};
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
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "eq" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " EQ",
                juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f));
        }

        return layout;
    }

    void triggerVoice (int ch, float velocity)
    {
        if (ch == 3) voices[4].active = false; // closed hat chokes open hat
        auto& v = voices[ch];
        v.active = true;
        v.t = 0.0;
        v.samplePos = 0.0;
        v.phase = 0.0;
        v.velocity = velocity;
        v.lpState = 0.0f;
        v.hpState = 0.0f;
        v.hpPrev = 0.0f;
    }

    float renderVoice (int ch, DrumVoice& v);
    float renderSample (int ch, DrumVoice& v);
    void loadSamples();

    std::atomic<float>* bpmParam = nullptr;
    std::atomic<float>* masterParam = nullptr;
    std::atomic<float>* playingParam = nullptr;
    std::atomic<float>* volParam[kNumChannels] = {};
    std::atomic<float>* muteParam[kNumChannels] = {};
    std::atomic<float>* eqParam[kNumChannels] = {};

    // Per-channel tilt EQ: low shelf 200 Hz + high shelf 6 kHz.
    juce::dsp::IIR::Filter<float> eqLow[kNumChannels], eqHigh[kNumChannels];
    float eqSmooth[kNumChannels] = {};

    void updateEqCoefficients (int ch, float tilt)
    {
        float g = std::pow (10.0f, tilt * 12.0f / 20.0f);
        *eqLow[ch].coefficients = *juce::dsp::IIR::Coefficients<float>::makeLowShelf (
            sampleRateHz, 200.0, 0.7071, 1.0f / g);
        *eqHigh[ch].coefficients = *juce::dsp::IIR::Coefficients<float>::makeHighShelf (
            sampleRateHz, 6000.0, 0.7071, g);
    }

    DrumVoice voices[kNumChannels];
    // Embedded 808 kit (one fixed WAV per channel, BinaryData). Empty buffer
    // = sample missing -> renderVoice falls back to synthesis.
    std::array<juce::AudioBuffer<float>, kNumChannels> sampleBuffers;
    std::array<double, kNumChannels> sampleRates = {};
    bool samplesLoaded = false;
    double sampleRateHz = 44100.0;
    double samplesToNextStep = 0.0;
    int currentStep = 0;
    bool wasPlaying = false;

    // v6 quantized start: PLAY arms, then the pattern starts on the
    // next DAW beat. pendingStart = PLAY on, DAW stopped, wait for
    // the transport. waitingForBeat = DAW playing, count down to the
    // next whole beat (waitTargetBeat, in ppq quarter notes).
    bool pendingStart = false;
    bool waitingForBeat = false;
    double waitTargetBeat = 0.0;
    double samplesUntilBeat = 0.0;
    std::atomic<bool> waitingFlag { false };

    // Start step 1 at once: step 0 sounds now, step 1 follows after
    // one 16th. Shared by the immediate-start path and the moment
    // a quantized wait expires.
    void startPatternNow (double samplesPerStep)
    {
        currentStep = 0;
        samplesToNextStep = samplesPerStep;
        pendingStart = false;
        waitingForBeat = false;
        waitingFlag.store (false);
        for (int ch = 0; ch < kNumChannels; ++ch)
            if (pattern[ch][0] && muteParam[ch] != nullptr && ! muteParam[ch]->load())
                triggerVoice (ch, 1.0f);
    }

    // Arm a quantized wait for the next whole beat after ppq.
    // Returns true when the wait starts; false when ppq sits on a
    // beat already (caller starts at once instead).
    bool armWaitForNextBeat (double ppq, double bpm)
    {
        double nextBeat = std::ceil (ppq - 1e-4);
        if (nextBeat <= ppq + 1e-4)
            return false;
        waitTargetBeat = nextBeat;
        samplesUntilBeat = (nextBeat - ppq) * (60.0 / bpm) * sampleRateHz;
        waitingForBeat = true;
        pendingStart = false;
        waitingFlag.store (true);
        return true;
    }

    float hpSnare = 0.0f, lpSnare = 0.0f;
    float hpClap = 0.0f, lpClap = 0.0f;
    float hpHat = 0.0f, hpRim = 0.0f, hpCrash = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Boom808Processor)
};

// ---- Sound synthesis: one sample of one voice. ----
float Boom808Processor::renderVoice (int ch, DrumVoice& v)
{
    // Real sample first; synthesis is only the fallback if a sample is missing.
    if (sampleBuffers[ch].getNumSamples() > 0)
        return renderSample (ch, v);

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

// Play one embedded sample with linear interpolation (samples are 44.1 kHz,
// the host rate may differ). Mono files, so channels are averaged if needed.
float Boom808Processor::renderSample (int ch, DrumVoice& v)
{
    auto& buf = sampleBuffers[ch];
    const int numSamples = buf.getNumSamples();
    if (numSamples <= 0)
    {
        v.active = false;
        return 0.0f;
    }

    const double inc = (sampleRates[ch] > 0.0 ? sampleRates[ch] : 44100.0) / sampleRateHz;
    const int pos = (int) v.samplePos;
    const float frac = (float) (v.samplePos - pos);

    auto sampleAt = [&buf] (int p)
    {
        if (p < 0 || p >= buf.getNumSamples()) return 0.0f;
        float s = 0.0f;
        for (int c = 0; c < buf.getNumChannels(); ++c)
            s += buf.getSample (c, p);
        return s / (float) juce::jmax (1, buf.getNumChannels());
    };

    float out = sampleAt (pos) + frac * (sampleAt (pos + 1) - sampleAt (pos));
    v.samplePos += inc;
    if (v.samplePos >= numSamples)
        v.active = false;
    return out * v.velocity;
}

void Boom808Processor::loadSamples()
{
    if (samplesLoaded) return;
    samplesLoaded = true;

    // One fixed kit, embedded via BinaryData. No switching in v3.
    static const struct { const void* data; int size; } defs[kNumChannels] =
    {
        { Boom808Samples::kick_wav,       Boom808Samples::kick_wavSize },
        { Boom808Samples::snare_wav,      Boom808Samples::snare_wavSize },
        { Boom808Samples::clap_wav,       Boom808Samples::clap_wavSize },
        { Boom808Samples::hat_closed_wav, Boom808Samples::hat_closed_wavSize },
        { Boom808Samples::hat_open_wav,   Boom808Samples::hat_open_wavSize },
        { Boom808Samples::tom_wav,        Boom808Samples::tom_wavSize },
        { Boom808Samples::rim_wav,        Boom808Samples::rim_wavSize },
        { Boom808Samples::crash_wav,      Boom808Samples::crash_wavSize },
    };

    juce::WavAudioFormat wavFormat;
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        if (defs[ch].data == nullptr || defs[ch].size <= 0) continue;
        std::unique_ptr<juce::AudioFormatReader> reader (wavFormat.createReaderFor (
            new juce::MemoryInputStream (defs[ch].data, (size_t) defs[ch].size, false), true));
        if (reader == nullptr) continue;
        sampleBuffers[ch].setSize ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&sampleBuffers[ch], 0, (int) reader->lengthInSamples, 0, true, true);
        sampleRates[ch] = reader->sampleRate;
    }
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
            // v5: MIDI 24..27 select global slots A..D. These notes never
            // trigger a drum sound, and they switch slots even when the
            // editor is frozen, so a Studio One arrangement keeps working
            // while step edits stay protected.
            if (note >= kSlotTriggerBase && note < kSlotTriggerBase + kNumSlots)
                selectSlot (note - kSlotTriggerBase);
            else if (note >= 36 && note <= 43)
                triggerVoice (note - 36, msg.getFloatVelocity());
        }
    }

    double bpm = bpmParam->load();
    bool hasPlayhead = false, hostPlaying = false, hasPpq = false;
    double ppq = 0.0;
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            hasPlayhead = true;
            hostPlaying = pos->getIsPlaying();
            if (auto b = pos->getBpm())
                bpm = *b;
            if (auto p = pos->getPpqPosition())
            {
                hasPpq = true;
                ppq = *p;
            }
        }
    }

    const double samplesPerStep = (60.0 / bpm / 4.0) * sampleRateHz;
    const float master = masterParam->load();
    const bool playing = playingParam->load() > 0.5f;

    if (! playing)
    {
        pendingStart = false;
        waitingForBeat = false;
        waitingFlag.store (false);
    }
    else if (! wasPlaying)
    {
        // PLAY just pressed: start at once only on a beat, or with
        // no DAW clock. Otherwise wait for the next whole beat.
        if (! hasPlayhead || ! hasPpq)
            startPatternNow (samplesPerStep);
        else if (! hostPlaying)
        {
            pendingStart = true;
            waitingForBeat = false;
            waitingFlag.store (true);
        }
        else if (! armWaitForNextBeat (ppq, bpm))
            startPatternNow (samplesPerStep);
    }
    else if (pendingStart)
    {
        // PLAY pressed while Studio One stopped: wait for transport,
        // then wait for the next beat.
        if (! hasPlayhead || ! hasPpq)
            startPatternNow (samplesPerStep);
        else if (hostPlaying && ! armWaitForNextBeat (ppq, bpm))
            startPatternNow (samplesPerStep);
    }
    else if (waitingForBeat && hasPlayhead && ! hostPlaying)
    {
        // Studio One stopped mid-wait: arm again, wait for transport.
        waitingForBeat = false;
        pendingStart = true;
    }
    wasPlaying = playing;

    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        float target = eqParam[ch]->load();
        if (std::abs (target - eqSmooth[ch]) > 0.001f)
        {
            eqSmooth[ch] += (target - eqSmooth[ch]) * 0.1f;
            updateEqCoefficients (ch, eqSmooth[ch]);
        }
    }

    auto* outL = buffer.getWritePointer (0);
    auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int s = 0; s < buffer.getNumSamples(); ++s)
    {
        if (playing)
        {
            if (waitingForBeat)
            {
                // Count down to the next DAW beat, then start step 1.
                if (--samplesUntilBeat <= 0.0)
                    startPatternNow (samplesPerStep);
            }
            else if (! pendingStart)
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
            // pendingStart: PLAY is armed, Studio One stopped — silent.
        }

        float out = 0.0f;
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            if (! voices[ch].active) continue;
            float v = renderVoice (ch, voices[ch]);
            v = eqLow[ch].processSample (v);
            v = eqHigh[ch].processSample (v);
            out += v * volParam[ch]->load();
        }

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
    // v5: all four global slots + the current slot.
    auto* slots = new juce::XmlElement ("SLOTS");
    slots->setAttribute ("current", currentSlot);
    for (int sl = 0; sl < kNumSlots; ++sl)
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            juce::String row;
            for (int s = 0; s < kNumSteps; ++s)
                row += slotPatterns[sl][ch][s] ? "1" : "0";
            // The live slot is `pattern`, not `slotPatterns[currentSlot]`
            // (that copy is only refreshed on a switch), so save the
            // live pattern for the current slot.
            if (sl == currentSlot)
            {
                row.clear();
                for (int s = 0; s < kNumSteps; ++s)
                    row += pattern[ch][s] ? "1" : "0";
            }
            slots->setAttribute ("s" + juce::String (sl) + "ch" + juce::String (ch), row);
        }
    }
    xml->addChildElement (slots);
    copyXmlToBinary (*xml, destData);
}

// Button that starts an external file drag of the current pattern as MIDI.
// A plain TextButton gets no drag behaviour, so this subclass fires once
// per mouse-drag and hands the .mid file to the OS drag-and-drop.
class MidiDragButton : public juce::TextButton
{
public:
    std::function<void()> onDragStart;

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragStarted && onDragStart != nullptr)
        {
            dragStarted = true;
            onDragStart();
        }
        TextButton::mouseDrag (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        dragStarted = false;
        TextButton::mouseUp (e);
    }

private:
    bool dragStarted = false;
};

// SLOT button: click selects that slot directly (deterministic —
// the label is the slot, so there is no surprise cycle), and the
// mouse wheel steps to the next / previous slot.
class SlotButton : public juce::TextButton
{
public:
    std::function<void (int)> onWheel; // +1 = next slot, -1 = previous

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (onWheel != nullptr && wheel.deltaY != 0.0f)
            onWheel (wheel.deltaY > 0.0f ? 1 : -1);
    }
};

// PATTERN button: clicking never changes the pattern. The mouse wheel
// steps through the presets, and hovering shows the preset list.
class PatternButton : public juce::TextButton
{
public:
    std::function<void (int)> onWheel;      // +1 = next preset, -1 = previous
    std::function<void()> onHoverEnter;
    std::function<void()> onHoverExit;

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (onWheel != nullptr && wheel.deltaY != 0.0f)
            onWheel (wheel.deltaY > 0.0f ? 1 : -1);
    }

    void mouseEnter (const juce::MouseEvent& e) override
    {
        TextButton::mouseEnter (e);
        if (onHoverEnter != nullptr) onHoverEnter();
    }

    void mouseExit (const juce::MouseEvent& e) override
    {
        TextButton::mouseExit (e);
        if (onHoverExit != nullptr) onHoverExit();
    }
};

// Hover list: the 4 presets for one channel (Blank + 3 named).
// Display only — the wheel changes the preset, the highlight follows.
class PatternListPopup : public juce::Component
{
public:
    std::function<void (int)> onWheel;
    std::function<void()> onHoverExit;

    PatternListPopup()
    {
        setAlwaysOnTop (true);
        for (int i = 0; i < 4; ++i)
        {
            rows[i].setFont (juce::Font (12.0f));
            addAndMakeVisible (rows[i]);
        }
    }

    void showFor (int ch, int current)
    {
        for (int i = 0; i < 4; ++i)
        {
            juce::String name = (i == 0) ? "Blank" : juce::String (kPresetNames[ch][i - 1]);
            rows[i].setText (name, juce::dontSendNotification);
            rows[i].setColour (juce::Label::textColourId,
                               i == current ? juce::Colours::white : juce::Colours::grey);
            rows[i].setColour (juce::Label::backgroundColourId,
                               i == current ? juce::Colour (0xFFFF7A1A)
                                            : juce::Colours::transparentBlack);
        }
        setVisible (true);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xFF2A2A2A));
        g.setColour (juce::Colour (0xFF555555));
        g.drawRect (getLocalBounds(), 1);
    }

    void resized() override
    {
        for (int i = 0; i < 4; ++i)
            rows[i].setBounds (4, 4 + i * 20, getWidth() - 8, 20);
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (onWheel != nullptr && wheel.deltaY != 0.0f)
            onWheel (wheel.deltaY > 0.0f ? 1 : -1);
    }

    void mouseExit (const juce::MouseEvent& e) override
    {
        Component::mouseExit (e);
        if (onHoverExit != nullptr) onHoverExit();
    }

private:
    std::array<juce::Label, 4> rows;
};

// ---- Barebones editor: 8 x 16 step grid, mute + volume per row. ----
class Boom808Editor : public juce::AudioProcessorEditor,
                      private juce::Timer
{
public:
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    Boom808Editor (Boom808Processor& p)
        : AudioProcessorEditor (p), processor (p)
    {
        // NOTE: setSize() is called at the END of this constructor, not here.
        // setSize triggers resized() at once, and resized() touches the step
        // buttons — which do not exist until the loop below creates them.
        // Calling it first crashed the editor on open (no UI in Studio One).

        playButton.setButtonText ("PLAY");
        playButton.setClickingTogglesState (true);
        addAndMakeVisible (playButton);
        playAttachment = std::make_unique<ButtonAttachment> (processor.apvts, "playing", playButton);

        bpmSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        bpmSlider.setRange (60.0, 200.0, 1.0);
        bpmSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 50, 20);
        addAndMakeVisible (bpmSlider);
        bpmAttachment = std::make_unique<SliderAttachment> (processor.apvts, "bpm", bpmSlider);

        masterSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        masterSlider.setRange (0.0, 1.0, 0.01);
        masterSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 50, 20);
        addAndMakeVisible (masterSlider);
        masterAttachment = std::make_unique<SliderAttachment> (processor.apvts, "master", masterSlider);

        clearButton.setButtonText ("CLEAR");
        clearButton.onClick = [this] { processor.clearPattern(); refreshSteps(); };
        addAndMakeVisible (clearButton);

        freezeButton.setButtonText ("FREEZE");
        freezeButton.setClickingTogglesState (true);
        freezeButton.setTooltip ("Lock the pattern: steps, CLEAR and preset changes stop until you unfreeze");
        freezeButton.onClick = [this] { setFrozen (freezeButton.getToggleState()); };
        addAndMakeVisible (freezeButton);

        // v5 global slots: one slot stores the full kit. Click a slot to
        // select it for editing, wheel steps through slots, MIDI 24..27
        // select slots A..D from the Studio One timeline.
        slotLabel.setText ("SLOT", juce::dontSendNotification);
        slotLabel.setFont (juce::Font (11.0f).boldened());
        addAndMakeVisible (slotLabel);
        for (int sl = 0; sl < kNumSlots; ++sl)
        {
            slotButtons[sl].setButtonText (kSlotNames[sl]);
            slotButtons[sl].setTooltip ("Slot: click to select, wheel to step, MIDI note "
                                        + juce::String (kSlotTriggerBase + sl)
                                        + " selects this slot from Studio One");
            slotButtons[sl].onClick = [this, sl]
            {
                if (frozen) return;
                processor.selectSlot (sl);
                refreshSteps();
            };
            slotButtons[sl].onWheel = [this] (int dir)
            {
                if (frozen) return;
                processor.stepSlot (dir);
                refreshSteps();
            };
            addAndMakeVisible (slotButtons[sl]);
        }
        slotHint.setText ("MIDI 24-27 = A-D", juce::dontSendNotification);
        slotHint.setFont (juce::Font (11.0f));
        addAndMakeVisible (slotHint);

        addAndMakeVisible (patternPopup);
        patternPopup.setVisible (false);
        patternPopup.onHoverExit = [this] { hidePatternPopupSoon(); };

        midiDragButton.setButtonText ("MIDI DRAG");
        midiDragButton.setTooltip ("Drag onto a Studio One track to drop the pattern as MIDI");
        midiDragButton.onDragStart = [this] { startMidiDrag(); };
        addAndMakeVisible (midiDragButton);

        volHeader.setText ("VOL", juce::dontSendNotification);
        volHeader.setFont (juce::Font (11.0f));
        addAndMakeVisible (volHeader);
        eqHeader.setText ("EQ", juce::dontSendNotification);
        eqHeader.setFont (juce::Font (11.0f));
        addAndMakeVisible (eqHeader);

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            labels[ch].setText (kChannelNames[ch], juce::dontSendNotification);
            addAndMakeVisible (labels[ch]);

            patternButtons[ch].setButtonText (processor.getPresetName (ch));
            patternButtons[ch].onWheel = [this, ch] (int dir)
            {
                if (frozen) return;
                processor.stepPreset (ch, dir);
                refreshSteps();
            };
            patternButtons[ch].onHoverEnter = [this, ch] { showPatternPopup (ch); };
            patternButtons[ch].onHoverExit = [this] { hidePatternPopupSoon(); };
            addAndMakeVisible (patternButtons[ch]);

            for (int s = 0; s < kNumSteps; ++s)
            {
                auto b = std::make_unique<juce::TextButton>();
                b->setClickingTogglesState (true);
                b->setToggleState (processor.pattern[ch][s], juce::dontSendNotification);
                b->onClick = [this, ch, s]
                {
                    processor.setStep (ch, s, stepButtons[ch][s]->getToggleState());
                    processor.presetIndex[ch] = 0;
                    updateStepColour (ch, s);
                    updatePatternButton (ch);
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

            eqSliders[ch].setSliderStyle (juce::Slider::LinearHorizontal);
            eqSliders[ch].setRange (-1.0, 1.0, 0.01);
            eqSliders[ch].setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            addAndMakeVisible (eqSliders[ch]);
            eqAttachments[ch] = std::make_unique<SliderAttachment> (
                processor.apvts, "eq" + juce::String (ch), eqSliders[ch]);
        }

        refreshSteps();
        updateSlotButtons();
        lastSeenSlot = processor.getCurrentSlot();
        startTimer (100); // pick up slot switches from MIDI trigger notes
        setSize (1080, 440);
    }

    void paint (juce::Graphics& g) override
    {
        // The editor must paint its own background: without this the plugin
        // window can show up blank in some hosts.
        g.fillAll (juce::Colour (0xFF1B1B1B));
        g.setColour (juce::Colour (0xFFFF7A1A));
        g.fillRect (0, 0, getWidth(), 3);
    }

    void resized() override
    {
        slotLabel.setBounds (10, 8, 40, 24);
        for (int sl = 0; sl < kNumSlots; ++sl)
            slotButtons[sl].setBounds (55 + sl * 36, 8, 32, 24);
        slotHint.setBounds (205, 8, 120, 24);

        playButton.setBounds (10, 44, 90, 30);
        bpmSlider.setBounds (150, 44, 170, 30);
        masterSlider.setBounds (390, 44, 170, 30);
        midiDragButton.setBounds (860, 44, 110, 30);
        clearButton.setBounds (980, 44, 90, 30);
        freezeButton.setBounds (700, 44, 90, 30);
        volHeader.setBounds (870, 72, 80, 16);
        eqHeader.setBounds (955, 72, 115, 16);

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            int y = 90 + ch * 42;
            labels[ch].setBounds (10, y, 50, 40);
            patternButtons[ch].setBounds (62, y, 88, 40);
            for (int s = 0; s < kNumSteps; ++s)
                if (stepButtons[ch][s] != nullptr)
                    stepButtons[ch][s]->setBounds (155 + s * 42, y, 40, 40);
            muteButtons[ch].setBounds (835, y, 30, 40);
            volSliders[ch].setBounds (870, y, 80, 40);
            eqSliders[ch].setBounds (955, y, 115, 40);
        }
    }

    void refreshSteps()
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            for (int s = 0; s < kNumSteps; ++s)
            {
                stepButtons[ch][s]->setToggleState (processor.pattern[ch][s],
                                                    juce::dontSendNotification);
                updateStepColour (ch, s);
            }
            updatePatternButton (ch);
        }
        updateSlotButtons();
    }

    void updateSlotButtons()
    {
        int cur = processor.getCurrentSlot();
        for (int sl = 0; sl < kNumSlots; ++sl)
        {
            slotButtons[sl].setColour (juce::TextButton::buttonColourId,
                sl == cur ? juce::Colour (0xFFFF7A1A) : juce::Colour (0xFF2A2A2A));
            slotButtons[sl].setColour (juce::TextButton::textColourOffId,
                sl == cur ? juce::Colours::white : juce::Colours::grey);
        }
        lastSeenSlot = cur;
    }

    // MIDI trigger notes switch slots on the audio thread, where the
    // editor cannot be told directly — poll the current slot instead.
    // v6: also poll the quantized-start wait, so PLAY reads WAIT
    // while the pattern waits for the next DAW beat.
    void timerCallback() override
    {
        if (processor.getCurrentSlot() != lastSeenSlot)
            refreshSteps();

        juce::String want = processor.isWaitingForBeat() ? "WAIT"
            : processor.getPlayingState() ? "STOP" : "PLAY";
        if (playButton.getButtonText() != want)
            playButton.setButtonText (want);
    }

    void updatePatternButton (int ch)
    {
        patternButtons[ch].setButtonText (processor.getPresetName (ch));
        if (patternPopup.isVisible() && popupChannel == ch)
            patternPopup.showFor (ch, processor.presetIndex[ch]);
    }

    // FREEZE on: steps, CLEAR and preset changes stop. Play, BPM, master,
    // mute, volume, EQ and MIDI DRAG keep working — they never change
    // the pattern itself.
    void setFrozen (bool f)
    {
        frozen = f;
        freezeButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xFFC0392B));
        freezeButton.setColour (juce::TextButton::buttonColourId,
                                f ? juce::Colour (0xFFC0392B) : juce::Colour (0xFF2A2A2A));
        clearButton.setEnabled (! f);
        for (int sl = 0; sl < kNumSlots; ++sl)
            slotButtons[sl].setEnabled (! f);
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int s = 0; s < kNumSteps; ++s)
                if (stepButtons[ch][s] != nullptr)
                    stepButtons[ch][s]->setEnabled (! f);
        if (f)
        {
            patternPopup.setVisible (false);
            popupChannel = -1;
        }
    }

    void showPatternPopup (int ch)
    {
        popupChannel = ch;
        patternPopup.onWheel = [this, ch] (int dir)
        {
            if (frozen) return;
            processor.stepPreset (ch, dir);
            refreshSteps();
        };
        int bx = patternButtons[ch].getX();
        int by = patternButtons[ch].getBottom() + 2;
        if (by + 88 > getHeight())
            by = patternButtons[ch].getY() - 88 - 2;
        patternPopup.setBounds (bx, by, 120, 88);
        patternPopup.showFor (ch, processor.presetIndex[ch]);
    }

    // Hide only once the mouse has left both the button and the list,
    // so moving between them never flickers the list away.
    void hidePatternPopupSoon()
    {
        juce::Component::SafePointer<Boom808Editor> safe (this);
        juce::Timer::callAfterDelay (120, [safe]
        {
            if (safe == nullptr || ! safe->patternPopup.isVisible())
                return;
            int ch = safe->popupChannel;
            if (ch < 0)
                return;
            bool overButton = safe->patternButtons[ch].isMouseOver (true);
            bool overPopup = safe->patternPopup.isMouseOver (true);
            if (! overButton && ! overPopup)
            {
                safe->patternPopup.setVisible (false);
                safe->popupChannel = -1;
            }
        });
    }

    // Write the live pattern to a temp .mid file and hand it to the OS drag,
    // so Studio One accepts the drop onto an instrument track.
    void startMidiDrag()
    {
        auto file = processor.writePatternMidiFile();
        if (file.existsAsFile())
            juce::DragAndDropContainer::performExternalDragDropOfFiles (
                { file.getFullPathName() }, false, this);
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
    juce::Label volHeader, eqHeader, slotLabel, slotHint;
    juce::TextButton playButton, clearButton, freezeButton;
    std::array<SlotButton, kNumSlots> slotButtons;
    int lastSeenSlot = 0;
    MidiDragButton midiDragButton;
    PatternListPopup patternPopup;
    int popupChannel = -1;
    bool frozen = false;
    juce::Slider bpmSlider, masterSlider;
    std::array<juce::Label, kNumChannels> labels;
    std::array<PatternButton, kNumChannels> patternButtons;
    std::array<std::array<std::unique_ptr<juce::TextButton>, kNumSteps>, kNumChannels> stepButtons;
    std::array<juce::TextButton, kNumChannels> muteButtons;
    std::array<juce::Slider, kNumChannels> volSliders, eqSliders;
    std::unique_ptr<ButtonAttachment> playAttachment;
    std::unique_ptr<SliderAttachment> bpmAttachment, masterAttachment;
    std::array<std::unique_ptr<ButtonAttachment>, kNumChannels> muteAttachments;
    std::array<std::unique_ptr<SliderAttachment>, kNumChannels> volAttachments, eqAttachments;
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

        if (auto* slots = xml->getChildByName ("SLOTS"))
        {
            for (int sl = 0; sl < kNumSlots; ++sl)
            {
                for (int ch = 0; ch < kNumChannels; ++ch)
                {
                    auto row = slots->getStringAttribute (
                        "s" + juce::String (sl) + "ch" + juce::String (ch));
                    for (int s = 0; s < kNumSteps && s < row.length(); ++s)
                        slotPatterns[sl][ch][s] = (row[s] == '1');
                }
            }
            int sl = slots->getIntAttribute ("current", 0);
            currentSlot = 0;
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                for (int s = 0; s < kNumSteps; ++s)
                    pattern[ch][s] = slotPatterns[juce::jlimit (0, kNumSlots - 1, sl)][ch][s];
                presetIndex[ch] = 0;
            }
            currentSlot = juce::jlimit (0, kNumSlots - 1, sl);
        }
        else if (auto* pat = xml->getChildByName ("PATTERN"))
        {
            // v4 sessions have no SLOTS: the old pattern becomes slot A.
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                auto row = pat->getStringAttribute ("ch" + juce::String (ch));
                for (int s = 0; s < kNumSteps && s < row.length(); ++s)
                {
                    pattern[ch][s] = (row[s] == '1');
                    slotPatterns[0][ch][s] = pattern[ch][s];
                }
            }
            currentSlot = 0;
        }

        if (auto* ed = dynamic_cast<Boom808Editor*> (getActiveEditor()))
            ed->refreshSteps();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Boom808Processor();
}
