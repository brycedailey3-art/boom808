// Trapbox v13 — barebones 808 drum machine instrument, consolidated
// with Boom808 Slots: the slot-triggered model wins, with full
// Trapbox function. 8 channels, 32-step sequencer, one fixed embedded
// 808 kit (real TR-808 samples, Michael Fischer set, free). Per
// channel: volume. PATTERN button: hover shows the preset list, mouse
// wheel steps through the presets — clicking never changes the
// pattern. FREEZE locks all sequencer steps + CLEAR + preset changes,
// so a good pattern survives accidents. All patterns start blank.
// "MIDI DRAG" drags all six slots out as a .mid file, one bar each.
// v5 — GLOBAL SLOTS: 6 slots (A-F), each stores all 8 channels.
// Live workflow: keep Trapbox live in Studio One and edit steps in the
// plugin while the song plays; drag MIDI only at the end, once the
// pattern is final. A slot note on the Studio One timeline picks the
// slot and starts its pattern looping from step 1 at the next SYNC
// boundary. A note while stopped turns PLAY on. One edit to a slot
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
// v7 — QUANT SELECTOR + TRANSPORT FREEZE: the SYNC box picks the wait
// length — Beat, 1 Bar (default), 2 Bars, 4 Bars. A bar is 4 quarter
// notes (4/4). PLAY waits for the next boundary of that length, then
// starts step 1 on the downbeat. PAUSE FIX: when Studio One pauses
// or stops, Trapbox stops at once — the voices cut, the output goes
// silent, the step freezes. On resume it picks up at the step that
// matches the DAW playhead (step = floor(ppq * 4) % 32, next step at
// the next 16th boundary), so it stays in sync. No playhead still
// runs on the internal clock, as before.
// v7 — DROPDOWN CLICK + CUSTOM PRESETS: clicking a row in the preset
// dropdown selects it. Customs save in the session.
// v8 — TRAPBOX: renamed from Boom808. Same plugin ID, so Studio One
// sessions keep working. 9 outputs (Mix + one per drum), a per-drum
// output picker, per-step velocity (wheel + fill bar), dropdown rows
// highlight under the mouse, popups close on select, EQ removed.
// v7 — SAMPLES TAB: a second page, same 8 x 16 grid, that stores
// samples. Drop an audio file on a box to load it (cut to 30 s).
// Click a filled box to hear it once. On the sequencer page, click
// the drum name (kick, snare...) to pick which stored sample that
// channel plays, or the built-in kit sound. Samples save in the
// session as WAV data.
// v10 — DEBUG PASS, no new features: step velocity is honoured on
// every trigger path (the pattern-start hit and the pause-resume hit
// used to fire at full velocity whatever the wheel said). The
// right-click save menu greys out "Save current pattern" at the
// 8-custom cap and says why, instead of silently doing nothing.
// v13 — 808 MELODY LANE + CLICK MODEL + MIX FX: right-click a step
// opens the step menu (Split), never deletes. A docked 808 piano-roll
// strip sits under the drum grid (shows on startup, collapses with an
// arrow): 32 steps, scale-only rows, pitch per step, two handles per
// note (left = start + dive, right = duration + glide, Studio One
// overlap style), drag-box select, Shift+Up/Down octave shift, Drag
// 808 MIDI export with pitch bend, note menu with Pitch/Octave/Dive/
// minimal ADSR. Channel reorder drag handles. Mix FX side panel
// (per-part EQ + comp, master bypass, shows each part's bus). The 808
// lane is mono, plays its own synthesized 808 bass (not the kick
// sample), and routes to Mix.
// v11 — MIDI GATE + SAFETY: a slot note gates its pattern (note-off
// stops it, or falls back to the most recently pressed held note).
// Multi-file sample drop fills slots in order. A slot switch queued
// before Stop never fires on the next Play. Deletes ask first: the
// sample box and the preset trash icon open a small Delete menu at
// the mouse (right-click never deletes on its own); right-click a
// step deletes just that step; CLEAR arms (SURE?) and needs a second
// click within 3 s. Mute cuts a ringing voice at once. MIDI drag
// exports all 6 slots, one bar each. Velocity is a glass — a rim
// around each step box, the orange fill rising with the velocity —
// and locks to 10% steps (0, 10, 20 ... 100), wheel 10% a notch.
// v9 — CONSOLIDATED + FIXES: Slots model wins — no single-drum MIDI
// notes; slot notes queue and start at the next SYNC boundary from
// step 1. Slots are A-F by pitch class, any octave. Right-click
// PATTERN opens a menu ("Save current pattern") instead of saving at
// once. Each custom row has a trash icon (grey, red on hover) to
// delete it. The dropdown locks to the channel that opened it:
// moving inside it never changes the channel, only a hover on a
// different PATTERN button re-targets it.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <atomic>
#include <functional>
#include <vector>

#include "TrapboxSamples.h"

static constexpr int kNumChannels = 8;
static constexpr int kNumSteps = 32;
static constexpr int kNumSlots = 6;
// v7 Samples tab: 16 stored samples per channel, 30 seconds max each
// (longer files are cut to 30 s on load, never rejected).
static constexpr int kMaxSamplesPerChannel = 16;
static constexpr double kMaxSampleSeconds = 30.0;
// v9: slots by pitch class, in any octave. Any A key = slot A, any B
// key = slot B, any C = slot C, any D = slot D, any E = slot E, any
// F = slot F. G keys and all sharps/flats do nothing.
static int slotForPitchClass (int note)
{
    switch (note % 12)
    {
        case 9:  return 0; // A
        case 11: return 1; // B
        case 0:  return 2; // C
        case 2:  return 3; // D
        case 4:  return 4; // E
        case 5:  return 5; // F
        default: return -1;
    }
}
static const char* kSlotNames[kNumSlots] = { "A", "B", "C", "D", "E", "F" };
static const char* kChannelNames[kNumChannels] =
    { "Kick", "Snare", "Clap", "Hat C", "Hat O", "Tom", "Rim", "Crash" };
// v8: the output list, named the way Studio One numbers its outputs
// (Stereo 1 = Mix, Stereo 2 = Kick, and so on).
static const char* kOutputNames[kNumChannels + 1] =
    { "Stereo 1 Mix", "Stereo 2 Kick", "Stereo 3 Snare", "Stereo 4 Clap",
      "Stereo 5 Hat C", "Stereo 6 Hat O", "Stereo 7 Tom", "Stereo 8 Rim",
      "Stereo 9 Crash" };

// Pattern presets: index 0 = blank, 1..3 = the 3 most common patterns.
// Each row is 32 steps, "1" = hit.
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

// v13 808 lane: one note per step. Pitch is a MIDI note number;
// the lane is mono (a new note cuts the last) and plays its own
// synthesized 808 bass, pitched per step — never the kick sample.
struct Note808
{
    bool on = false;
    int midi = 36;              // C2
    bool offScale = false;      // Shift-disabled step: chromatic, any semitone
    float lengthSteps = 1.0f;   // duration handle: <1 cut short, 1 rings to
                                // the next note, >1 extends (max 5 steps)
    int dive = 0;               // dive semitones -12..+12 (left handle, up/down)
    float diveTimeMs = 30.0f;   // dive time (note menu field)
    float attack = 0.005f;      // seconds
    float decay = 0.25f;        // seconds
    float sustain = 0.8f;       // 0..1
    float release = 0.08f;      // seconds
    float startTrim = 0.0f;     // 0..0.9 fraction of the step (left handle)
    int split = 0;              // same values as the drum split:
                                // 0 whole, 1 = 32nd, 2 = 1/8 trip,
                                // 3 = 1/16 trip (see splitPartCount)
};

// v13 scale: type 0 = major, 1 = natural minor. Root is a pitch
// class 0..11 (0 = C). In major/minor the gap between two scale
// notes is never more than a whole step, so at most one chromatic
// note sits between two scale rows — an out-of-key note lives in
// that gap, at its exact pitch height, in a different colour.
static const int kScaleIntervals[2][7] =
    { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 } };

static bool noteInScale (int midi, int root, int type)
{
    int pc = ((midi - root) % 12 + 12) % 12;
    for (int i = 0; i < 7; ++i)
        if (kScaleIntervals[type][i] == pc)
            return true;
    return false;
}

// Nearest scale note to a MIDI note; ties go up.
static int snapNoteToScale (int midi, int root, int type)
{
    if (noteInScale (midi, root, type)) return midi;
    for (int d = 1; d <= 6; ++d)
    {
        if (noteInScale (midi + d, root, type)) return midi + d;
        if (noteInScale (midi - d, root, type)) return midi - d;
    }
    return midi;
}

static juce::String midiNoteName (int midi)
{
    static const char* names[12] =
        { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    int pc = ((midi % 12) + 12) % 12;
    int oct = midi / 12 - 1;
    return juce::String (names[pc]) + juce::String (oct);
}

// v13 step split values: 0 = 1/16 (whole step), 1 = 32nd (2 parts),
// 2 = 1/8 triplet (3 parts), 3 = 1/16 triplet (3 parts). Triplet
// splits divide the step into 3 equal parts.
static int splitPartCount (int split)
{
    return split == 0 ? 1 : (split == 1 ? 2 : 3);
}

// v7 custom presets: one saved pattern per entry, auto-named Custom N.
// `number` never reuses a deleted number, so names stay unique.
struct CustomPreset
{
    int number = 0;
    bool steps[kNumSteps] = {};
    float velocities[kNumSteps] = {}; // v8: per-step velocity, 0..1
};
static constexpr int kMaxCustomPresets = 8;

// v7 stored sample: one user sample in the Samples tab. Immutable once
// decoded, so the audio thread can hold a raw pointer to it: the bank
// swaps the pointer atomically and the old object is only deleted
// 40 s later (a voice plays at most 30 s), never mid-playback.
struct StoredSample
{
    juce::String name;
    juce::AudioBuffer<float> buffer;
    double sampleRate = 44100.0;

    bool isEmpty() const { return buffer.getNumSamples() <= 0; }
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
    // v7: the stored sample this voice plays, captured at trigger time
    // from the bank (nullptr = the built-in kit sample). The object
    // stays alive while the voice plays (see StoredSample).
    const StoredSample* sample = nullptr;
    double sampleRateUsed = 44100.0;

    float noise()
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float) ((rng >> 9) & 0x7FFFFF) / 4194304.0f - 1.0f;
    }
};

// v13 808 voice: one mono synthesized 808 bass (sine + a touch of 2nd
// harmonic), pitched per step. A new note cuts the last. Glide ramps
// the frequency; the dive starts the note sharp and settles to the
// note pitch. ADSR is per note.
struct Voice808
{
    bool active = false;
    double phase = 0.0;
    double freq = 0.0;              // current frequency
    double noteFreq = 0.0;          // the note's own frequency
    double glideStartFreq = 0.0;
    double glideTargetFreq = 0.0;
    double glideRemaining = 0.0;    // samples left in the glide
    double glideTotal = 1.0;
    double diveStartFreq = 0.0;     // frequency at trigger (pitch + dive)
    double diveRemaining = 0.0;     // samples left in the dive
    double diveTotal = 1.0;
    double t = 0.0;                 // seconds since trigger
    double env = 0.0;
    int envStage = 0;               // 0 attack, 1 decay, 2 sustain, 3 release, 4 retrigger fade
    double samplesSinceTrigger = 0.0;
    double endAtSamples = -1.0;     // samples until the note ends (-1 = until next note)
    float attack = 0.005f, decay = 0.25f, sustain = 0.8f, release = 0.08f;
    int curMidi = 36;
    float velocity = 1.0f;
    double releaseEnv = 0.0;
    // v14: a retrigger fades the old note out fast (6 ms) before the
    // new note starts, so a note change never cuts the waveform.
    double fadeTotal = 1.0;         // samples in the retrigger fade
    double fadeRemaining = 0.0;     // samples left in the fade
    double fadeStartEnv = 0.0;      // envelope at the start of the fade
    bool hasPendingNote = false;    // a note waits for the fade to end
    Note808 pendingNote;            // the note that starts after the fade
    double pendingSamplesPerStep = 0.0;
    // v14: the 808 sample, captured at trigger time (like a drum
    // voice) — a sample picked mid-note never swaps the sound under
    // a playing voice. nullptr = the built-in synth.
    const StoredSample* sample = nullptr;
    double samplePos = 0.0;         // position in the sample, in frames
    // v14: the audition voice rings at most this long (-1 = no cap).
    double maxRingSeconds = -1.0;
};

// v13 pending triggers: a step can fire sub-notes (splits, start trim)
// at offsets inside the step. The step advance queues them; the
// per-sample loop fires them when their countdown reaches zero.
struct Pending808
{
    bool active = false;
    double samplesLeft = 0.0;
    Note808 note;
    int step = 0;
    bool glide = false;
    double glideSamples = 0.0;
    int glideFromMidi = 36;
};

struct PendingDrum
{
    bool active = false;
    double samplesLeft = 0.0;
    int ch = 0;
    float vel = 1.0f;
};

class TrapboxEditor;

class TrapboxProcessor : public juce::AudioProcessor
{
public:
    // v8: 9 outputs — Mix + one stereo pair per drum. Studio One
    // shows them as its output list (Stereo 1 = Mix, Stereo 2 = Kick,
    // and so on). Each drum routes to the bus its output picker picks.
    TrapboxProcessor()
        : AudioProcessor (BusesProperties()
                              .withOutput ("Mix", juce::AudioChannelSet::stereo(), true)
                              .withOutput ("Kick", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Snare", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Clap", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Hat Closed", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Hat Open", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Tom", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Rim", juce::AudioChannelSet::stereo(), false)
                              .withOutput ("Crash", juce::AudioChannelSet::stereo(), false)),
          apvts (*this, nullptr, "STATE", createLayout())
    {
        bpmParam = apvts.getRawParameterValue ("bpm");
        masterParam = apvts.getRawParameterValue ("master");
        playingParam = apvts.getRawParameterValue ("playing");
        quantParam = apvts.getRawParameterValue ("quant");
        autoplayParam = apvts.getRawParameterValue ("autoplay");
        fxBypassParam = apvts.getRawParameterValue ("fxbypass");

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            volParam[ch] = apvts.getRawParameterValue ("vol" + juce::String (ch));
            muteParam[ch] = apvts.getRawParameterValue ("mute" + juce::String (ch));
            outParam[ch] = apvts.getRawParameterValue ("out" + juce::String (ch));
            fxLpParam[ch] = apvts.getRawParameterValue ("fxlp" + juce::String (ch));
            fxHpParam[ch] = apvts.getRawParameterValue ("fxhp" + juce::String (ch));
            fxThrParam[ch] = apvts.getRawParameterValue ("fxthr" + juce::String (ch));
            fxRatParam[ch] = apvts.getRawParameterValue ("fxrat" + juce::String (ch));
            // v7: atomics start empty — std::atomic leaves its value
            // uninitialised, so set every slot by hand. -1 = built-in kit.
            activeSample[ch].store (-1);
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
                bank[ch][sl].store (nullptr);
        }
        // All patterns start blank; every velocity starts at full.
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int s = 0; s < kNumSteps; ++s)
            {
                velocity[ch][s] = 1.0f;
                for (int sl = 0; sl < kNumSlots; ++sl)
                    slotVelocities[sl][ch][s] = 1.0f;
            }
    }

    ~TrapboxProcessor() override
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
                delete bank[ch][sl].load();
        for (auto& r : retired)
            delete r.first;
    }

    void prepareToPlay (double sampleRate, int /*samplesPerBlock*/) override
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

        samplesToNextStep = 0.0;
        currentStep = 0;
        pendingSlot = -1;
        wasPlaying = false;
        pendingStart = false;
        waitingForBeat = false;
        transportFrozen = false;
        wasHostPlaying = false;
        waitingFlag.store (false);
    }

    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        auto main = layouts.getMainOutputChannelSet();
        if (main != juce::AudioChannelSet::mono()
            && main != juce::AudioChannelSet::stereo())
            return false;
        for (int b = 1; b < layouts.outputBuses.size(); ++b)
        {
            auto set = layouts.outputBuses[(size_t) b];
            if (set != juce::AudioChannelSet::disabled()
                && set != juce::AudioChannelSet::mono()
                && set != juce::AudioChannelSet::stereo())
                return false;
        }
        return true;
    }

    // v8: which output bus a drum plays through — 0 Mix, 1..8 the drum
    // buses. Defaults to the drum's own bus.
    int getOutputBus (int ch) const
    {
        if (ch < 0 || ch >= kNumChannels || outParam[ch] == nullptr)
            return 0;
        return juce::jlimit (0, kNumChannels, (int) std::round (outParam[ch]->load()));
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    const juce::String getName() const override { return "Trapbox v13"; }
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
        {
            pattern[ch][step] = on;
            // A fresh step starts at full velocity.
            if (on && velocity[ch][step] <= 0.0f)
                velocity[ch][step] = 1.0f;
        }
    }

    // v11: velocity locks to 10% steps only: 0.0, 0.1, ... 1.0. The
    // snap lives here so every path (wheel, load, drag) agrees. Ties
    // round up: 0.05 becomes 0.1, 0.95 becomes 1.0.
    static float snapVelocity (float v)
    {
        return juce::jlimit (0.0f, 1.0f, std::round (v * 10.0f) / 10.0f);
    }

    // v11: wheel on a step changes its velocity (10% a notch, 0%..100%).
    void setStepVelocity (int ch, int step, float v)
    {
        if (ch >= 0 && ch < kNumChannels && step >= 0 && step < kNumSteps)
            velocity[ch][step] = snapVelocity (v);
    }

    // v11: returns the stored value as-is, including 0.0 for a 0%
    // step. The constructor starts every velocity at 1.0, so a 0.0
    // here only ever means "scrolled to 0%", never "never set".
    float getStepVelocity (int ch, int step) const
    {
        if (ch < 0 || ch >= kNumChannels || step < 0 || step >= kNumSteps)
            return 1.0f;
        return juce::jlimit (0.0f, 1.0f, velocity[ch][step]);
    }

    // Velocity rows save as comma-separated values, 2 decimals.
    static juce::String velocitiesToString (const float v[kNumSteps])
    {
        juce::String out;
        for (int s = 0; s < kNumSteps; ++s)
        {
            if (s > 0) out += ",";
            out += juce::String (v[s], 2);
        }
        return out;
    }

    // v11: every loaded value snaps to the 10% grid, so no
    // in-between value survives a session load. Old files hold
    // 2-decimal values (0.05..1.0); they round to the nearest step.
    static void velocitiesFromString (const juce::String& in, float v[kNumSteps])
    {
        juce::StringArray parts;
        parts.addTokens (in, ",", "");
        for (int s = 0; s < kNumSteps && s < parts.size(); ++s)
            v[s] = snapVelocity (parts[s].getFloatValue());
    }

    void clearPattern()
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
            for (int s = 0; s < kNumSteps; ++s)
            {
                pattern[ch][s] = false;
                velocity[ch][s] = 1.0f;
            }
    }

    // Wheel only: dir +1 = next preset, -1 = previous. Clicking never
    // changes the pattern, and FREEZE blocks this from the editor side.
    // v7: the wheel cycles all presets — Blank + 3 built-ins + customs.
    void stepPreset (int ch, int dir)
    {
        if (ch < 0 || ch >= kNumChannels) return;
        int count = getPresetCount (ch);
        presetIndex[ch] = (presetIndex[ch] + dir + count) % count;
        applyPreset (ch);
    }

    // v7: click a row in the preset dropdown to select it.
    void selectPreset (int ch, int idx)
    {
        if (ch < 0 || ch >= kNumChannels) return;
        if (idx < 0 || idx >= getPresetCount (ch)) return;
        presetIndex[ch] = idx;
        applyPreset (ch);
    }

    // v7: right-click the PATTERN button saves the live pattern as a
    // custom preset, auto-named Custom 1, Custom 2, in order. The new
    // preset becomes the current one. Returns false at the cap of 8.
    bool saveCurrentPatternAsCustom (int ch)
    {
        if (ch < 0 || ch >= kNumChannels) return false;
        if ((int) customPatterns[ch].size() >= kMaxCustomPresets) return false;
        CustomPreset cp;
        cp.number = ++nextCustomNumber[ch];
        for (int s = 0; s < kNumSteps; ++s)
        {
            cp.steps[s] = pattern[ch][s];
            cp.velocities[s] = getStepVelocity (ch, s);
        }
        customPatterns[ch].push_back (cp);
        presetIndex[ch] = 4 + (int) customPatterns[ch].size() - 1;
        return true;
    }

    // v7: right-click a custom row in the dropdown deletes it. Only
    // custom presets delete — Blank and the built-ins never do. If
    // the deleted preset was current, the button goes back to PATTERN.
    void deleteCustomPreset (int ch, int idx)
    {
        if (ch < 0 || ch >= kNumChannels || idx < 4) return;
        int ci = idx - 4;
        if (ci < 0 || ci >= (int) customPatterns[ch].size()) return;
        customPatterns[ch].erase (customPatterns[ch].begin() + ci);
        if (presetIndex[ch] == idx)
            presetIndex[ch] = 0;
        else if (presetIndex[ch] > idx)
            presetIndex[ch]--;
    }

    // Preset rows for one channel: 0 Blank, 1..3 built-ins, 4+ customs.
    int getPresetCount (int ch) const
    {
        if (ch < 0 || ch >= kNumChannels) return 4;
        return 4 + (int) customPatterns[ch].size();
    }

    juce::String getPresetRowName (int ch, int idx) const
    {
        if (idx == 0) return "Blank";
        if (idx >= 1 && idx <= 3) return kPresetNames[ch][idx - 1];
        int ci = idx - 4;
        if (ch >= 0 && ch < kNumChannels && ci >= 0
            && ci < (int) customPatterns[ch].size())
            return "Custom " + juce::String (customPatterns[ch][ci].number);
        return {};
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
            {
                slotPatterns[currentSlot][ch][st] = pattern[ch][st];
                slotVelocities[currentSlot][ch][st] = getStepVelocity (ch, st);
                slotDrumSplit[currentSlot][ch][st] = drumSplit[ch][st];
            }
        // v13: the 808 lane saves with the slot, like the drums.
        for (int st = 0; st < kNumSteps; ++st)
            slot808[currentSlot][st] = note808[st];
        currentSlot = s;
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            for (int st = 0; st < kNumSteps; ++st)
            {
                pattern[ch][st] = slotPatterns[s][ch][st];
                // v11: copy the velocity as-is — a stored 0.0 is a 0%
                // step, not an unset one.
                velocity[ch][st] = slotVelocities[s][ch][st];
                drumSplit[ch][st] = slotDrumSplit[s][ch][st];
            }
            presetIndex[ch] = 0; // a slot pattern is custom, not a preset
        }
        for (int st = 0; st < kNumSteps; ++st)
            note808[st] = slot808[s][st];
    }

    void stepSlot (int dir)
    {
        selectSlot ((currentSlot + dir + kNumSlots) % kNumSlots);
    }

    // v9 (Slots model): a MIDI note triggers a slot — it picks the slot
    // and starts its pattern looping from step 1 at the next SYNC
    // boundary. A note while stopped also turns PLAY on. The switch
    // itself happens in startPatternNow, so every path (PLAY press,
    // armed start, wait expiry, pause resume) uses the same code.
    void triggerSlot (int s)
    {
        if (s < 0 || s >= kNumSlots) return;
        pendingSlot = s;
        if (playingParam == nullptr || playingParam->load() < 0.5f)
        {
            if (auto* p = apvts.getParameter ("playing"))
                p->setValueNotifyingHost (1.0f);
        }
    }

    // v11 MIDI gate: push a slot onto the hold stack, moving it to
    // the top if it is already held (two keys of one pitch class
    // count as one hold for that slot).
    void pushHeldSlot (int s)
    {
        for (int i = 0; i < numHeldSlots; ++i)
        {
            if (heldSlots[i] == s)
            {
                for (int j = i; j + 1 < numHeldSlots; ++j)
                    heldSlots[j] = heldSlots[j + 1];
                --numHeldSlots;
                break;
            }
        }
        if (numHeldSlots < kNumSlots)
            heldSlots[numHeldSlots++] = s;
    }

    // v11 MIDI gate: release a slot. A switch queued for this slot
    // never starts. Nothing held: stop, same as the Stop button.
    // Something still held: fall back to the most recently pressed
    // held note. A release for a slot that is neither playing nor
    // pending does nothing.
    void releaseHeldSlot (int s)
    {
        int at = -1;
        for (int i = 0; i < numHeldSlots; ++i)
        {
            if (heldSlots[i] == s) { at = i; break; }
        }
        if (at < 0) return;
        for (int i = at; i + 1 < numHeldSlots; ++i)
            heldSlots[i] = heldSlots[i + 1];
        --numHeldSlots;
        if (pendingSlot == s)
            pendingSlot = -1;
        if (numHeldSlots == 0)
        {
            if (playingParam != nullptr && playingParam->load() > 0.5f)
                if (auto* p = apvts.getParameter ("playing"))
                    p->setValueNotifyingHost (0.0f);
        }
        else
        {
            int top = heldSlots[numHeldSlots - 1];
            if (top != currentSlot)
                triggerSlot (top);
        }
    }

    int getCurrentSlot() const { return currentSlot; }

    void applyPreset (int ch)
    {
        if (presetIndex[ch] >= 4)
        {
            int ci = presetIndex[ch] - 4;
            if (ci >= 0 && ci < (int) customPatterns[ch].size())
                for (int s = 0; s < kNumSteps; ++s)
                {
                    pattern[ch][s] = customPatterns[ch][ci].steps[s];
                    // v11: copy the velocity as-is — a stored 0.0 is a
                    // 0% step, not an unset one.
                    velocity[ch][s] = customPatterns[ch][ci].velocities[s];
                }
            return;
        }
        const char* p = kPresetPatterns[ch][presetIndex[ch]];
        for (int s = 0; s < kNumSteps; ++s)
        {
            pattern[ch][s] = (p[s] == '1');
            velocity[ch][s] = 1.0f;
        }
    }

    juce::String getPresetName (int ch) const
    {
        return presetIndex[ch] == 0 ? "PATTERN" : getPresetRowName (ch, presetIndex[ch]);
    }

    // ---- v7 Samples tab ----
    // Load a file into one storage slot. Decodes on the calling thread,
    // cuts the sample to 30 s, and swaps the bank pointer atomically —
    // the audio thread never touches the file. Returns false when the
    // file is not a readable audio file or holds no samples.
    // Decode one audio file into a stored sample (WAV/AIFF/FLAC/MP3
    // via the basic formats). nullptr when the file does not decode.
    // The 30 s cut from v7 applies here too.
    static StoredSample* decodeSampleFile (const juce::File& file)
    {
        juce::AudioFormatManager formatManager;
        formatManager.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (
            formatManager.createReaderFor (file));
        if (reader == nullptr)
            return nullptr;
        int maxSamples = (int) (kMaxSampleSeconds * reader->sampleRate);
        int toRead = juce::jmin ((int) reader->lengthInSamples, maxSamples);
        if (toRead <= 0)
            return nullptr;
        auto* s = new StoredSample();
        s->name = file.getFileNameWithoutExtension();
        s->sampleRate = reader->sampleRate;
        s->buffer.setSize ((int) reader->numChannels, toRead);
        reader->read (&s->buffer, 0, toRead, 0, true, true);
        return s;
    }

    bool loadSampleFromFile (int ch, int slot, const juce::File& file)
    {
        if (ch < 0 || ch >= kNumChannels || slot < 0 || slot >= kMaxSamplesPerChannel)
            return false;
        auto* s = decodeSampleFile (file);
        if (s == nullptr)
            return false;
        retire (bank[ch][slot].exchange (s, std::memory_order_acq_rel));
        return true;
    }

    // v11: empty one stored-sample slot (right-click Delete). The old
    // sample retires like a replaced one, so a voice still playing it
    // finishes first. A channel that used the slot falls back to
    // Built-in.
    void clearSample (int ch, int slot)
    {
        if (ch < 0 || ch >= kNumChannels || slot < 0 || slot >= kMaxSamplesPerChannel)
            return;
        retire (bank[ch][slot].exchange (nullptr, std::memory_order_acq_rel));
        if (activeSample[ch].load() == slot)
            activeSample[ch].store (-1);
    }

    // v11: drop N files on one slot: they fill slots in order from
    // that slot (drop 10 snares on slot 1, slots 1-10 fill). Files
    // that do not load are skipped, and the next file takes their
    // place. Stops at slot 16. Returns how many files loaded.
    int loadSamplesIntoSlots (int ch, int firstSlot, const juce::StringArray& files)
    {
        if (ch < 0 || ch >= kNumChannels) return 0;
        int target = firstSlot;
        int loaded = 0;
        for (auto& f : files)
        {
            if (target >= kMaxSamplesPerChannel) break;
            if (loadSampleFromFile (ch, target, juce::File (f)))
            {
                ++target;
                ++loaded;
            }
        }
        return loaded;
    }

    // v14: the first open (empty) Samples slot for a channel, or -1
    // when all 16 are full.
    int firstEmptySampleSlot (int ch) const
    {
        if (ch < 0 || ch >= kNumChannels) return -1;
        for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
            if (getBankSample (ch, sl) == nullptr)
                return sl;
        return -1;
    }

    // v14: drop files on a sequencer slot — they fill open Samples
    // slots in order from the first empty one. Returns the first slot
    // that filled, or -1 when nothing loaded (no open slot, or no
    // file decoded).
    int loadSamplesIntoFirstOpenSlot (int ch, const juce::StringArray& files)
    {
        int first = firstEmptySampleSlot (ch);
        if (first < 0) return -1;
        int loaded = loadSamplesIntoSlots (ch, first, files);
        return loaded > 0 ? first : -1;
    }

    // Pick the sound a channel plays: -1 = built-in kit, else a slot.
    void selectSample (int ch, int slot)
    {
        if (ch < 0 || ch >= kNumChannels) return;
        if (slot >= 0 && (slot >= kMaxSamplesPerChannel || getBankSample (ch, slot) == nullptr))
            return;
        activeSample[ch].store (slot);
    }

    int getActiveSample (int ch) const
    {
        if (ch < 0 || ch >= kNumChannels) return -1;
        return activeSample[ch].load();
    }

    // Step through the picker list (Built-in + filled slots), skipping
    // empty slots. Used by the sample popup wheel.
    void stepSample (int ch, int dir)
    {
        if (ch < 0 || ch >= kNumChannels) return;
        auto rows = getSampleRows (ch);
        if (rows.isEmpty()) return;
        int cur = getSampleRowForActive (ch);
        int next = (cur + dir + rows.size()) % rows.size();
        selectSample (ch, rows[next]);
    }

    // Picker rows for one channel: row 0 = Built-in, the rest are the
    // filled slots in slot order. Each row holds its slot number, or -1.
    juce::Array<int> getSampleRows (int ch) const
    {
        juce::Array<int> rows;
        rows.add (-1);
        for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
            if (getBankSample (ch, sl) != nullptr)
                rows.add (sl);
        return rows;
    }

    juce::StringArray getSampleNames (int ch) const
    {
        juce::StringArray names;
        names.add ("Built-in");
        for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
        {
            auto* s = getBankSample (ch, sl);
            if (s != nullptr)
                names.add (juce::String (sl + 1) + ": " + s->name);
        }
        return names;
    }

    int getSampleRowForActive (int ch) const
    {
        return getSampleRows (ch).indexOf (getActiveSample (ch));
    }

    juce::String getSampleSlotName (int ch, int slot) const
    {
        auto* s = getBankSample (ch, slot);
        return s != nullptr ? s->name : juce::String();
    }

    bool hasSample (int ch, int slot) const
    {
        return getBankSample (ch, slot) != nullptr;
    }

    // Click a filled box on the Samples page: the sound plays once.
    // The request crosses to the audio thread; the voice starts on
    // the next block, even while the transport is stopped.
    void triggerPreview (int ch, int slot)
    {
        if (ch < 0 || ch >= kNumChannels || slot < 0 || slot >= kMaxSamplesPerChannel)
            return;
        if (getBankSample (ch, slot) == nullptr)
            return;
        previewRequest.store (ch * kMaxSamplesPerChannel + slot);
    }

    const StoredSample* getBankSample (int ch, int slot) const
    {
        if (ch < 0 || ch >= kNumChannels || slot < 0 || slot >= kMaxSamplesPerChannel)
            return nullptr;
        return bank[ch][slot].load (std::memory_order_acquire);
    }

    // v14: the 808 lane's own sample. Drop a WAV on the 808 strip
    // and the lane plays it, pitched per note, instead of the
    // built-in synth. One slot only — a new drop replaces it.
    std::atomic<StoredSample*> sample808 { nullptr };
    juce::String name808;

    bool load808SampleFromFile (const juce::File& file)
    {
        auto* s = decodeSampleFile (file);
        if (s == nullptr)
            return false;
        name808 = s->name;
        retire (sample808.exchange (s, std::memory_order_acq_rel));
        return true;
    }

    void clear808Sample()
    {
        retire (sample808.exchange (nullptr, std::memory_order_acq_rel));
        name808.clear();
    }

    bool has808Sample() const
    {
        return sample808.load (std::memory_order_acquire) != nullptr;
    }

    const StoredSample* get808Sample() const
    {
        return sample808.load (std::memory_order_acquire);
    }

    juce::String get808SampleName() const { return name808; }

    // A replaced sample stays alive 40 s so any voice still playing
    // it finishes first (max sample 30 s). The editor timer calls
    // reclaimRetiredSamples; the destructor frees what is left.
    void retire (StoredSample* old)
    {
        if (old != nullptr)
            retired.push_back ({ old, juce::Time::getCurrentTime().toMilliseconds() });
    }

    void reclaimRetiredSamples()
    {
        juce::int64 now = juce::Time::getCurrentTime().toMilliseconds();
        for (int i = (int) retired.size() - 1; i >= 0; --i)
        {
            if (now - retired[i].second > 40000)
            {
                delete retired[i].first;
                retired.erase (retired.begin() + i);
            }
        }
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

    // v14: autoplay — the slots play in order A-F while PLAY runs.
    bool getAutoplay() const
    {
        return autoplayParam != nullptr && autoplayParam->load() > 0.5f;
    }

    // v7: SYNC choice index — 0 Beat, 1 = 1 Bar, 2 = 2 Bars, 3 = 4 Bars.
    int getQuantIndex() const
    {
        return quantParam != nullptr ? (int) quantParam->load() : 1;
    }

    bool isChannelMuted (int ch) const
    {
        return ch >= 0 && ch < kNumChannels
            && muteParam[ch] != nullptr && muteParam[ch]->load() > 0.5f;
    }

    // v11: build a 6-bar MIDI file, one bar per slot in order A-F.
    // 32 steps = 16th notes, notes 36..43 (C1..G1), velocity from
    // the step velocity, ~90% step length. Muted channels are left
    // out. Tempo comes from the BPM parameter. The current slot
    // exports the live pattern (its stored copy only updates on a
    // slot switch); the other slots export their stored patterns.
    juce::MidiFile buildPatternMidiFile() const
    {
        juce::MidiMessageSequence seq;
        double bpm = getBpmValue();
        if (bpm <= 0.0) bpm = 140.0;
        seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / bpm)), 0.0);

        const int ticksPerQuarter = 960;
        const int ticksPerStep = ticksPerQuarter / 4;
        const int noteLength = (int) (ticksPerStep * 0.9);
        const int ticksPerBar = kNumSteps * ticksPerStep;

        for (int sl = 0; sl < kNumSlots; ++sl)
        {
            double barStart = (double) (sl * ticksPerBar);
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                if (isChannelMuted (ch)) continue;
                for (int s = 0; s < kNumSteps; ++s)
                {
                    bool on;
                    float vel;
                    if (sl == currentSlot)
                    {
                        on = pattern[ch][s];
                        vel = getStepVelocity (ch, s);
                    }
                    else
                    {
                        on = slotPatterns[sl][ch][s];
                        vel = slotVelocities[sl][ch][s];
                    }
                    if (! on) continue;
                    double onTicks = barStart + (double) (s * ticksPerStep);
                    auto v = (juce::uint8) juce::jlimit (1, 127,
                        (int) std::round (vel * 127.0f));
                    seq.addEvent (juce::MidiMessage::noteOn (1, 36 + ch, v), onTicks);
                    seq.addEvent (juce::MidiMessage::noteOff (1, 36 + ch), onTicks + noteLength);
                }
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
                     .getChildFile ("trapbox-pattern.mid");
        f.deleteFile(); // the stream appends if the file exists — start clean
        if (auto stream = f.createOutputStream())
            buildPatternMidiFile().writeTo (*stream);
        return f;
    }

    // v13: the 808 lane as a one-bar MIDI file. Notes carry pitch; a
    // glide writes pitch bend on the target note (it starts bent to
    // the old pitch and ramps to its own pitch over the handle depth),
    // with an RPN bend range of 12 semitones. The lane is mono, so
    // bends never overlap. Only the live pattern exports (current slot).
    juce::MidiFile build808MidiFile() const
    {
        juce::MidiFile file;
        const int ticksPerQuarter = 960;
        const int ticksPerStep = ticksPerQuarter / 4;
        juce::MidiMessageSequence seq;
        double bpm = getBpmValue();
        if (bpm <= 0.0) bpm = 140.0;
        seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / bpm)), 0.0);
        // RPN 0,0 = pitch bend range, 12 semitones.
        seq.addEvent (juce::MidiMessage::controllerEvent (1, 101, 0), 0.0);
        seq.addEvent (juce::MidiMessage::controllerEvent (1, 100, 0), 0.0);
        seq.addEvent (juce::MidiMessage::controllerEvent (1, 6, 12), 0.0);
        seq.addEvent (juce::MidiMessage::controllerEvent (1, 38, 0), 0.0);
        seq.addEvent (juce::MidiMessage::controllerEvent (1, 101, 127), 0.0);
        seq.addEvent (juce::MidiMessage::controllerEvent (1, 100, 127), 0.0);

        for (int s = 0; s < kNumSteps; ++s)
        {
            const Note808& n = note808[s];
            if (! n.on) continue;
            double onTicks = (double) (s * ticksPerStep);
            // The previous note that glides into this one (if any):
            // the nearest earlier note whose handle reaches this step.
            int prev = -1;
            double glideTicks = 0.0;
            for (int p = s - 1; p >= 0; --p)
            {
                if (! note808[p].on) continue;
                if ((double) p + (double) note808[p].lengthSteps > (double) s)
                {
                    prev = p;
                    glideTicks = ((double) p + (double) note808[p].lengthSteps
                                  - (double) s) * (double) ticksPerStep;
                }
                break; // only the nearest earlier note can glide in
            }
            if (prev >= 0)
            {
                int semi = n.midi - note808[prev].midi;
                int bend = juce::jlimit (-8192, 8191,
                    (int) std::round ((double) -semi / 12.0 * 8192.0));
                seq.addEvent (juce::MidiMessage::pitchWheel (1, 8192 + bend), onTicks);
                seq.addEvent (juce::MidiMessage::pitchWheel (1, 8192),
                              onTicks + juce::jmax (1.0, glideTicks));
            }
            // Dive: bend from (pitch + dive) down to the pitch over
            // the dive time. A glide landing skips the dive (the pitch
            // is already sliding).
            if (prev < 0 && n.dive != 0)
            {
                int bend = juce::jlimit (-8192, 8191,
                    (int) std::round ((double) n.dive / 12.0 * 8192.0));
                seq.addEvent (juce::MidiMessage::pitchWheel (1, 8192 + bend), onTicks);
                double diveTicks = (double) n.diveTimeMs / 1000.0
                    * (bpm / 60.0) * (double) ticksPerQuarter;
                seq.addEvent (juce::MidiMessage::pitchWheel (1, 8192),
                              onTicks + juce::jmax (1.0, diveTicks));
            }
            seq.addEvent (juce::MidiMessage::noteOn (1, n.midi, (juce::uint8) 100), onTicks);
            // The note ends where the next note starts (mono), or at
            // its length if no note follows in reach.
            double offTicks = onTicks + (double) ticksPerStep * 0.9;
            if (n.lengthSteps < 0.999f)
            {
                offTicks = onTicks + (double) ticksPerStep * (double) n.lengthSteps;
            }
            else
            {
                int next = -1;
                for (int t = s + 1; t < kNumSteps; ++t)
                    if (note808[t].on) { next = t; break; }
                if (next >= 0
                    && (double) next <= (double) s + (double) n.lengthSteps)
                    offTicks = (double) (next * ticksPerStep);
                else if (n.lengthSteps > 1.001f)
                    offTicks = onTicks + (double) ticksPerStep * (double) n.lengthSteps;
            }
            seq.addEvent (juce::MidiMessage::noteOff (1, n.midi), offTicks);
        }
        seq.updateMatchedPairs();
        file.setTicksPerQuarterNote (ticksPerQuarter);
        file.addTrack (seq);
        return file;
    }

    juce::File write808MidiFile() const
    {
        auto f = juce::File::getSpecialLocation (juce::File::tempDirectory)
                     .getChildFile ("trapbox-808.mid");
        f.deleteFile(); // the stream appends if the file exists — start clean
        if (auto stream = f.createOutputStream())
            build808MidiFile().writeTo (*stream);
        return f;
    }

    bool pattern[kNumChannels][kNumSteps] = {};
    bool slotPatterns[kNumSlots][kNumChannels][kNumSteps] = {};
    // v8: per-step velocity, 0.05..1.0 (1.0 = full hit). Lives with the
    // pattern: the live view, one copy per slot, one per custom preset.
    float velocity[kNumChannels][kNumSteps] = {};
    float slotVelocities[kNumSlots][kNumChannels][kNumSteps] = {};
    int currentSlot = 0;

    // ---- v13 808 lane (live view + one copy per slot, like patterns) ----
    Note808 note808[kNumSteps] = {};
    Note808 slot808[kNumSlots][kNumSteps] = {};
    int scaleRoot = 0;      // 0 = C
    int scaleType = 1;      // 0 major, 1 minor (default C minor)
    int octaveView = 2;     // which octave the strip shows (MIDI 36..47 at 2)
    // v13 step splits (drums): 0 = 1/16 whole, 1 = 32nd, 2 = 1/8 trip,
    // 3 = 1/16 trip. Lives with the pattern, one copy per slot.
    int drumSplit[kNumChannels][kNumSteps] = {};
    int slotDrumSplit[kNumSlots][kNumChannels][kNumSteps] = {};
    // v13 channel reorder: display order only — the drum sound, MIDI
    // note and bus stay with the channel.
    int channelOrder[kNumChannels] = { 0, 1, 2, 3, 4, 5, 6, 7 };

    void set808Note (int step, const Note808& n)
    {
        if (step >= 0 && step < kNumSteps)
            note808[step] = n;
    }

    // v14: click a note in the strip and it plays once (item 8).
    void audition808Note (const Note808& n);

    const Note808& get808Note (int step) const
    {
        static Note808 empty;
        if (step < 0 || step >= kNumSteps) return empty;
        return note808[step];
    }

    void clear808Note (int step)
    {
        if (step >= 0 && step < kNumSteps)
            note808[step] = Note808();
    }

    bool is808NoteInScale (int midi) const
    {
        return noteInScale (midi, scaleRoot, scaleType);
    }

    int snap808ToScale (int midi) const
    {
        return snapNoteToScale (midi, scaleRoot, scaleType);
    }

    bool note808InScale (int midi) const
    {
        return noteInScale (midi, scaleRoot, scaleType);
    }

    // The scale's semitone offsets from its root, low to high.
    std::vector<int> get808ScaleIntervals() const
    {
        static const int major[7] = { 0, 2, 4, 5, 7, 9, 11 };
        static const int minor[7] = { 0, 2, 3, 5, 7, 8, 10 };
        const int* src = (scaleType == 0) ? major : minor;
        return std::vector<int> (src, src + 7);
    }

    int get808ScaleRoot() const { return scaleRoot; }
    int get808ScaleType() const { return scaleType; }
    void set808Scale (int root, int type)
    {
        scaleRoot = juce::jlimit (0, 11, root);
        scaleType = juce::jlimit (0, 1, type);
    }

    int get808OctaveView() const { return octaveView; }
    void set808OctaveView (int v) { octaveView = juce::jlimit (0, 8, v); }

    juce::AudioProcessorValueTreeState& getApvts() { return apvts; }

    bool getMixFxBypass() const { return isMixFxBypassed(); }
    void setMixFxBypass (bool on)
    {
        if (auto* p = apvts.getParameter ("fxbypass"))
            p->setValueNotifyingHost (on ? 1.0f : 0.0f);
    }

    void setDrumSplit (int ch, int step, int split)
    {
        if (ch >= 0 && ch < kNumChannels && step >= 0 && step < kNumSteps)
            drumSplit[ch][step] = juce::jlimit (0, 3, split);
    }

    int getDrumSplit (int ch, int step) const
    {
        if (ch < 0 || ch >= kNumChannels || step < 0 || step >= kNumSteps)
            return 0;
        return drumSplit[ch][step];
    }

    // v13 Mix FX: the master bypass kills the per-part FX and the Mix
    // tanh, so off means fully dry.
    bool isMixFxBypassed() const
    {
        return fxBypassParam != nullptr && fxBypassParam->load() > 0.5f;
    }

    // v13: build the 808 lane as a one-bar MIDI file (notes with pitch,
    // pitch bend for glides, RPN bend range 12 semitones). Defined
    // inline above, so no second declaration here.
    int presetIndex[kNumChannels] = {};
    // v7 custom presets per channel + the next Custom N number.
    std::vector<CustomPreset> customPatterns[kNumChannels];
    int nextCustomNumber[kNumChannels] = {};
    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "playing", 1 }, "Playing", false));
        // v14: autoplay — when on, the slots play in order A-F, each
        // pattern plays through, then the next slot starts.
        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "autoplay", 1 }, "Autoplay", false));
        // v7: how long PLAY waits for — Beat, 1 Bar, 2 Bars, 4 Bars.
        // Default 1 Bar: PLAY starts step 1 on the next downbeat.
        layout.add (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID { "quant", 1 }, "Sync",
            juce::StringArray { "Beat", "1 Bar", "2 Bars", "4 Bars" }, 1));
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
            // v8: output bus for the drum — the names match Studio One's
            // output list (Stereo 1 = Mix, Stereo 2 = Kick, and so on).
            // Default: the drum's own bus.
            juce::StringArray outNames;
            for (int i = 0; i < kNumChannels + 1; ++i)
                outNames.add (kOutputNames[i]);
            layout.add (std::make_unique<juce::AudioParameterChoice> (
                juce::ParameterID { "out" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " Out", outNames, ch + 1));
        }

        // v13 Mix FX: per-part EQ (LP + HP cutoff) and comp (threshold
        // + ratio), plus the master bypass. The names avoid "eq0" — the
        // v9 test asserts that parameter is gone. Defaults are wide
        // open / no comp, so a fresh session sounds like v11.
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "fxlp" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " LP",
                juce::NormalisableRange<float> (200.0f, 18000.0f, 1.0f), 18000.0f));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "fxhp" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " HP",
                juce::NormalisableRange<float> (20.0f, 1000.0f, 1.0f), 20.0f));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "fxthr" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " Thr",
                juce::NormalisableRange<float> (-40.0f, 0.0f, 0.5f), 0.0f));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { "fxrat" + juce::String (ch), 1 },
                juce::String (kChannelNames[ch]) + " Ratio",
                juce::NormalisableRange<float> (1.0f, 10.0f, 0.1f), 1.0f));
        }
        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "fxbypass", 1 }, "Mix FX Bypass", false));

        return layout;
    }

    void triggerVoice (int ch, float vel)
    {
        if (ch == 3) voices[4].active = false; // closed hat chokes open hat
        auto& v = voices[ch];
        v.active = true;
        v.t = 0.0;
        v.samplePos = 0.0;
        v.phase = 0.0;
        v.velocity = vel;
        v.lpState = 0.0f;
        v.hpState = 0.0f;
        v.hpPrev = 0.0f;
        // v7: capture the channel's current sound now, so a sample
        // picked mid-hit never swaps the sound under a playing voice.
        int act = activeSample[ch].load();
        v.sample = (act >= 0) ? getBankSample (ch, act) : nullptr;
        v.sampleRateUsed = (v.sample != nullptr) ? v.sample->sampleRate : sampleRates[ch];
    }

    float renderVoice (int ch, DrumVoice& v);
    float renderSample (int ch, DrumVoice& v);
    void loadSamples();

    std::atomic<float>* bpmParam = nullptr;
    std::atomic<float>* masterParam = nullptr;
    std::atomic<float>* playingParam = nullptr;
    std::atomic<float>* quantParam = nullptr;
    std::atomic<float>* autoplayParam = nullptr;
    std::atomic<float>* volParam[kNumChannels] = {};
    std::atomic<float>* muteParam[kNumChannels] = {};
    std::atomic<float>* outParam[kNumChannels] = {};

    DrumVoice voices[kNumChannels];
    // v13 808 lane: one mono voice, pending sub-note triggers, and
    // the handle cover (in step units) that overrides split sub-notes.
    Voice808 voice808;
    // v14: the audition voice — click a note and it plays once here,
    // so the pattern's 808 voice keeps playing. It rings at most
    // one second (see maxRingSeconds).
    Voice808 audition808;
    Pending808 pending808[8];
    PendingDrum pendingDrum[8];
    double handleCoverUntilStep = -1.0;
    // v13 Mix FX state per channel (filters + comp envelope).
    float fxLpState[kNumChannels] = {};
    float fxHpState[kNumChannels] = {};
    float fxHpPrev[kNumChannels] = {};
    float fxCompEnv[kNumChannels] = {};
    std::atomic<float>* fxLpParam[kNumChannels] = {};
    std::atomic<float>* fxHpParam[kNumChannels] = {};
    std::atomic<float>* fxThrParam[kNumChannels] = {};
    std::atomic<float>* fxRatParam[kNumChannels] = {};
    std::atomic<float>* fxBypassParam = nullptr;

    // v13: queue the triggers for one step (drums + 808, splits and
    // start trim included). Called on every step advance, on pattern
    // start, and on pause-resume resync.
    void triggerStepNotes (int step, double samplesPerStep);
    void trigger808Note (const Note808& n, int step, bool glide, double glideSamples,
                         double samplesPerStep);
    // v14: one voice, one trigger — the fade-or-start decision lives
    // here so the sequencer voice and the audition voice share it.
    void trigger808Voice (Voice808& v, const Note808& n, bool glide,
                          double glideSamples, double samplesPerStep);
    void start808Note (Voice808& v, const Note808& n, bool glide,
                       double glideSamples, double samplesPerStep);
    float render808();
    float render808 (Voice808& v);
    float render808Output (Voice808& v);
    float applyMixFx (int ch, float v, float lpCoef, float hpCoef,
                      float thrDb, float ratio);
    // Embedded 808 kit (one fixed WAV per channel, BinaryData). Empty buffer
    // = sample missing -> renderVoice falls back to synthesis.
    std::array<juce::AudioBuffer<float>, kNumChannels> sampleBuffers;
    std::array<double, kNumChannels> sampleRates = {};
    // v7 sample bank: one stored sample per slot, swapped atomically.
    // The audio thread only reads; the message thread only swaps.
    std::atomic<StoredSample*> bank[kNumChannels][kMaxSamplesPerChannel];
    std::atomic<int> activeSample[kNumChannels]; // -1 = built-in kit
    std::vector<std::pair<StoredSample*, juce::int64>> retired;
    // Preview voice: click a filled box, the sound plays once.
    struct PreviewVoice
    {
        bool active = false;
        const StoredSample* sample = nullptr;
        double pos = 0.0;
        double sr = 44100.0;
    };
    PreviewVoice previewVoice;
    std::atomic<int> previewRequest { -1 }; // ch * 16 + slot, or -1
    bool samplesLoaded = false;
    double sampleRateHz = 44100.0;
    double samplesToNextStep = 0.0;
    int currentStep = 0;
    bool wasPlaying = false;

    // v6 quantized start: PLAY arms, then the pattern starts on the
    // next DAW boundary. pendingStart = PLAY on, DAW stopped, wait
    // for the transport. waitingForBeat = DAW playing, count down
    // to the next boundary (waitTargetBeat, in ppq quarter notes).
    // v7: transportFrozen = Studio One paused/stopped mid-pattern;
    // the step freezes until the transport plays again.
    bool pendingStart = false;
    bool waitingForBeat = false;
    bool transportFrozen = false;
    bool wasHostPlaying = false;
    // v9 (Slots model): a slot note queued by triggerSlot, applied in
    // startPatternNow (or on pause resume), so the new slot starts
    // at step 1. -1 = none queued.
    int pendingSlot = -1;
    // v11: MIDI gate — slot notes held, in press order. The active
    // slot follows the top of the stack; an empty stack stops the
    // pattern. Only processBlock touches this (audio thread only).
    int heldSlots[kNumSlots] = {};
    int numHeldSlots = 0;
    // v11: mute rising edge per channel, so mute cuts a ringing
    // voice once, the moment it turns on.
    bool wasMuted[kNumChannels] = {};
    double waitTargetBeat = 0.0;
    double samplesUntilBeat = 0.0;
    std::atomic<bool> waitingFlag { false };

    // Start step 1 at once: step 0 sounds now, step 1 follows after
    // one 16th. Shared by the immediate-start path and the moment
    // a quantized wait expires.
    void startPatternNow (double samplesPerStep)
    {
        // v9: a queued slot note switches the slot here, so the new
        // pattern starts at step 1.
        if (pendingSlot >= 0)
        {
            selectSlot (pendingSlot);
            pendingSlot = -1;
        }
        currentStep = 0;
        samplesToNextStep = samplesPerStep;
        pendingStart = false;
        waitingForBeat = false;
        transportFrozen = false;
        waitingFlag.store (false);
        // v13: a fresh start clears the 808 handle cover and any
        // queued split / trim triggers from the old run.
        handleCoverUntilStep = -1.0;
        for (auto& p : pendingDrum) p.active = false;
        for (auto& p : pending808) p.active = false;
        triggerStepNotes (0, samplesPerStep);
    }

    // v7: SYNC spacing in quarter notes — Beat 1, 1 Bar 4, 2 Bars 8,
    // 4 Bars 16. A bar is 4 quarter notes (4/4).
    double quantBeats() const
    {
        switch (getQuantIndex())
        {
            case 0:  return 1.0;
            case 2:  return 8.0;
            case 3:  return 16.0;
            default: return 4.0;
        }
    }

    // Arm a quantized wait for the next SYNC boundary after ppq.
    // Returns true when the wait starts; false when ppq sits on a
    // boundary already (caller starts at once instead).
    bool armWaitForNextBoundary (double ppq, double bpm)
    {
        double spacing = quantBeats();
        double nextBeat = std::ceil (ppq / spacing - 1e-4) * spacing;
        if (nextBeat <= ppq + 1e-4)
            return false;
        waitTargetBeat = nextBeat;
        samplesUntilBeat = (nextBeat - ppq) * (60.0 / bpm) * sampleRateHz;
        waitingForBeat = true;
        pendingStart = false;
        waitingFlag.store (true);
        return true;
    }

    // v7 pause fix: pick up at the step that matches the DAW
    // playhead. step = floor(ppq * 4) % 32 (16ths in 4/4). If ppq
    // sits on a 16th boundary, that step sounds now; otherwise the
    // step already sounded before the pause, so wait for the next
    // 16th boundary without retriggering it.
    void resyncToPlayhead (double ppq, double bpm)
    {
        // v9: a slot note queued during the pause switches here.
        if (pendingSlot >= 0)
        {
            selectSlot (pendingSlot);
            pendingSlot = -1;
        }
        double steps = ppq * 4.0;
        double fl = std::floor (steps + 1e-4);
        int step = (int) fl % kNumSteps;
        if (step < 0) step += kNumSteps;
        currentStep = step;
        double frac = steps - fl;
        double samplesPerStep = (60.0 / bpm / 4.0) * sampleRateHz;
        pendingStart = false;
        waitingForBeat = false;
        transportFrozen = false;
        waitingFlag.store (false);
        if (frac < 1e-3)
        {
            samplesToNextStep = samplesPerStep;
            triggerStepNotes (currentStep, samplesPerStep);
        }
        else
        {
            samplesToNextStep = (1.0 - frac) * samplesPerStep;
        }
    }

    float hpSnare = 0.0f, lpSnare = 0.0f;
    float hpClap = 0.0f, lpClap = 0.0f;
    float hpHat = 0.0f, hpRim = 0.0f, hpCrash = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrapboxProcessor)
};

// ---- Sound synthesis: one sample of one voice. ----
float TrapboxProcessor::renderVoice (int ch, DrumVoice& v)
{
    // Real sample first; synthesis is only the fallback if a sample is missing.
    // v7: a picked stored sample counts as a real sample too.
    if (v.sample != nullptr || sampleBuffers[ch].getNumSamples() > 0)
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
float TrapboxProcessor::renderSample (int ch, DrumVoice& v)
{
    // v7: a voice plays the stored sample captured at trigger time,
    // or the built-in kit sample when none is picked for the channel.
    const juce::AudioBuffer<float>* buf = nullptr;
    double sr = 44100.0;
    if (v.sample != nullptr && ! v.sample->isEmpty())
    {
        buf = &v.sample->buffer;
        sr = v.sample->sampleRate;
    }
    else
    {
        buf = &sampleBuffers[ch];
        sr = sampleRates[ch];
    }
    const int numSamples = buf->getNumSamples();
    if (numSamples <= 0)
    {
        v.active = false;
        return 0.0f;
    }

    const double inc = (sr > 0.0 ? sr : 44100.0) / sampleRateHz;
    const int pos = (int) v.samplePos;
    const float frac = (float) (v.samplePos - pos);

    auto sampleAt = [buf] (int p)
    {
        if (p < 0 || p >= buf->getNumSamples()) return 0.0f;
        float s = 0.0f;
        for (int c = 0; c < buf->getNumChannels(); ++c)
            s += buf->getSample (c, p);
        return s / (float) juce::jmax (1, buf->getNumChannels());
    };

    float out = sampleAt (pos) + frac * (sampleAt (pos + 1) - sampleAt (pos));
    v.samplePos += inc;
    if (v.samplePos >= numSamples)
        v.active = false;
    return out * v.velocity;
}

void TrapboxProcessor::loadSamples()
{
    if (samplesLoaded) return;
    samplesLoaded = true;

    // One fixed kit, embedded via BinaryData. No switching in v3.
    static const struct { const void* data; int size; } defs[kNumChannels] =
    {
        { TrapboxSamples::kick_wav,       TrapboxSamples::kick_wavSize },
        { TrapboxSamples::snare_wav,      TrapboxSamples::snare_wavSize },
        { TrapboxSamples::clap_wav,       TrapboxSamples::clap_wavSize },
        { TrapboxSamples::hat_closed_wav, TrapboxSamples::hat_closed_wavSize },
        { TrapboxSamples::hat_open_wav,   TrapboxSamples::hat_open_wavSize },
        { TrapboxSamples::tom_wav,        TrapboxSamples::tom_wavSize },
        { TrapboxSamples::rim_wav,        TrapboxSamples::rim_wavSize },
        { TrapboxSamples::crash_wav,      TrapboxSamples::crash_wavSize },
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

// ---- v13 808 lane + splits ----

static double midiToFreq (int midi)
{
    return 440.0 * std::pow (2.0, (double) (midi - 69) / 12.0);
}

void TrapboxProcessor::trigger808Note (const Note808& n, int /*step*/,
                                       bool glide, double glideSamples,
                                       double samplesPerStep)
{
    trigger808Voice (voice808, n, glide, glideSamples, samplesPerStep);
}

// v14: the fade-or-start decision, shared by the sequencer voice and
// the audition voice. A retrigger fades the ringing note out fast
// (6 ms) and starts the new note when the fade ends, so a note
// change never cuts the waveform. A glide never fades — the pitch
// ramps from where it is.
void TrapboxProcessor::trigger808Voice (Voice808& v, const Note808& n, bool glide,
                                        double glideSamples, double samplesPerStep)
{
    bool doGlide = glide && v.active;
    if (! doGlide && v.active && v.env > 0.02 && v.envStage != 4)
    {
        v.fadeTotal = juce::jmax (1.0, 0.006 * sampleRateHz);
        v.fadeRemaining = v.fadeTotal;
        v.fadeStartEnv = v.env;
        v.envStage = 4;
        v.hasPendingNote = true;
        v.pendingNote = n;
        v.pendingSamplesPerStep = samplesPerStep;
        return;
    }
    start808Note (v, n, glide, glideSamples, samplesPerStep);
}

// v14: click a note in the 808 strip and it plays once, on the
// audition voice — the pattern's 808 voice keeps playing. A note
// that rings to the next note has no end here, so the audition
// plays one second, then releases.
void TrapboxProcessor::audition808Note (const Note808& n)
{
    audition808.maxRingSeconds = 1.0;
    Note808 a = n;
    a.on = true;
    double samplesPerStep = (60.0 / getBpmValue() / 4.0) * sampleRateHz;
    trigger808Voice (audition808, a, false, 0.0, samplesPerStep);
}

void TrapboxProcessor::start808Note (Voice808& v, const Note808& n,
                                     bool glide, double glideSamples,
                                     double samplesPerStep)
{
    double freq = midiToFreq (n.midi);
    double stepDur = samplesPerStep;
    double endAt = -1.0;
    if (n.lengthSteps < 0.999f || n.lengthSteps > 1.001f)
        endAt = (double) n.lengthSteps * stepDur;

    bool doGlide = glide && v.active;
    if (doGlide)
    {
        // Glide: no new attack — the pitch ramps from where it is.
        // The dive does not apply to a glide landing. A glide that
        // lands mid-fade cancels the fade (the pitch takes over).
        if (v.envStage == 4)
        {
            v.envStage = 2;
            v.hasPendingNote = false;
            v.fadeRemaining = 0.0;
        }
        v.glideStartFreq = v.freq;
        v.glideTargetFreq = freq;
        v.glideTotal = juce::jmax (1.0, glideSamples);
        v.glideRemaining = v.glideTotal;
        v.diveRemaining = 0.0;
        v.noteFreq = freq;
        v.curMidi = n.midi;
        v.attack = n.attack; v.decay = n.decay;
        v.sustain = n.sustain; v.release = n.release;
        v.endAtSamples = endAt;
        v.samplesSinceTrigger = 0.0;
        return;
    }

    v.active = true;
    v.phase = 0.0;
    v.t = 0.0;
    v.samplesSinceTrigger = 0.0;
    v.env = 0.0;
    v.envStage = 0;
    v.attack = n.attack; v.decay = n.decay;
    v.sustain = n.sustain; v.release = n.release;
    v.curMidi = n.midi;
    v.velocity = 1.0f;
    v.noteFreq = freq;
    v.glideRemaining = 0.0;
    v.endAtSamples = endAt;
    v.hasPendingNote = false;
    v.fadeRemaining = 0.0;
    // v14: capture the 808 sample at trigger time — a sample picked
    // mid-note never swaps the sound under a playing voice.
    v.sample = get808Sample();
    v.samplePos = 0.0;
    // Dive: the note starts sharp and settles to its pitch.
    // v14: the Dives toggle is gone — the dive applies whenever the
    // note's left handle set one.
    if (n.dive != 0)
    {
        v.diveStartFreq = freq * std::pow (2.0, (double) n.dive / 12.0);
        v.diveTotal = juce::jmax (1.0, (double) n.diveTimeMs / 1000.0 * sampleRateHz);
        v.diveRemaining = v.diveTotal;
        v.freq = v.diveStartFreq;
    }
    else
    {
        v.diveRemaining = 0.0;
        v.freq = freq;
    }
}

float TrapboxProcessor::render808()
{
    return render808 (voice808);
}

float TrapboxProcessor::render808 (Voice808& v)
{
    if (! v.active) return 0.0f;
    const double dt = 1.0 / sampleRateHz;
    v.t += dt;
    v.samplesSinceTrigger += 1.0;

    // v14: retrigger fade — the old note fades out fast, then the
    // pending note starts. The fade drives the envelope directly, so
    // the waveform never jumps.
    if (v.envStage == 4)
    {
        v.fadeRemaining -= 1.0;
        v.env = v.fadeStartEnv * juce::jmax (0.0, v.fadeRemaining / v.fadeTotal);
        if (v.fadeRemaining <= 0.0)
        {
            v.env = 0.0;
            if (v.hasPendingNote)
            {
                Note808 pn = v.pendingNote;
                double psp = v.pendingSamplesPerStep;
                v.hasPendingNote = false;
                start808Note (v, pn, false, 0.0, psp);
                // Fall through and render the new note's first sample.
            }
            else
            {
                v.active = false;
                return 0.0f;
            }
        }
        else
        {
            // Still fading: render the old note's tail at the fading
            // envelope. The ADSR and the cutoff stay out of it.
            return render808Output (v);
        }
    }

    // Frequency: the dive settles first, then a glide (never both).
    if (v.diveRemaining > 0.0)
    {
        v.diveRemaining -= 1.0;
        double frac = 1.0 - juce::jlimit (0.0, 1.0, v.diveRemaining / v.diveTotal);
        v.freq = v.diveStartFreq + (v.noteFreq - v.diveStartFreq) * frac;
        if (v.diveRemaining <= 0.0) v.freq = v.noteFreq;
    }
    else if (v.glideRemaining > 0.0)
    {
        v.glideRemaining -= 1.0;
        double frac = 1.0 - juce::jlimit (0.0, 1.0, v.glideRemaining / v.glideTotal);
        v.freq = v.glideStartFreq + (v.glideTargetFreq - v.glideStartFreq) * frac;
        if (v.glideRemaining <= 0.0)
        {
            v.freq = v.glideTargetFreq;
            v.noteFreq = v.glideTargetFreq;
        }
    }

    // ADSR envelope.
    if (v.envStage == 0) // attack
    {
        double a = juce::jmax (0.001, (double) v.attack);
        v.env += dt / a;
        if (v.env >= 1.0) { v.env = 1.0; v.envStage = 1; }
    }
    else if (v.envStage == 1) // decay
    {
        double d = juce::jmax (0.001, (double) v.decay);
        v.env += ((double) v.sustain - v.env) * (dt / d);
        if (std::abs (v.env - (double) v.sustain) < 0.005)
        {
            v.env = v.sustain;
            v.envStage = 2;
        }
    }
    else if (v.envStage == 3) // release
    {
        double r = juce::jmax (0.001, (double) v.release);
        v.env -= v.releaseEnv * (dt / r);
        if (v.env <= 0.0) { v.env = 0.0; v.active = false; return 0.0f; }
    }

    // Cutoff: the note ends at its length (release from there).
    if (v.endAtSamples > 0.0 && v.samplesSinceTrigger >= v.endAtSamples
        && v.envStage != 3)
    {
        v.envStage = 3;
        v.releaseEnv = juce::jmax (0.001, v.env);
    }

    // v14: the audition voice rings at most one second.
    if (v.maxRingSeconds > 0.0 && v.t > v.maxRingSeconds
        && v.envStage != 3 && v.envStage != 4)
    {
        v.envStage = 3;
        v.releaseEnv = juce::jmax (0.001, v.env);
    }

    float out = render808Output (v);
    // Safety: a voice with no end and no next note rings; cap at 4 s.
    // v14: release from here instead of cutting — the cap never clicks.
    if (v.t > 4.0 && v.envStage != 3 && v.envStage != 4)
    {
        v.envStage = 3;
        v.releaseEnv = juce::jmax (0.001, v.env);
        v.release = 0.15f;
    }
    return out;
}

// v14: one sample of the 808 voice — the loaded 808 sample, pitched
// per note, or the built-in synth when no sample is loaded. The
// frequency the voice already tracks sets the sample playback rate,
// so dives and glides bend the sample too.
float TrapboxProcessor::render808Output (Voice808& v)
{
    const double dt = 1.0 / sampleRateHz;
    const StoredSample* s = v.sample;
    if (s != nullptr && ! s->isEmpty())
    {
        const auto& buf = s->buffer;
        int numSamples = buf.getNumSamples();
        if (numSamples <= 0 || v.samplePos >= (double) numSamples)
        {
            // The sample ran out: release from here (the envelope
            // fades the tail instead of cutting it).
            if (v.envStage != 3)
            {
                v.envStage = 3;
                v.releaseEnv = juce::jmax (0.001, v.env);
                v.release = 0.05f;
            }
            return 0.0f;
        }
        double refFreq = midiToFreq (36); // the sample is tuned to C2
        double inc = (v.freq / refFreq)
                   * ((s->sampleRate > 0.0 ? s->sampleRate : 44100.0) / sampleRateHz);
        int pos = (int) v.samplePos;
        float frac = (float) (v.samplePos - (double) pos);
        auto at = [&buf] (int p)
        {
            if (p < 0 || p >= buf.getNumSamples()) return 0.0f;
            float x = 0.0f;
            for (int c = 0; c < buf.getNumChannels(); ++c)
                x += buf.getSample (c, p);
            return x / (float) juce::jmax (1, buf.getNumChannels());
        };
        float out = at (pos) + frac * (at (pos + 1) - at (pos));
        v.samplePos += inc;
        // A 5 ms fade at the sample's tail, so a short sample never
        // ends in a click.
        double tail = 0.005 * sampleRateHz;
        if (v.samplePos > (double) numSamples - tail)
            out *= (float) juce::jmax (0.0,
                ((double) numSamples - v.samplePos) / tail);
        return out * (float) v.env * v.velocity;
    }
    // Sine + a touch of 2nd harmonic, so the sub reads on small speakers.
    v.phase += juce::MathConstants<double>::twoPi * v.freq * dt;
    if (v.phase > juce::MathConstants<double>::twoPi)
        v.phase -= juce::MathConstants<double>::twoPi;
    float out = (float) (std::sin (v.phase) * 0.85 + std::sin (v.phase * 2.0) * 0.15);
    return out * (float) v.env * v.velocity;
}

// v13 Mix FX: per-part EQ (LP + HP) then comp. Coefs and comp
// settings are computed once per block by the caller.
float TrapboxProcessor::applyMixFx (int ch, float v, float lpCoef, float hpCoef,
                                    float thrDb, float ratio)
{
    if (lpCoef < 1.0f)
        v = onePoleLP (v, fxLpState[ch], lpCoef);
    if (hpCoef < 1.0f)
        v = onePoleHP (v, fxHpState[ch], fxHpPrev[ch], hpCoef);
    if (ratio > 1.01f && thrDb < -0.01f)
    {
        float a = std::abs (v);
        float& e = fxCompEnv[ch];
        double atk = 1.0 - std::exp (-1.0 / (0.003 * sampleRateHz));
        double rel = 1.0 - std::exp (-1.0 / (0.10 * sampleRateHz));
        e += (float) ((a > e ? atk : rel) * (a - e));
        float thrLin = std::pow (10.0f, thrDb / 20.0f);
        if (e > thrLin)
            v *= std::pow (thrLin / e, 1.0f - 1.0f / ratio);
    }
    return v;
}

void TrapboxProcessor::triggerStepNotes (int step, double samplesPerStep)
{
    // Drums: a split note fires sub-notes at even offsets in the step.
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        if (! pattern[ch][step]
            || (muteParam[ch] != nullptr && muteParam[ch]->load() > 0.5f))
            continue;
        int parts = splitPartCount (drumSplit[ch][step]);
        float vel = getStepVelocity (ch, step);
        for (int i = 0; i < parts; ++i)
        {
            double offset = (double) i / (double) parts * samplesPerStep;
            if (i == 0 && offset <= 0.0)
            {
                triggerVoice (ch, vel);
            }
            else
            {
                bool queued = false;
                for (auto& p : pendingDrum)
                {
                    if (! p.active)
                    {
                        p.active = true; p.samplesLeft = offset;
                        p.ch = ch; p.vel = vel; queued = true; break;
                    }
                }
                if (! queued)
                    triggerVoice (ch, vel);
            }
        }
    }

    // 808: the note fires its first sub-note at the start-trim offset.
    // Later sub-notes fire only where no earlier handle covers them —
    // the handle always wins over splits.
    const Note808& n = note808[step];
    if (! n.on)
        return;
    bool covered = handleCoverUntilStep > (double) step;
    double glideSamples = covered
        ? (handleCoverUntilStep - (double) step) * samplesPerStep : 0.0;
    int parts = splitPartCount (n.split);
    for (int i = 0; i < parts; ++i)
    {
        double pos = (double) step + (double) i / (double) parts;
        if (i > 0 && handleCoverUntilStep > pos)
            continue; // the handle overrides this split sub-note
        double offset = (double) n.startTrim * samplesPerStep
                      + (double) i / (double) parts * samplesPerStep;
        if (i == 0 && offset <= 0.0)
        {
            trigger808Note (n, step, covered, glideSamples, samplesPerStep);
        }
        else
        {
            bool queued = false;
            for (auto& p : pending808)
            {
                if (! p.active)
                {
                    p.active = true; p.samplesLeft = offset;
                    p.note = n; p.step = step;
                    p.glide = (i == 0) && covered;
                    p.glideSamples = (i == 0) ? glideSamples : 0.0;
                    queued = true; break;
                }
            }
            if (! queued)
                trigger808Note (n, step, (i == 0) && covered,
                                (i == 0) ? glideSamples : 0.0, samplesPerStep);
        }
    }
    // The new note's own handle sets the cover from here on.
    handleCoverUntilStep = (double) step + (double) n.lengthSteps;
}

// ---- Audio + sequencer. ----
void TrapboxProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    for (const auto meta : midi)
    {
        auto msg = meta.getMessage();
        if (msg.isNoteOn())
        {
            int note = msg.getNoteNumber();
            // v9: slots by pitch class, any octave. Any A key = slot A,
            // B = slot B, C = slot C, D = slot D, E = slot E, F = slot F.
            // G keys and all sharps/flats do nothing. No single-drum
            // MIDI notes exist in this version: the drums sound only as
            // part of the sequence. Slot notes switch even when the
            // editor is frozen, so an arrangement keeps working while
            // step edits stay protected.
            // v11: MIDI gate — the note joins the hold stack, and the
            // pattern plays while a slot note is held. (isNoteOff
            // below also catches note-on with velocity 0.)
            int slot = slotForPitchClass (note);
            if (slot >= 0)
            {
                pushHeldSlot (slot);
                triggerSlot (slot);
            }
        }
        else if (msg.isNoteOff())
        {
            // v11: MIDI gate — releasing a slot note stops the pattern
            // when nothing is held, or falls back to the most recently
            // pressed held note. Works while frozen: stopping is not
            // an edit.
            int slot = slotForPitchClass (msg.getNoteNumber());
            if (slot >= 0)
                releaseHeldSlot (slot);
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
        transportFrozen = false;
        waitingFlag.store (false);
        // v13: a stopped pattern never fires queued split / trim hits.
        for (auto& p : pendingDrum) p.active = false;
        for (auto& p : pending808) p.active = false;
        // v11: a slot switch queued before Stop never fires on the
        // next Play. (A switch queued during a transport pause is a
        // different path: it still fires on resume.)
        pendingSlot = -1;
    }
    else if (! wasPlaying)
    {
        // PLAY just pressed: start at once only on a SYNC boundary,
        // or with no DAW clock. Otherwise wait for the next boundary.
        if (! hasPlayhead || ! hasPpq)
            startPatternNow (samplesPerStep);
        else if (! hostPlaying)
        {
            pendingStart = true;
            waitingForBeat = false;
            waitingFlag.store (true);
        }
        else if (! armWaitForNextBoundary (ppq, bpm))
            startPatternNow (samplesPerStep);
    }
    else if (pendingStart)
    {
        // PLAY pressed while Studio One stopped: wait for transport,
        // then wait for the next SYNC boundary.
        if (! hasPlayhead || ! hasPpq)
            startPatternNow (samplesPerStep);
        else if (hostPlaying && ! armWaitForNextBoundary (ppq, bpm))
            startPatternNow (samplesPerStep);
    }
    else if (waitingForBeat && hasPlayhead && ! hostPlaying)
    {
        // Studio One stopped mid-wait: arm again, wait for transport.
        waitingForBeat = false;
        pendingStart = true;
    }
    else if (transportFrozen)
    {
        // v7 pause fix: frozen mid-pattern. Resume picks up at the
        // step that matches the DAW playhead. No ppq: just unfreeze
        // and keep the frozen step position on the internal clock.
        if (hasPlayhead && hostPlaying)
        {
            if (hasPpq)
                resyncToPlayhead (ppq, bpm);
            else
                transportFrozen = false;
        }
    }
    else if (hasPlayhead && wasHostPlaying && ! hostPlaying)
    {
        // Studio One paused or stopped mid-pattern: cut the voices
        // at once and freeze the step. The sample loop below stays
        // silent for the sequencer until the transport plays again.
        // Space bar stop and the transport pause button both report
        // isPlaying false — this one path covers both.
        for (int ch = 0; ch < kNumChannels; ++ch)
            voices[ch].active = false;
        // v14: the 808 releases instead of cutting — the pause never
        // clicks. The voices keep rendering below, so the fade sounds.
        if (voice808.active && voice808.env > 0.001)
        {
            voice808.envStage = 3;
            voice808.releaseEnv = juce::jmax (0.001, voice808.env);
            voice808.release = 0.08f;
        }
        else
        {
            voice808.active = false;
        }
        voice808.hasPendingNote = false;
        voice808.fadeRemaining = 0.0;
        for (auto& p : pendingDrum) p.active = false;
        for (auto& p : pending808) p.active = false;
        transportFrozen = true;
    }
    else if (pendingSlot >= 0 && ! waitingForBeat)
    {
        // v9: a slot note arrived while running — wait for the
        // next SYNC boundary, then start that slot at step 1.
        if (! hasPlayhead || ! hasPpq)
            startPatternNow (samplesPerStep);
        else if (hostPlaying && ! armWaitForNextBoundary (ppq, bpm))
            startPatternNow (samplesPerStep);
    }
    wasPlaying = playing;
    wasHostPlaying = hostPlaying;

    // v11: mute cuts a ringing voice at once, same as the
    // transport-stop path. Only the rising edge cuts — the voice
    // stays cut while muted, and unmuting never restores a tail
    // that already died. The preview voice is separate and keeps
    // sounding when its channel is muted.
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        bool muted = muteParam[ch] != nullptr && muteParam[ch]->load() > 0.5f;
        if (muted && ! wasMuted[ch])
            voices[ch].active = false;
        wasMuted[ch] = muted;
    }

    // v7 preview: a click on a filled sample box starts the sound once,
    // on the next block, even while the transport is stopped.
    int previewReq = previewRequest.exchange (-1);
    if (previewReq >= 0)
    {
        int pch = previewReq / kMaxSamplesPerChannel;
        int psl = previewReq % kMaxSamplesPerChannel;
        auto* s = getBankSample (pch, psl);
        if (s != nullptr && ! s->isEmpty())
        {
            previewVoice.active = true;
            previewVoice.sample = s;
            previewVoice.pos = 0.0;
            previewVoice.sr = s->sampleRate;
        }
    }

    // Preview plays raw (no mute, volume or EQ): it is an audition.
    auto renderPreview = [this] () -> float
    {
        if (! previewVoice.active || previewVoice.sample == nullptr)
            return 0.0f;
        const auto& pbuf = previewVoice.sample->buffer;
        int pnum = pbuf.getNumSamples();
        if (pnum <= 0)
        {
            previewVoice.active = false;
            return 0.0f;
        }
        double pinc = (previewVoice.sr > 0.0 ? previewVoice.sr : 44100.0) / sampleRateHz;
        int ppos = (int) previewVoice.pos;
        float pfrac = (float) (previewVoice.pos - ppos);
        auto at = [&pbuf] (int p)
        {
            if (p < 0 || p >= pbuf.getNumSamples()) return 0.0f;
            float s = 0.0f;
            for (int c = 0; c < pbuf.getNumChannels(); ++c)
                s += pbuf.getSample (c, p);
            return s / (float) juce::jmax (1, pbuf.getNumChannels());
        };
        float o = at (ppos) + pfrac * (at (ppos + 1) - at (ppos));
        previewVoice.pos += pinc;
        if (previewVoice.pos >= pnum)
            previewVoice.active = false;
        return o * 0.9f;
    };

    // v8: work out which buses fit this block. The host may pass a
    // buffer smaller than the full 9-bus layout (a 2-channel buffer
    // only holds Mix) — a drum whose bus does not fit falls back to
    // Mix, so the plugin never goes silent on a small buffer.
    float* busL[kNumChannels + 1] = {};
    float* busR[kNumChannels + 1] = {};
    bool busFits[kNumChannels + 1] = {};
    for (int b = 0; b <= kNumChannels; ++b)
    {
        int nch = getChannelCountOfBus (false, b);
        int idx = (nch > 0) ? getChannelIndexInProcessBlockBuffer (false, b, 0) : -1;
        if (nch >= 1 && idx >= 0 && idx + nch <= buffer.getNumChannels())
        {
            busFits[b] = true;
            busL[b] = buffer.getWritePointer (idx);
            busR[b] = (nch >= 2) ? buffer.getWritePointer (idx + 1) : busL[b];
        }
    }

    // v13 Mix FX coefs, once per block. Defaults (LP 18000, HP 20,
    // threshold 0, ratio 1) read as wide open / no comp.
    float fxLpCoef[kNumChannels], fxHpCoef[kNumChannels];
    float fxThr[kNumChannels], fxRat[kNumChannels];
    bool fxOn = ! isMixFxBypassed();
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        float lp = (fxLpParam[ch] != nullptr) ? fxLpParam[ch]->load() : 18000.0f;
        float hp = (fxHpParam[ch] != nullptr) ? fxHpParam[ch]->load() : 20.0f;
        fxLpCoef[ch] = (lp >= 17500.0f) ? 1.0f
            : (float) (1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * lp / sampleRateHz));
        fxHpCoef[ch] = (hp <= 25.0f) ? 1.0f
            : (float) std::exp (-2.0 * juce::MathConstants<double>::pi * hp / sampleRateHz);
        fxThr[ch] = (fxThrParam[ch] != nullptr) ? fxThrParam[ch]->load() : 0.0f;
        fxRat[ch] = (fxRatParam[ch] != nullptr) ? fxRatParam[ch]->load() : 1.0f;
    }

    for (int s = 0; s < buffer.getNumSamples(); ++s)
    {
        // v13: fire queued split / start-trim triggers whose time
        // has come. A drum queued for a sub-note fires even if the
        // step has moved on — the hit was scheduled, not skipped.
        for (auto& p : pendingDrum)
        {
            if (! p.active) continue;
            if ((p.samplesLeft -= 1.0) <= 0.0)
            {
                p.active = false;
                if (muteParam[p.ch] == nullptr || ! muteParam[p.ch]->load())
                    triggerVoice (p.ch, p.vel);
            }
        }
        for (auto& p : pending808)
        {
            if (! p.active) continue;
            if ((p.samplesLeft -= 1.0) <= 0.0)
            {
                p.active = false;
                trigger808Note (p.note, p.step, p.glide, p.glideSamples, samplesPerStep);
            }
        }

        if (playing)
        {
            if (waitingForBeat)
            {
                // Count down to the next SYNC boundary, then start step 1.
                if (--samplesUntilBeat <= 0.0)
                    startPatternNow (samplesPerStep);
            }
            else if (! pendingStart && ! transportFrozen)
            {
                if (--samplesToNextStep <= 0.0)
                {
                    samplesToNextStep += samplesPerStep;
                    int nextStep = (currentStep + 1) % kNumSteps;
                    // v14: autoplay — the pattern loops to the next
                    // slot in order A-F. A held slot note wins: the
                    // gate holds its slot while a key is down.
                    if (nextStep == 0 && getAutoplay() && numHeldSlots == 0)
                        selectSlot ((currentSlot + 1) % kNumSlots);
                    currentStep = nextStep;
                    triggerStepNotes (currentStep, samplesPerStep);
                }
            }
            // pendingStart: PLAY is armed, Studio One stopped — silent.
            // transportFrozen: Studio One paused — step frozen, silent.
            // (Voices keep rendering below, even while the step is frozen.)
        }

        // v8: each drum goes to its picked bus. The Mix bus (0) sums
        // the drums routed there plus the preview, then the master and
        // the tanh. A drum bus carries its drum dry: post-volume, no
        // master, no tanh — Studio One mixes it.
        float mix = 0.0f;
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            if (! voices[ch].active) continue;
            float v = renderVoice (ch, voices[ch]) * volParam[ch]->load();
            if (fxOn)
                v = applyMixFx (ch, v, fxLpCoef[ch], fxHpCoef[ch], fxThr[ch], fxRat[ch]);
            int bus = getOutputBus (ch);
            if (bus == 0 || ! busFits[bus])
            {
                mix += v;
            }
            else
            {
                busL[bus][s] += v;
                if (busR[bus] != busL[bus])
                    busR[bus][s] += v;
            }
        }
        // v13: the 808 lane is mono and routes to Mix only.
        mix += render808();
        // v14: the audition voice (a clicked note) mixes in too.
        mix += render808 (audition808);
        mix += renderPreview();

        if (busFits[0])
        {
            // v13: the master bypass kills the Mix tanh too, so off
            // means fully dry.
            float out = fxOn ? std::tanh (mix * master * 0.9f) : mix * master;
            busL[0][s] = out;
            if (busR[0] != busL[0])
                busR[0][s] = out;
        }
    }
}

void TrapboxProcessor::getStateInformation (juce::MemoryBlock& destData)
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
    // v9: all six global slots + the current slot.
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
            // v8: the same for velocities (live copy for the current slot).
            slots->setAttribute ("v" + juce::String (sl) + "ch" + juce::String (ch),
                sl == currentSlot ? velocitiesToString (velocity[ch])
                                  : velocitiesToString (slotVelocities[sl][ch]));
        }
    }
    xml->addChildElement (slots);
    // v13: the 808 lane (one copy per slot), the drum splits, the
    // scale, the octave view, the channel order.
    auto* e808 = new juce::XmlElement ("808");
    e808->setAttribute ("scaleRoot", scaleRoot);
    e808->setAttribute ("scaleType", scaleType);
    e808->setAttribute ("octaveView", octaveView);
    juce::String orderStr;
    for (int i = 0; i < kNumChannels; ++i)
    {
        if (i > 0) orderStr += ",";
        orderStr += juce::String (channelOrder[i]);
    }
    e808->setAttribute ("order", orderStr);
    for (int sl = 0; sl < kNumSlots; ++sl)
    {
        // Drum splits for this slot (live copy for the current slot).
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            juce::String row;
            for (int s = 0; s < kNumSteps; ++s)
            {
                if (s > 0) row += ",";
                row += juce::String (sl == currentSlot ? drumSplit[ch][s]
                                                        : slotDrumSplit[sl][ch][s]);
            }
            e808->setAttribute ("d" + juce::String (sl) + "ch" + juce::String (ch), row);
        }
        // 808 notes for this slot (live copy for the current slot).
        juce::String notes;
        for (int s = 0; s < kNumSteps; ++s)
        {
            const Note808& n = (sl == currentSlot) ? note808[s] : slot808[sl][s];
            if (s > 0) notes += ";";
            notes += juce::String (n.on ? 1 : 0) + ","
                   + juce::String (n.midi) + ","
                   + juce::String (n.offScale ? 1 : 0) + ","
                   + juce::String (n.lengthSteps, 3) + ","
                   + juce::String (n.dive) + ","
                   + juce::String (n.diveTimeMs, 1) + ","
                   + juce::String (n.attack, 3) + ","
                   + juce::String (n.decay, 3) + ","
                   + juce::String (n.sustain, 3) + ","
                   + juce::String (n.release, 3) + ","
                   + juce::String (n.startTrim, 3) + ","
                   + juce::String (n.split);
        }
        e808->setAttribute ("s" + juce::String (sl), notes);
    }
    // v14: the 808 lane's own sample, as a WAV in base64 (same shape
    // as the drum bank below). No sample = no attributes.
    if (auto* s = get808Sample())
    {
        if (! s->isEmpty())
        {
            juce::MemoryBlock mb;
            {
                juce::WavAudioFormat wav;
                auto* mos = new juce::MemoryOutputStream (mb, false);
                if (auto* w = wav.createWriterFor (mos, s->sampleRate,
                        (unsigned int) s->buffer.getNumChannels(), 16, {}, 0))
                {
                    w->writeFromAudioSampleBuffer (s->buffer, 0, s->buffer.getNumSamples());
                    delete w;
                }
                else
                {
                    delete mos;
                }
            }
            if (mb.getSize() > 0)
            {
                e808->setAttribute ("s808name", s->name);
                e808->setAttribute ("s808sr", s->sampleRate);
                e808->setAttribute ("s808data",
                    juce::Base64::toBase64 (mb.getData(), mb.getSize()));
            }
        }
    }
    xml->addChildElement (e808);
    // v7: custom presets per channel + the next Custom N number, so
    // saved patterns and their names survive a session reload.
    auto* customs = new juce::XmlElement ("CUSTOMS");
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        customs->setAttribute ("ch" + juce::String (ch) + "next", nextCustomNumber[ch]);
        for (int i = 0; i < (int) customPatterns[ch].size(); ++i)
        {
            juce::String row;
            for (int s = 0; s < kNumSteps; ++s)
                row += customPatterns[ch][i].steps[s] ? "1" : "0";
            customs->setAttribute ("ch" + juce::String (ch) + "num" + juce::String (i),
                                   customPatterns[ch][i].number);
            customs->setAttribute ("ch" + juce::String (ch) + "pat" + juce::String (i), row);
            customs->setAttribute ("ch" + juce::String (ch) + "vel" + juce::String (i),
                                   velocitiesToString (customPatterns[ch][i].velocities));
        }
    }
    xml->addChildElement (customs);
    // v7: stored samples per channel + the picked sound per channel.
    // Each filled slot is stored as a 16-bit WAV, base64 in the XML,
    // so the samples travel with the Studio One session.
    auto* smp = new juce::XmlElement ("SAMPLES");
    for (int ch = 0; ch < kNumChannels; ++ch)
    {
        smp->setAttribute ("ch" + juce::String (ch) + "active", getActiveSample (ch));
        for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
        {
            auto* s = getBankSample (ch, sl);
            if (s == nullptr || s->isEmpty())
                continue;
            juce::MemoryBlock mb;
            {
                juce::WavAudioFormat wav;
                // The writer owns the stream; it writes into mb.
                auto* mos = new juce::MemoryOutputStream (mb, false);
                if (auto* w = wav.createWriterFor (mos, s->sampleRate,
                        (unsigned int) s->buffer.getNumChannels(), 16, {}, 0))
                {
                    w->writeFromAudioSampleBuffer (s->buffer, 0, s->buffer.getNumSamples());
                    delete w;
                }
                else
                {
                    delete mos;
                }
            }
            if (mb.getSize() == 0)
                continue;
            juce::String key = "ch" + juce::String (ch) + "s" + juce::String (sl);
            smp->setAttribute (key + "name", s->name);
            smp->setAttribute (key + "sr", s->sampleRate);
            smp->setAttribute (key + "data",
                juce::Base64::toBase64 (mb.getData(), mb.getSize()));
        }
    }
    xml->addChildElement (smp);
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
// v9: right-click opens a menu — "Save current pattern" saves as the
// next Custom number. Right-click never saves on its own.
class PatternButton : public juce::TextButton
{
public:
    std::function<void (int)> onWheel;      // +1 = next preset, -1 = previous
    std::function<void()> onHoverEnter;
    std::function<void()> onHoverExit;
    std::function<void()> onRightClick;     // v9: opens the save menu

    void mouseDown (const juce::MouseEvent& e) override
    {
        if ((e.mods.isRightButtonDown() || e.mods.isPopupMenu())
            && onRightClick != nullptr)
        {
            onRightClick();
            return;
        }
        TextButton::mouseDown (e);
    }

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

// v11: ONE small delete menu, reused for every delete that needs
// a confirm. Right-click never deletes on its own: the menu opens
// right where the mouse is, with a single "Delete" item, and only
// a click on that item runs onDelete. Clicking elsewhere or Esc
// closes it with no delete. The anchor component is the target:
// if it is deleted while the menu is open, the action never runs.
static void showDeleteMenu (juce::Component* anchor, std::function<void()> onDelete)
{
    juce::PopupMenu menu;
    menu.addItem (1, "Delete");
    menu.showMenuAsync (juce::PopupMenu::Options()
                            .withTargetComponent (anchor)
                            .withMousePosition(),
                        [onDelete] (int result)
                        {
                            if (result == 1 && onDelete != nullptr)
                                onDelete();
                        });
}

// v9: trash icon for a custom preset row. Grey by default, red on
// hover, click deletes that preset. Built-in rows never show one.
class TrashButton : public juce::TextButton
{
public:
    std::function<void()> onTrashClick;

    TrashButton()
    {
        setTooltip ("Delete this custom pattern");
    }

    void mouseEnter (const juce::MouseEvent& e) override
    {
        TextButton::mouseEnter (e);
        hovering = true;
        repaint();
    }

    void mouseExit (const juce::MouseEvent& e) override
    {
        TextButton::mouseExit (e);
        hovering = false;
        repaint();
    }

    void paintButton (juce::Graphics& g, bool, bool) override
    {
        // Lid, handle and body of a trash can; two slats cut out.
        g.setColour (hovering ? juce::Colour (0xFFE74C3C)
                              : juce::Colour (0xFF888888));
        g.fillRect (7, 1, 4, 2);   // handle
        g.fillRect (3, 3, 12, 2);  // lid
        g.fillRect (4, 6, 10, 10); // body
        g.setColour (juce::Colour (0xFF2A2A2A));
        g.fillRect (7, 8, 1, 6);
        g.fillRect (10, 8, 1, 6);
    }

    void clicked() override
    {
        if (onTrashClick != nullptr)
            onTrashClick();
    }

private:
    bool hovering = false;
};

// Hover list: the presets for one channel (Blank + 3 named + customs).
// v7: CLICK a row to select it — the old list ignored clicks, so
// hovering showed the presets but none of them could be picked.
// v9: each custom row has a trash icon (grey, red on hover) to delete
// it — built-in rows never show one. The wheel still steps through
// the presets, the highlight follows.
class PatternListPopup : public juce::Component
{
public:
    std::function<void (int)> onWheel;
    std::function<void()> onHoverExit;
    std::function<void (int)> onSelectRow;  // v7: click selects the preset
    std::function<void (int)> onDeleteRow;  // v9: trash icon deletes a custom

    int getHoverRow() const { return hoverRow; }
    juce::String getRowText (int i) const
    {
        return (i >= 0 && i < numRows) ? rows[i].getText() : juce::String();
    }
    bool isTrashVisible (int i) const
    {
        return showTrash && i >= 4 && i < numRows;
    }

    PatternListPopup()
    {
        setAlwaysOnTop (true);
        for (int i = 0; i < kMaxRows; ++i)
        {
            rows[i].setFont (juce::Font (12.0f));
            // Labels never take the click: it lands on the popup,
            // which works out the row from the mouse position.
            rows[i].setInterceptsMouseClicks (false, false);
            addAndMakeVisible (rows[i]);
            trash[i].onTrashClick = [this, i]
            {
                // v11: the trash icon asks first (inline menu), it
                // never deletes at once. The menu opens at the mouse,
                // right where the icon was clicked.
                if (onDeleteRow == nullptr) return;
                showDeleteMenu (&trash[i], [this, i]
                {
                    if (onDeleteRow != nullptr)
                        onDeleteRow (i);
                });
            };
            addAndMakeVisible (trash[i]);
            trash[i].setVisible (false);
        }
    }

    // v8: the row under the mouse lights up as you move through the
    // list. The current row stays orange; the hovered row is grey.
    void showFor (int /*ch*/, int current, const juce::StringArray& names, bool withTrash)
    {
        currentRow = current;
        hoverRow = -1;
        showTrash = withTrash;
        numRows = juce::jlimit (1, kMaxRows, names.size());
        for (int i = 0; i < kMaxRows; ++i)
        {
            rows[i].setVisible (i < numRows);
            trash[i].setVisible (showTrash && i >= 4 && i < numRows);
            if (i >= numRows)
                continue;
            rows[i].setText (names[i], juce::dontSendNotification);
        }
        refreshRowColours();
        resized();
        setVisible (true);
    }

    void refreshRowColours()
    {
        for (int i = 0; i < numRows; ++i)
        {
            bool isCurrent = (i == currentRow);
            bool isHover = (i == hoverRow);
            rows[i].setColour (juce::Label::textColourId,
                               (isCurrent || isHover) ? juce::Colours::white
                                                      : juce::Colours::grey);
            rows[i].setColour (juce::Label::backgroundColourId,
                               isCurrent ? juce::Colour (0xFFFF7A1A)
                               : isHover ? juce::Colour (0xFF4A4A4A)
                                         : juce::Colours::transparentBlack);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        int idx = (e.y - 4) / 20;
        if (idx < 0 || idx >= numRows)
            idx = -1;
        if (idx != hoverRow)
        {
            hoverRow = idx;
            refreshRowColours();
        }
    }

    int getNumRows() const { return numRows; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xFF2A2A2A));
        g.setColour (juce::Colour (0xFF555555));
        g.drawRect (getLocalBounds(), 1);
    }

    void resized() override
    {
        int labelW = showTrash ? getWidth() - 32 : getWidth() - 8;
        for (int i = 0; i < numRows; ++i)
        {
            rows[i].setBounds (4, 4 + i * 20, labelW, 20);
            trash[i].setBounds (getWidth() - 26, 4 + i * 20 + 1, 18, 18);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        int idx = (e.y - 4) / 20;
        if (idx < 0 || idx >= numRows)
            return;
        // v11: right-click a custom row asks first (inline menu).
        // Built-in rows never delete. Any other click selects.
        if (e.mods.isRightButtonDown())
        {
            if (idx >= 4 && onDeleteRow != nullptr)
            {
                showDeleteMenu (this, [this, idx]
                {
                    if (onDeleteRow != nullptr)
                        onDeleteRow (idx);
                });
            }
            return;
        }
        // v9: click selects. Delete is the trash icon, not right-click.
        if (onSelectRow != nullptr)
            onSelectRow (idx);
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (onWheel != nullptr && wheel.deltaY != 0.0f)
            onWheel (wheel.deltaY > 0.0f ? 1 : -1);
    }

    void mouseExit (const juce::MouseEvent& e) override
    {
        Component::mouseExit (e);
        hoverRow = -1;
        refreshRowColours();
        if (onHoverExit != nullptr) onHoverExit();
    }

private:
    static constexpr int kMaxRows = 4 + kMaxCustomPresets; // Blank + 3 + customs
    std::array<juce::Label, kMaxRows> rows;
    std::array<TrashButton, kMaxRows> trash;
    bool showTrash = false;
    int numRows = 4;
    int currentRow = 0;
    int hoverRow = -1;
};

// v7 Samples page: one storage box. Drop an audio file on it to load,
// click a filled box to hear the sound once.
class SampleSlotButton : public juce::TextButton,
                         public juce::FileDragAndDropTarget
{
public:
    std::function<void (const juce::StringArray&)> onDropFiles;
    // v11: right-click asks first (inline Delete menu). Never deletes.
    std::function<void()> onRightClick;

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (auto& f : files)
            if (juce::File (f).existsAsFile())
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        if (onDropFiles != nullptr)
            onDropFiles (files);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        // v11: right-click never previews (JUCE buttons treat any
        // button as a press) — it opens the Delete menu instead.
        if (e.mods.isRightButtonDown())
        {
            if (onRightClick != nullptr)
                onRightClick();
            return;
        }
        TextButton::mouseDown (e);
    }
};

// v8: a step button with a velocity fill bar. The wheel changes the
// step velocity; the orange fill rises from the bottom to match it.
// v14: drop a sample on a step and it fills an open Samples slot for
// that lane (and the lane plays it when the lane has no sample).
class StepButton : public juce::TextButton,
                   public juce::FileDragAndDropTarget
{
public:
    std::function<void (int)> onVelocityWheel; // +1 / -1 notch
    // v11: right-click deletes just this step (low stakes, no menu).
    std::function<void()> onRightClick;
    std::function<void (const juce::StringArray&)> onDropFiles;
    int stepIndex = 0;
    float velocity = 1.0f;
    bool hovering = false;

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (auto& f : files)
            if (juce::File (f).existsAsFile())
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        if (onDropFiles != nullptr)
            onDropFiles (files);
    }

    void mouseEnter (const juce::MouseEvent& e) override
    {
        TextButton::mouseEnter (e);
        hovering = true;
        repaint();
    }

    void mouseExit (const juce::MouseEvent& e) override
    {
        TextButton::mouseExit (e);
        hovering = false;
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        // v11: right-click never toggles (JUCE buttons treat any
        // button as a press) — it deletes just this step instead.
        if (e.mods.isRightButtonDown())
        {
            if (onRightClick != nullptr)
                onRightClick();
            return;
        }
        TextButton::mouseDown (e);
    }

    void setVelocity (float v)
    {
        velocity = juce::jlimit (0.0f, 1.0f, v);
        repaint();
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (onVelocityWheel != nullptr && wheel.deltaY != 0.0f)
            onVelocityWheel (wheel.deltaY > 0.0f ? 1 : -1);
    }

    void paintButton (juce::Graphics& g, bool, bool) override
    {
        auto bounds = getLocalBounds();
        bool downbeat = (stepIndex % 4 == 0);
        // v9: the step under the mouse lights up, so the hovered
        // setting always shows.
        auto base = downbeat ? juce::Colour (0xFF3A3A3A) : juce::Colour (0xFF242424);
        if (hovering)
            base = base.brighter (0.4f);
        g.setColour (base);
        g.fillRect (bounds);
        if (getToggleState())
        {
            int fillH = (int) std::round (velocity * (float) bounds.getHeight());
            g.setColour (juce::Colour (0xFFFF7A1A));
            g.fillRect (bounds.getX(), bounds.getBottom() - fillH, bounds.getWidth(), fillH);
        }
        // v11: the box is a glass — a rim around it, the orange fill
        // rising from the bottom in proportion to the velocity. Full
        // glass = full velocity, half glass = 50%. The rim draws
        // last so it reads over the fill edge.
        g.setColour (juce::Colour (0xFF666666));
        g.drawRect (bounds, 1);
    }
};

// v13 step menu: right-click ANY step and a small box opens ABOVE the
// step, with a small arrow at the bottom pointing at the step.
// Drum steps: a Split row (1/16, 32nd, 1/8 trip, 1/16 trip) — scroll
// on the value changes it live, hover opens a dropdown, click picks.
// 808 notes: Pitch and Octave (+/-), Dive time, and a minimal ADSR
// (4 small sliders). The menu is a plain JUCE component (no native
// window), so it paints under Xvfb too.
static const char* kSplitNames[4] = { "1/16", "32nd", "1/8 trip", "1/16 trip" };

class StepMenuPopup : public juce::Component
{
public:
    enum Mode { Drum, Note808 };

    std::function<void()> onChanged; // refresh the editor after an edit
    std::function<void()> onClose;   // the menu wants to close

    StepMenuPopup (TrapboxProcessor& p) : processor (p)
    {
        setAlwaysOnTop (true);
        splitValue.setFont (juce::Font (12.0f).boldened());
        splitValue.setColour (juce::Label::textColourId, juce::Colours::white);
        splitValue.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (splitValue);
        splitLabel.setText ("Split:", juce::dontSendNotification);
        splitLabel.setFont (juce::Font (12.0f));
        splitLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (splitLabel);

        pitchLabel.setText ("Pitch:", juce::dontSendNotification);
        pitchLabel.setFont (juce::Font (12.0f));
        pitchLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (pitchLabel);
        pitchValue.setFont (juce::Font (12.0f).boldened());
        pitchValue.setColour (juce::Label::textColourId, juce::Colours::white);
        pitchValue.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (pitchValue);
        octaveLabel.setText ("Octave:", juce::dontSendNotification);
        octaveLabel.setFont (juce::Font (12.0f));
        octaveLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (octaveLabel);
        octaveValue.setFont (juce::Font (12.0f).boldened());
        octaveValue.setColour (juce::Label::textColourId, juce::Colours::white);
        octaveValue.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (octaveValue);
        diveLabel.setText ("Dive:", juce::dontSendNotification);
        diveLabel.setFont (juce::Font (12.0f));
        diveLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (diveLabel);
        split808Label.setText ("Split:", juce::dontSendNotification);
        split808Label.setFont (juce::Font (12.0f));
        split808Label.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (split808Label);
        split808Value.setFont (juce::Font (12.0f).boldened());
        split808Value.setColour (juce::Label::textColourId, juce::Colours::white);
        split808Value.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (split808Value);

        auto setupBtn = [this] (juce::TextButton& b, const char* t)
        {
            b.setButtonText (t);
            b.setColour (juce::TextButton::buttonColourId, juce::Colour (0xFF3A3A3A));
            addAndMakeVisible (b);
        };
        setupBtn (pitchMinus, "-"); setupBtn (pitchPlus, "+");
        setupBtn (octaveMinus, "-"); setupBtn (octavePlus, "+");
        pitchMinus.onClick = [this] { shiftPitch (-1); };
        pitchPlus.onClick = [this] { shiftPitch (1); };
        octaveMinus.onClick = [this] { shiftPitch (-12); };
        octavePlus.onClick = [this] { shiftPitch (12); };

        auto setupSlider = [this] (juce::Slider& s, double lo, double hi, double step)
        {
            s.setSliderStyle (juce::Slider::LinearHorizontal);
            s.setRange (lo, hi, step);
            s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 44, 16);
            s.setColour (juce::Slider::thumbColourId, juce::Colour (0xFFFF7A1A));
            addAndMakeVisible (s);
        };
        setupSlider (diveSlider, 1.0, 200.0, 1.0);
        setupSlider (attackSlider, 1.0, 500.0, 1.0);
        setupSlider (decaySlider, 1.0, 2000.0, 1.0);
        setupSlider (sustainSlider, 0.0, 1.0, 0.01);
        setupSlider (releaseSlider, 1.0, 2000.0, 1.0);
        diveSlider.onValueChange = [this] { writeNote(); };
        attackSlider.onValueChange = [this] { writeNote(); };
        decaySlider.onValueChange = [this] { writeNote(); };
        sustainSlider.onValueChange = [this] { writeNote(); };
        releaseSlider.onValueChange = [this] { writeNote(); };
        // v13: the ADSR letters are drawn in paint(), not Labels —
        // the Labels rendered "..." in the v13 proof shots.
    }

    void showDrum (int ch_, int step_)
    {
        mode = Drum;
        ch = ch_; step = step_;
        showSplitList = false;
        splitValue.setText (kSplitNames[processor.getDrumSplit (ch, step)],
                            juce::dontSendNotification);
        setSize (180, 34);
        setVisible (true);
    }

    void showNote808 (int step_)
    {
        mode = Note808;
        ch = -1; step = step_;
        showSplitList = false;
        readNote();
        setSize (220, 244);
        setVisible (true);
    }

    Mode getMode() const { return mode; }
    int getStep() const { return step; }
    int getChannel() const { return ch; }
    bool isSplitListOpen() const { return showSplitList; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xFF2A2A2A));
        g.setColour (juce::Colour (0xFF555555));
        g.drawRect (getLocalBounds(), 1);
        // Small arrow at the bottom centre, pointing at the step.
        g.setColour (juce::Colour (0xFF2A2A2A));
        juce::Path arrow;
        int cx = getWidth() / 2;
        arrow.addTriangle ((float) cx - 7, (float) getHeight() - 1,
                           (float) cx + 7, (float) getHeight() - 1,
                           (float) cx, (float) getHeight() - 9);
        g.fillPath (arrow);
        if (mode == Note808)
        {
            // v13: ADSR letters drawn directly — the Label versions
            // rendered "..." in the v13 proof shots.
            static const char* letters[4] = { "A", "D", "S", "R" };
            g.setColour (juce::Colours::white);
            g.setFont (11.0f);
            for (int i = 0; i < 4; ++i)
                g.drawText (letters[i], 8, 78 + i * 28, 16, 20,
                            juce::Justification::centredLeft);
            // v14: Delete — the explicit way to remove a note (a click
            // on a selected note no longer deletes it).
            g.setColour (juce::Colour (0xFFC0392B));
            g.setFont (12.0f);
            g.drawText ("Delete", 8, 216, 100, 20,
                        juce::Justification::centredLeft);
        }
        if (mode == Drum && showSplitList)
        {
            for (int i = 0; i < 4; ++i)
            {
                bool cur = (i == processor.getDrumSplit (ch, step));
                g.setColour (cur ? juce::Colour (0xFFFF7A1A) : juce::Colour (0xFF3A3A3A));
                g.fillRect (4, 30 + i * 20, getWidth() - 8, 19);
                g.setColour (juce::Colours::white);
                g.setFont (12.0f);
                g.drawText (kSplitNames[i], 10, 30 + i * 20, getWidth() - 16, 19,
                            juce::Justification::centredLeft);
            }
        }
    }

    void resized() override
    {
        if (mode == Drum)
        {
            splitLabel.setBounds (8, 7, 40, 20);
            splitValue.setBounds (52, 7, 120, 20);
            return;
        }
        // v13: the labels get room — v13 sat "Pitch:" tight against
        // the − button.
        pitchLabel.setBounds (8, 6, 48, 20);
        pitchMinus.setBounds (62, 6, 22, 20);
        pitchValue.setBounds (88, 6, 46, 20);
        pitchPlus.setBounds (138, 6, 22, 20);
        octaveLabel.setBounds (8, 30, 48, 20);
        octaveMinus.setBounds (62, 30, 22, 20);
        octaveValue.setBounds (88, 30, 46, 20);
        octavePlus.setBounds (138, 30, 22, 20);
        diveLabel.setBounds (8, 54, 40, 20);
        diveSlider.setBounds (52, 54, 160, 20);
        juce::Slider* adsr[4] = { &attackSlider, &decaySlider, &sustainSlider, &releaseSlider };
        for (int i = 0; i < 4; ++i)
            adsr[i]->setBounds (24, 78 + i * 28, 188, 20);
        split808Label.setBounds (8, 190, 40, 20);
        split808Value.setBounds (52, 190, 120, 20);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (mode == Drum && showSplitList)
        {
            int idx = (e.y - 30) / 20;
            if (idx >= 0 && idx < 4)
            {
                processor.setDrumSplit (ch, step, idx);
                if (onChanged != nullptr) onChanged();
                if (onClose != nullptr) onClose();
            }
            return;
        }
        // 808 note menu: click the Split row to cycle it.
        if (mode == Note808 && e.y >= 188 && e.y <= 212)
        {
            cycle808Split (1);
            return;
        }
        // v14: click Delete to remove the note (the explicit delete —
        // a click on a selected note no longer deletes it).
        if (mode == Note808 && e.y >= 214 && e.y <= 238)
        {
            deleteNote();
            return;
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        if (mode != Drum) return;
        // Hover the value row opens the dropdown.
        bool over = (e.y >= 4 && e.y <= 28);
        if (over != showSplitList)
        {
            showSplitList = over;
            setSize (180, over ? 114 : 34);
            resized();
            repaint();
        }
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (wheel.deltaY == 0.0f) return;
        if (mode == Drum)
        {
            int cur = processor.getDrumSplit (ch, step);
            int next = (cur + (wheel.deltaY > 0.0f ? 1 : 3)) % 4;
            processor.setDrumSplit (ch, step, next);
            splitValue.setText (kSplitNames[next], juce::dontSendNotification);
            if (onChanged != nullptr) onChanged();
            repaint();
            return;
        }
        if (mode == Note808)
            cycle808Split (wheel.deltaY > 0.0f ? 1 : -1);
    }

private:
    void readNote()
    {
        auto n = processor.get808Note (step);
        pitchValue.setText (midiNoteName (n.midi), juce::dontSendNotification);
        octaveValue.setText (juce::String (n.midi / 12 - 1), juce::dontSendNotification);
        diveSlider.setValue ((double) n.diveTimeMs, juce::dontSendNotification);
        attackSlider.setValue ((double) n.attack * 1000.0, juce::dontSendNotification);
        decaySlider.setValue ((double) n.decay * 1000.0, juce::dontSendNotification);
        sustainSlider.setValue ((double) n.sustain, juce::dontSendNotification);
        releaseSlider.setValue ((double) n.release * 1000.0, juce::dontSendNotification);
        split808Value.setText (kSplitNames[n.split], juce::dontSendNotification);
    }

    void cycle808Split (int dir)
    {
        auto n = processor.get808Note (step);
        n.split = (n.split + dir + 4) % 4;
        processor.set808Note (step, n);
        split808Value.setText (kSplitNames[n.split], juce::dontSendNotification);
        if (onChanged != nullptr) onChanged();
        repaint();
    }

    // v14: the explicit delete — the only way to remove a note now.
    void deleteNote()
    {
        processor.set808Note (step, ::Note808());
        if (onChanged != nullptr) onChanged();
        if (onClose != nullptr) onClose();
    }

    void shiftPitch (int semis)
    {
        auto n = processor.get808Note (step);
        int m = juce::jlimit (12, 108, n.midi + semis);
        if (! n.offScale)
            m = processor.snap808ToScale (m);
        n.midi = m;
        processor.set808Note (step, n);
        readNote();
        if (onChanged != nullptr) onChanged();
    }

    void writeNote()
    {
        auto n = processor.get808Note (step);
        n.diveTimeMs = (float) diveSlider.getValue();
        n.attack = (float) (attackSlider.getValue() / 1000.0);
        n.decay = (float) (decaySlider.getValue() / 1000.0);
        n.sustain = (float) sustainSlider.getValue();
        n.release = (float) (releaseSlider.getValue() / 1000.0);
        processor.set808Note (step, n);
        if (onChanged != nullptr) onChanged();
    }

    TrapboxProcessor& processor;
    Mode mode = Drum;
    int ch = -1, step = 0;
    bool showSplitList = false;
    juce::Label splitLabel, splitValue;
    juce::Label pitchLabel, pitchValue, octaveLabel, octaveValue, diveLabel;
    juce::Label split808Label, split808Value;
    juce::TextButton pitchMinus, pitchPlus, octaveMinus, octavePlus;
    juce::Slider diveSlider, attackSlider, decaySlider, sustainSlider, releaseSlider;
};

// v13 808 strip: the docked piano-roll strip under the drum grid, and
// the full roll on demand. One class, sized by the caller: the docked
// strip is 21 px per step and 14 px per row, the full roll is bigger
// with note names on the left. One octave of scale notes (7 rows).
// Out-of-key notes sit in the gap between rows at their exact pitch
// height, in a different colour. A note is one block per step; the
// left handle trims the start (drag left/right) and sets the dive
// (drag up/down, +/-12 semitones, ignores the key); the right handle
// sets the duration (drag right extends, up to 5 steps — reach into
// the next note and it glides, the depth sets the glide time).
// Click an empty step to place a note, drag a note to move it,
// scroll on a note to change its pitch, drag a box over empty space
// to select notes, Shift+Up/Down shifts the selection one octave.
// v14: drop a WAV on the strip and the lane plays it, pitched per
// note, instead of the built-in synth.
class Strip808 : public juce::Component,
                 public juce::FileDragAndDropTarget
{
public:
    std::function<void()> onChanged;      // refresh the editor
    std::function<void (int)> onNoteMenu; // right-click a note

    Strip808 (TrapboxProcessor& p, int stepW_, int rowH_, bool showNames_)
        : processor (p), stepW (stepW_), rowH (rowH_), showNames (showNames_)
    {
        setWantsKeyboardFocus (true);
    }

    int getStepW() const { return stepW; }
    int getRowH() const { return rowH; }
    int getGutter() const { return showNames ? 44 : 0; }
    int stripWidth() const { return getGutter() + kNumSteps * stepW; }
    int stripHeight() const { return 7 * rowH; }
    const std::set<int>& getSelected() const { return selected; }
    void clearSelection() { selected.clear(); repaint(); }
    void refresh() { repaint(); }
    bool isHoveringHandle() const { return hoveringHandle; }

    // v14: drop an 808 sample on the lane. Any real file counts —
    // the decode (WAV/AIFF/FLAC/MP3) decides whether it loads.
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (auto& f : files)
            if (juce::File (f).existsAsFile())
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        if (files.isEmpty()) return;
        if (processor.load808SampleFromFile (juce::File (files[0])))
            if (onChanged != nullptr) onChanged();
    }

    // Pitch axis (v14): one even row per scale degree — the 7 scale
    // notes sit one row apart, so the gridlines are evenly spaced
    // and each row's name lines up with its notes. A chromatic note
    // sits half a row between its neighbours, at its exact pitch.
    int baseMidi() const { return processor.get808OctaveView() * 12 + 12; }
    // The scale degree position of a MIDI note, in rows above the
    // view base (0 = the base note, 6 = the top scale note, .5 =
    // the chromatic between two scale notes, octaves beyond).
    double degreePos (int midi) const
    {
        auto intervals = processor.get808ScaleIntervals();
        int rel = midi - baseMidi();
        int oct = (rel >= 0) ? rel / 12 : - ((-rel + 11) / 12);
        int rem = rel - oct * 12; // 0..11
        int d = 0;
        for (int i = 0; i < 7; ++i)
        {
            if (intervals[i] <= rem) d = i;
            else break;
        }
        double pos = (double) oct * 7.0 + (double) d;
        if (rem != intervals[d])
            pos += 0.5; // chromatic: half a row above the scale note below
        return pos;
    }
    // v13: the pitch axis leaves half a row at each end, so the
    // bottom-row note paints fully inside the strip. v13 put its
    // centre exactly on the strip's bottom edge and clipped it.
    float pxPerSemitone() const { return (float) (stripHeight() - rowH) / 12.0f; }
    int yForMidi (int midi) const
    {
        double pos = juce::jlimit (-0.5, 6.5, degreePos (midi));
        return rowH / 2 + (int) std::round ((6.0 - pos) * (double) rowH);
    }
    int midiForY (int y) const
    {
        double pos = 6.0 - ((double) y - (double) rowH / 2) / (double) rowH;
        pos = juce::jlimit (0.0, 6.0, pos);
        auto intervals = processor.get808ScaleIntervals();
        // Nearest half-row: a whole row is a scale note, a half-row
        // is the chromatic between two scale notes.
        double rounded = std::round (pos * 2.0) / 2.0;
        int whole = (int) std::floor (rounded);
        bool half = (rounded - (double) whole) > 0.25;
        if (! half)
            return juce::jlimit (baseMidi(), baseMidi() + 12,
                                 baseMidi() + intervals[juce::jmin (6, whole)]);
        // Half-row: the chromatic between two scale notes — only when
        // the gap is a whole step. A semitone gap has no note between
        // its rows, so the click lands on the upper row.
        int upper = (whole >= 6) ? 12 : intervals[whole + 1];
        int gap = upper - intervals[juce::jmin (6, whole)];
        if (gap >= 2)
            return juce::jlimit (baseMidi(), baseMidi() + 12,
                                 baseMidi() + intervals[juce::jmin (6, whole)] + 1);
        return juce::jlimit (baseMidi(), baseMidi() + 12, baseMidi() + upper);
    }
    // Shift a MIDI note by scale degrees, following the scale across
    // octaves. A chromatic note moves from the half-row it sits on:
    // one row up lands on the scale note above it, one row down on
    // the scale note below it.
    int shiftMidiByDegrees (int midi, int degs) const
    {
        if (degs == 0) return midi;
        auto intervals = processor.get808ScaleIntervals();
        int root = processor.get808ScaleRoot();
        int rel = midi - root;
        int oct = (rel >= 0) ? rel / 12 : - ((-rel + 11) / 12);
        int pc = rel - oct * 12; // 0..11
        int d = 0;
        for (int i = 0; i < 7; ++i)
        {
            if (intervals[i] <= pc) d = i;
            else break;
        }
        double pos = (double) oct * 7.0 + (double) d
                   + ((pc != intervals[d]) ? 0.5 : 0.0);
        double target = (degs > 0) ? std::floor (pos + (double) degs)
                                   : std::ceil (pos + (double) degs);
        int total = (int) target;
        int newOct = (total >= 0) ? total / 7 : - ((-total + 6) / 7);
        int newDeg = total - newOct * 7; // 0..6
        int m = root + newOct * 12 + intervals[newDeg];
        return juce::jlimit (12, 108, m);
    }
    int stepForX (int x) const
    {
        return juce::jlimit (0, kNumSteps - 1, (x - getGutter()) / stepW);
    }
    juce::Rectangle<int> blockFor (int s) const
    {
        auto n = processor.get808Note (s);
        int bh = juce::jmax (10, rowH - 2);
        int w = juce::jmax (stepW / 2, (int) std::round (stepW * n.lengthSteps));
        return { getGutter() + s * stepW + 1, yForMidi (n.midi) - bh / 2, w - 2, bh };
    }
    bool stepCoveredByHandle (int s) const
    {
        for (int t = 0; t < s; ++t)
        {
            auto n = processor.get808Note (t);
            if (n.on && t + n.lengthSteps > (float) s)
                return true;
        }
        return false;
    }

    void paint (juce::Graphics& g) override
    {
        // v13: the strip shares the sequencer panel background and
        // draws the same step-cell grid as the drum lanes — same
        // column alignment (42 px pitch, 40 px cells), same downbeat
        // shading, same 1 px rim — so it reads as part of the
        // sequencer instead of a separate box.
        g.fillAll (juce::Colour (0xFF1B1B1B));
        for (int s = 0; s < kNumSteps; ++s)
        {
            bool downbeat = (s % 4 == 0);
            g.setColour (downbeat ? juce::Colour (0xFF3A3A3A) : juce::Colour (0xFF242424));
            g.fillRect (getGutter() + s * stepW + 1, 0, stepW - 2, getHeight());
            g.setColour (juce::Colour (0xFF666666));
            g.drawRect (getGutter() + s * stepW + 1, 0, stepW - 2, getHeight(), 1);
        }
        // v14: even gridlines — one line per row boundary, rowH
        // apart, so the 7 rows read as equal bands. (v13 drew one
        // line per scale note, and the semitone gaps between scale
        // notes are uneven — 14, 7, 14, 14, 7, 14 px.) The bottom
        // edge is the cell rim itself, so the loop stops at k = 6 —
        // a line at y = 98 would sit half off the strip and darken
        // the bottom rim row.
        g.setColour (juce::Colour (0xFF333333));
        for (int k = 0; k < 7; ++k)
            g.drawLine (0.0f, (float) (k * rowH), (float) getWidth(), (float) (k * rowH), 1.0f);
        if (showNames)
        {
            g.setColour (juce::Colours::white);
            g.setFont (11.0f);
            auto intervals = processor.get808ScaleIntervals();
            for (int i = 0; i < (int) intervals.size(); ++i)
            {
                int midi = baseMidi() + intervals[(int) intervals.size() - 1 - i];
                g.drawText (midiNoteName (midi), 2, yForMidi (midi) - 7, 40, 14,
                            juce::Justification::centredLeft);
            }
        }
        // Steps covered by a handle extension: grey the column.
        for (int s = 0; s < kNumSteps; ++s)
        {
            if (stepCoveredByHandle (s))
            {
                g.setColour (juce::Colour (0x40000000));
                g.fillRect (getGutter() + s * stepW, 0, stepW, getHeight());
            }
        }
        // (No separate step grid lines — the cell rims are the grid.)
        // Glide lines: a note whose handle reaches the next note draws
        // a slope from its pitch to the next note's pitch.
        for (int s = 0; s < kNumSteps - 1; ++s)
        {
            auto n = processor.get808Note (s);
            if (! n.on) continue;
            int next = -1;
            for (int t = s + 1; t < kNumSteps; ++t)
                if (processor.get808Note (t).on) { next = t; break; }
            if (next < 0) continue;
            if (s + n.lengthSteps <= (float) next) continue;
            auto m = processor.get808Note (next);
            g.setColour (juce::Colour (0xFFFF7A1A));
            g.drawLine ((float) (getGutter() + s * stepW + (int) (stepW * n.lengthSteps)),
                        (float) yForMidi (n.midi),
                        (float) (getGutter() + next * stepW),
                        (float) yForMidi (m.midi), 2.0f);
        }
        // Notes.
        for (int s = 0; s < kNumSteps; ++s)
        {
            auto n = processor.get808Note (s);
            if (! n.on) continue;
            auto b = blockFor (s);
            bool sel = selected.count (s) != 0;
            g.setColour (n.offScale ? juce::Colour (0xFFB46AFF)   // out-of-key: purple
                                    : juce::Colour (0xFFFF7A1A)); // on-scale: orange
            g.fillRect (b);
            if (sel)
            {
                g.setColour (juce::Colours::white);
                g.drawRect (b, 2);
            }
            // v13: thin grips (3 px), dark orange, only on hover or
            // selection — v13 painted 6 px blocks on every note.
            // The grab zones stay 6 px (mouseDown), only the paint
            // shrinks, so the handles stay easy to grab.
            if (sel || hoveredStep == s)
            {
                g.setColour (juce::Colour (0xFF8A3D00));
                g.fillRect (b.getX(), b.getY(), 3, b.getHeight());
                g.fillRect (b.getRight() - 3, b.getY(), 3, b.getHeight());
            }
            // Dive marker: a thin (2 px) muted-gold line from the
            // dive pitch to the note.
            if (n.dive != 0)
            {
                g.setColour (juce::Colour (0xFFC9A227));
                g.drawLine ((float) b.getX() + 3, (float) yForMidi (n.midi + n.dive),
                            (float) b.getX() + 3, (float) yForMidi (n.midi), 2.0f);
            }
            // Split ticks: a step split in two or three shows its
            // sub-step marks inside the block.
            int subs = splitPartCount (n.split);
            if (subs > 1)
            {
                g.setColour (juce::Colour (0x66FFFFFF));
                for (int k = 1; k < subs; ++k)
                {
                    int x = b.getX() + b.getWidth() * k / subs;
                    g.drawLine ((float) x, (float) b.getY(), (float) x, (float) b.getBottom(), 1.0f);
                }
            }
        }
        // Drag-box.
        if (dragMode == DragBox && dragBox.getWidth() > 0)
        {
            g.setColour (juce::Colour (0x40FFFFFF));
            g.fillRect (dragBox);
            g.setColour (juce::Colours::white);
            g.drawRect (dragBox, 1);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        dragStart = e.getPosition();
        dragMoved = false;
        dragMode = None;
        int s = stepForX (e.x);
        int hit = hitNote (e.getPosition());
        if (e.mods.isRightButtonDown())
        {
            if (hit >= 0 && onNoteMenu != nullptr)
                onNoteMenu (hit);
            return;
        }
        if (hit >= 0)
        {
            auto b = blockFor (hit);
            dragStep = hit;
            dragNote = processor.get808Note (hit);
            bool wasSelected = selected.count (hit) != 0;
            if (e.x - b.getX() <= 6)
                dragMode = LeftHandle;
            else if (b.getRight() - e.x <= 6)
                dragMode = RightHandle;
            else
            {
                dragMode = MoveNote;
                // v14: a click on an already-selected note no longer
                // deletes it — delete is an explicit row in the note
                // menu (item 11). Clicking only selects.
                if (! wasSelected)
                {
                    selected.clear();
                    selected.insert (hit);
                }
            }
            repaint();
            return;
        }
        // Empty space: a click places a note, a drag draws a box.
        dragMode = DragBox;
        dragBox = { e.getPosition(), e.getPosition() };
        dragStep = s;
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        // v13: the handles only show on hover (or selection), so the
        // strip tracks which note the mouse sits over.
        int h = hitNote (e.getPosition());
        if (h != hoveredStep)
        {
            hoveredStep = h;
            repaint();
        }
        // v14: the mouse turns into a left-right resize cursor over a
        // note's handle (the 6 px grab zones at the block's ends), so
        // the handle reads as grabbable.
        bool overHandle = false;
        if (h >= 0)
        {
            auto b = blockFor (h);
            overHandle = (e.x - b.getX() <= 6) || (b.getRight() - e.x <= 6);
        }
        if (overHandle != hoveringHandle)
        {
            hoveringHandle = overHandle;
            setMouseCursor (overHandle ? juce::MouseCursor::LeftRightResizeCursor
                                       : juce::MouseCursor::NormalCursor);
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoveredStep >= 0)
        {
            hoveredStep = -1;
            repaint();
        }
        if (hoveringHandle)
        {
            hoveringHandle = false;
            setMouseCursor (juce::MouseCursor::NormalCursor);
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        int dx = e.x - dragStart.x;
        int dy = e.y - dragStart.y;
        if (std::abs (dx) > 3 || std::abs (dy) > 3)
            dragMoved = true;
        if (dragMode == MoveNote)
        {
            // Pitch: up/down by scale degrees from the drag start
            // (one row = one scale note). Shift = chromatic semitones.
            bool chromatic = e.mods.isShiftDown() || dragNote.offScale;
            int m;
            if (chromatic)
            {
                int semis = -(int) std::round (dy / pxPerSemitone());
                m = juce::jlimit (12, 108, dragNote.midi + semis);
            }
            else
            {
                int degs = -(int) std::round (dy / (float) rowH);
                m = shiftMidiByDegrees (dragNote.midi, degs);
            }
            auto n = processor.get808Note (dragStep);
            n.midi = m;
            n.offScale = chromatic && ! processor.note808InScale (m);
            processor.set808Note (dragStep, n);
            // Step: drag sideways past half a step moves the note.
            int target = juce::jlimit (0, kNumSteps - 1, dragStep + (int) std::round ((float) dx / (float) stepW));
            if (target != dragStep && ! processor.get808Note (target).on)
            {
                auto moving = processor.get808Note (dragStep);
                Note808 empty;
                processor.set808Note (dragStep, empty);
                processor.set808Note (target, moving);
                dragStep = target;
                dragNote = moving;
            }
            if (onChanged != nullptr) onChanged();
            repaint();
        }
        else if (dragMode == LeftHandle)
        {
            auto n = processor.get808Note (dragStep);
            n.startTrim = juce::jlimit (0.0f, 0.9f, dragNote.startTrim + (float) dx / (float) stepW);
            // v14: the Dives toggle is gone — the left handle always
            // sets the dive (drag up/down, +/-12 semitones).
            n.dive = juce::jlimit (-12, 12, dragNote.dive - (int) std::round (dy / pxPerSemitone()));
            processor.set808Note (dragStep, n);
            if (onChanged != nullptr) onChanged();
            repaint();
        }
        else if (dragMode == RightHandle)
        {
            auto n = processor.get808Note (dragStep);
            n.lengthSteps = juce::jlimit (0.05f, 5.0f, dragNote.lengthSteps + (float) dx / (float) stepW);
            processor.set808Note (dragStep, n);
            if (onChanged != nullptr) onChanged();
            repaint();
        }
        else if (dragMode == DragBox)
        {
            dragBox = { juce::jmin (dragStart.x, e.x), juce::jmin (dragStart.y, e.y),
                        std::abs (dx), std::abs (dy) };
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragMode == DragBox)
        {
            if (! dragMoved)
            {
                // Plain click on empty space places a note at the
                // clicked row's pitch (scale-snapped, Shift = chromatic).
                int s = stepForX (e.x);
                int m = midiForY (e.y);
                bool chromatic = e.mods.isShiftDown();
                if (! chromatic)
                    m = processor.snap808ToScale (m);
                Note808 n;
                n.on = true;
                n.midi = juce::jlimit (12, 108, m);
                n.offScale = chromatic && ! processor.note808InScale (n.midi);
                processor.set808Note (s, n);
                selected.clear();
                selected.insert (s);
                if (onChanged != nullptr) onChanged();
                // v14: the new note plays once, so the click is heard.
                processor.audition808Note (n);
            }
            else
            {
                // Drag-box select: notes whose block touches the box.
                selected.clear();
                for (int s = 0; s < kNumSteps; ++s)
                    if (processor.get808Note (s).on && dragBox.intersects (blockFor (s)))
                        selected.insert (s);
            }
            dragBox = {};
        }
        else if (dragMode == MoveNote && ! dragMoved)
        {
            // v14: a plain click on a note plays it once. (v13 deleted
            // the note here when it was already selected — that is the
            // delete Bryce hit before right-clicking. Delete is now an
            // explicit row in the note menu.)
            processor.audition808Note (processor.get808Note (dragStep));
        }
        dragMode = None;
        repaint();
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        int hit = hitNote (e.getPosition());
        if (hit < 0 || wheel.deltaY == 0.0f) return;
        auto n = processor.get808Note (hit);
        int m = juce::jlimit (12, 108, n.midi + (wheel.deltaY > 0.0f ? 1 : -1));
        bool chromatic = e.mods.isShiftDown() || n.offScale;
        if (! chromatic)
            m = processor.snap808ToScale (m);
        n.midi = m;
        n.offScale = chromatic && ! processor.note808InScale (m);
        processor.set808Note (hit, n);
        if (onChanged != nullptr) onChanged();
        repaint();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        // Shift+Up / Shift+Down shifts the selection one octave, and
        // the view follows the moved notes so they stay visible.
        if (key.getModifiers().isShiftDown()
            && (key.getKeyCode() == juce::KeyPress::upKey
                || key.getKeyCode() == juce::KeyPress::downKey))
        {
            if (selected.empty()) return true;
            int d = (key.getKeyCode() == juce::KeyPress::upKey) ? 12 : -12;
            for (int s : selected)
            {
                auto n = processor.get808Note (s);
                n.midi = juce::jlimit (12, 108, n.midi + d);
                processor.set808Note (s, n);
            }
            int first = *selected.begin();
            int m = processor.get808Note (first).midi;
            int view = juce::jlimit (0, 8, m / 12 - 1);
            processor.set808OctaveView (view);
            if (onChanged != nullptr) onChanged();
            repaint();
            return true;
        }
        return false;
    }

private:
    int hitNote (juce::Point<int> p) const
    {
        for (int s = 0; s < kNumSteps; ++s)
            if (processor.get808Note (s).on && blockFor (s).contains (p))
                return s;
        return -1;
    }

    enum DragMode { None, MoveNote, LeftHandle, RightHandle, DragBox };
    TrapboxProcessor& processor;
    int stepW, rowH;
    bool showNames;
    std::set<int> selected;
    int hoveredStep = -1; // v13: the note under the mouse (handles show on hover)
    bool hoveringHandle = false; // v14: the mouse is over a handle grab zone
    DragMode dragMode = None;
    juce::Point<int> dragStart;
    juce::Rectangle<int> dragBox;
    int dragStep = 0;
    Note808 dragNote;
    bool dragMoved = false;
};

// v13 Mix FX side panel: a console with EQ and compression for each
// drum part, plus one power button that turns all Mix FX off and on
// (recorded as a master bypass — off also kills the Mix bus tanh, so
// off means fully dry). It floats over the grid as an overlay, it
// never resizes the window, and it starts closed. Each row shows the
// part's output bus next to its EQ/comp, so routing and FX read in
// one place. Signal flow per drum: voice -> per-part EQ -> per-part
// comp -> picked output bus.
class MixFxPanel : public juce::Component
{
public:
    std::function<void()> onChanged;

    MixFxPanel (TrapboxProcessor& p) : processor (p)
    {
        title.setText ("MIX FX", juce::dontSendNotification);
        title.setFont (juce::Font (13.0f).boldened());
        title.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (title);
        powerBtn.setButtonText ("POWER");
        powerBtn.setClickingTogglesState (true);
        powerBtn.setToggleState (! processor.getMixFxBypass(), juce::dontSendNotification);
        powerBtn.onClick = [this]
        {
            processor.setMixFxBypass (! powerBtn.getToggleState());
            if (onChanged != nullptr) onChanged();
        };
        addAndMakeVisible (powerBtn);
        for (int ch = 0; ch < 8; ++ch)
        {
            auto& r = rows[ch];
            r.name.setText (kChannelNames[ch], juce::dontSendNotification);
            r.name.setFont (juce::Font (12.0f).boldened());
            r.name.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (r.name);
            r.bus.setFont (juce::Font (11.0f));
            r.bus.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (r.bus);
            auto setup = [this] (juce::Slider& s, juce::Label& l, const char* t)
            {
                s.setSliderStyle (juce::Slider::LinearHorizontal);
                s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 48, 14);
                s.setColour (juce::Slider::thumbColourId, juce::Colour (0xFFFF7A1A));
                addAndMakeVisible (s);
                l.setText (t, juce::dontSendNotification);
                l.setFont (juce::Font (10.0f));
                l.setInterceptsMouseClicks (false, false);
                addAndMakeVisible (l);
            };
            setup (r.lp, r.lpL, "LP");
            setup (r.hp, r.hpL, "HP");
            setup (r.thr, r.thrL, "THR");
            setup (r.rat, r.ratL, "RAT");
            r.lpA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                processor.getApvts(), "fxlp" + juce::String (ch), r.lp);
            r.hpA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                processor.getApvts(), "fxhp" + juce::String (ch), r.hp);
            r.thrA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                processor.getApvts(), "fxthr" + juce::String (ch), r.thr);
            r.ratA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                processor.getApvts(), "fxrat" + juce::String (ch), r.rat);
        }
        refresh();
    }

    void refresh()
    {
        powerBtn.setToggleState (! processor.getMixFxBypass(), juce::dontSendNotification);
        for (int ch = 0; ch < 8; ++ch)
            rows[ch].bus.setText (kOutputNames[processor.getOutputBus (ch)],
                                  juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xFF222222));
        g.setColour (juce::Colour (0xFF555555));
        g.drawRect (getLocalBounds(), 1);
    }

    void resized() override
    {
        title.setBounds (10, 6, 80, 20);
        powerBtn.setBounds (getWidth() - 90, 5, 80, 22);
        for (int ch = 0; ch < 8; ++ch)
        {
            auto& r = rows[ch];
            int y = 32 + ch * 30;
            r.name.setBounds (8, y, 48, 20);
            r.bus.setBounds (58, y, 74, 20);
            int x = 136;
            auto place = [&x, y] (juce::Label& l, juce::Slider& s)
            {
                l.setBounds (x, y + 2, 24, 16);
                s.setBounds (x + 24, y, 68, 20);
                x += 96;
            };
            place (r.lpL, r.lp);
            place (r.hpL, r.hp);
            place (r.thrL, r.thr);
            place (r.ratL, r.rat);
        }
    }

private:
    struct Row
    {
        juce::Label name, bus, lpL, hpL, thrL, ratL;
        juce::Slider lp, hp, thr, rat;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> lpA, hpA, thrA, ratA;
    };
    TrapboxProcessor& processor;
    juce::Label title;
    juce::TextButton powerBtn;
    std::array<Row, 8> rows;
};

// v13 channel reorder grip: drag a channel's row up or down. The
// order is display only — the drum sound, MIDI note, and bus stay
// with the channel. Style matches the SimpleDAW track reorder grip.
class ReorderGrip : public juce::Component
{
public:
    std::function<void (int)> onDragToRow; // target display row
    int channel = -1;

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xFF777777));
        for (int i = 0; i < 3; ++i)
        {
            g.fillEllipse (1.0f, (float) (getHeight() / 2 - 6 + i * 6), 3.0f, 3.0f);
            g.fillEllipse (5.0f, (float) (getHeight() / 2 - 6 + i * 6), 3.0f, 3.0f);
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        auto* parent = getParentComponent();
        if (parent == nullptr) return;
        auto p = parent->getLocalPoint (this, e.getPosition());
        int row = juce::jlimit (0, 7, (p.y - 118) / 42);
        if (onDragToRow != nullptr) onDragToRow (row);
    }
};

// ---- Barebones editor: 8 x 16 step grid, mute + volume per row. ----
class TrapboxEditor : public juce::AudioProcessorEditor,
                      private juce::Timer
{
public:
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ComboBoxAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    TrapboxEditor (TrapboxProcessor& p)
        : AudioProcessorEditor (p), processor (p),
          strip808 (p, 21, 14, true), fullRollStrip (p, 28, 22, true),
          mixFxPanel (p), stepMenu (p)
    {
        // NOTE: setSize() is called at the END of this constructor, not here.
        // setSize triggers resized() at once, and resized() touches the step
        // buttons — which do not exist until the loop below creates them.
        // Calling it first crashed the editor on open (no UI in Studio One).

        playButton.setButtonText ("PLAY");
        playButton.setClickingTogglesState (true);
        addAndMakeVisible (playButton);
        playAttachment = std::make_unique<ButtonAttachment> (processor.apvts, "playing", playButton);

        // v14: no tempo slider — the BPM stays at its fixed default
        // (140) and follows the DAW when the transport runs. The
        // master slider moves up to close the gap.
        masterSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        masterSlider.setRange (0.0, 1.0, 0.01);
        masterSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 50, 20);
        addAndMakeVisible (masterSlider);
        masterAttachment = std::make_unique<SliderAttachment> (processor.apvts, "master", masterSlider);

        // v14: autoplay — the slots play in order A-F, each pattern
        // plays through, then the next slot starts.
        autoplayButton.setButtonText ("AUTOPLAY");
        autoplayButton.setClickingTogglesState (true);
        autoplayButton.setTooltip ("Play the slots in order A-F, one after the other");
        addAndMakeVisible (autoplayButton);
        autoplayAttachment = std::make_unique<ButtonAttachment> (processor.apvts, "autoplay", autoplayButton);

        clearButton.setButtonText ("CLEAR");
        // v11: CLEAR asks first — one click never wipes the pattern.
        // First click arms it (SURE? + red); a second click within
        // 3 s clears; otherwise the timer disarms it.
        clearButton.onClick = [this]
        {
            if (frozen) return;
            if (! clearArmed)
            {
                clearArmed = true;
                clearArmedAt = juce::Time::getMillisecondCounter();
                clearButton.setButtonText ("SURE?");
                clearButton.setColour (juce::TextButton::buttonColourId,
                                       juce::Colour (0xFFC0392B));
                return;
            }
            disarmClear();
            processor.clearPattern();
            refreshSteps();
        };
        addAndMakeVisible (clearButton);

        freezeButton.setButtonText ("FREEZE");
        freezeButton.setClickingTogglesState (true);
        freezeButton.setTooltip ("Lock the pattern: steps, CLEAR and preset changes stop until you unfreeze");
        freezeButton.onClick = [this] { setFrozen (freezeButton.getToggleState()); };
        addAndMakeVisible (freezeButton);

        // v7 tabs: SEQUENCER and SAMPLES pages. Tabs sit at the very
        // top; everything else moves down 28 px in resized().
        sequencerTabButton.setButtonText ("SEQUENCER");
        sequencerTabButton.onClick = [this] { showPage (false); };
        addAndMakeVisible (sequencerTabButton);
        samplesTabButton.setButtonText ("SAMPLES");
        samplesTabButton.onClick = [this] { showPage (true); };
        addAndMakeVisible (samplesTabButton);

        // v9 global slots: one slot stores the full kit. Click a slot to
        // select it for editing, wheel steps through slots, any A-F key
        // selects slots A-F from the Studio One timeline.
        slotLabel.setText ("SLOT", juce::dontSendNotification);
        slotLabel.setFont (juce::Font (11.0f).boldened());
        addAndMakeVisible (slotLabel);
        for (int sl = 0; sl < kNumSlots; ++sl)
        {
            slotButtons[sl].setButtonText (kSlotNames[sl]);
            slotButtons[sl].setTooltip ("Slot: click to select, wheel to step, any "
                                        + juce::String (kSlotNames[sl])
                                        + " key selects this slot");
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
        slotHint.setText ("Any A-F key = slot", juce::dontSendNotification);
        slotHint.setFont (juce::Font (11.0f));
        addAndMakeVisible (slotHint);

        // v7 SYNC: how long PLAY waits — Beat, 1 Bar, 2 Bars, 4 Bars.
        syncLabel.setText ("SYNC", juce::dontSendNotification);
        syncLabel.setFont (juce::Font (11.0f).boldened());
        addAndMakeVisible (syncLabel);
        syncBox.addItem ("Beat", 1);
        syncBox.addItem ("1 Bar", 2);
        syncBox.addItem ("2 Bars", 3);
        syncBox.addItem ("4 Bars", 4);
        syncBox.setTooltip ("How long PLAY waits: next beat, or next 1, 2 or 4 bars");
        addAndMakeVisible (syncBox);
        syncAttachment = std::make_unique<ComboBoxAttachment> (processor.apvts, "quant", syncBox);

        addAndMakeVisible (patternPopup);
        patternPopup.setVisible (false);
        patternPopup.onHoverExit = [this] { hidePatternPopupSoon(); };
        patternPopup.onSelectRow = [this] (int idx)
        {
            if (frozen) return;
            int ch = popupChannel;
            if (ch < 0) return;
            processor.selectPreset (ch, idx);
            refreshSteps();
            // v8: the list closes at once on a pick, no lingering.
            patternPopup.setVisible (false);
            popupChannel = -1;
        };
        patternPopup.onDeleteRow = [this] (int idx)
        {
            if (frozen) return;
            int ch = popupChannel;
            if (ch < 0) return;
            processor.deleteCustomPreset (ch, idx);
            refreshSteps();
            showPatternPopup (ch);
        };

        // v7 sample picker: click a drum name to pick that channel's
        // sound. The wheel steps through Built-in + filled slots.
        addAndMakeVisible (samplePopup);
        samplePopup.setVisible (false);
        samplePopup.onHoverExit = [this] { hideSamplePopupSoon(); };
        samplePopup.onSelectRow = [this] (int idx)
        {
            int ch = samplePopupChannel;
            if (ch < 0) return;
            processor.selectSample (ch, processor.getSampleRows (ch)[idx]);
            refreshSampleSlots();
            // v8: the list closes at once on a pick, no lingering.
            samplePopup.setVisible (false);
            samplePopupChannel = -1;
        };

        midiDragButton.setButtonText ("MIDI DRAG");
        midiDragButton.setTooltip ("Drag onto a Studio One track to drop the pattern as MIDI");
        midiDragButton.onDragStart = [this] { startMidiDrag(); };
        addAndMakeVisible (midiDragButton);

        volHeader.setText ("VOL", juce::dontSendNotification);
        volHeader.setFont (juce::Font (11.0f));
        addAndMakeVisible (volHeader);

        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            // v7: the drum name is a button — click it to pick which
            // stored sample this channel plays (or the built-in sound).
            labels[ch].setButtonText (kChannelNames[ch]);
            labels[ch].setTooltip ("Click to pick the sound for this channel");
            labels[ch].onClick = [this, ch] { showSamplePopup (ch); };
            // v14: the sample list hides right away when the mouse
            // leaves the drum name — it never lingers on screen.
            labels[ch].onHoverExit = [this] { hideSamplePopupSoon(); };
            addAndMakeVisible (labels[ch]);

            // v8: output picker — which Studio One output this drum
            // plays through. Default: the drum's own bus.
            for (int i = 0; i < kNumChannels + 1; ++i)
                outputBoxes[ch].addItem (kOutputNames[i], i + 1);
            outputBoxes[ch].setTooltip ("Output for this drum — matches Studio One's output list");
            addAndMakeVisible (outputBoxes[ch]);
            outAttachments[ch] = std::make_unique<ComboBoxAttachment> (
                processor.apvts, "out" + juce::String (ch), outputBoxes[ch]);

            patternButtons[ch].setButtonText (processor.getPresetName (ch));
            patternButtons[ch].onWheel = [this, ch] (int dir)
            {
                if (frozen) return;
                processor.stepPreset (ch, dir);
                refreshSteps();
            };
            patternButtons[ch].onHoverEnter = [this, ch] { showPatternPopup (ch); };
            patternButtons[ch].onHoverExit = [this] { hidePatternPopupSoon(); };
            patternButtons[ch].onRightClick = [this, ch] { showSavePatternMenu (ch); };
            addAndMakeVisible (patternButtons[ch]);

            for (int s = 0; s < kNumSteps; ++s)
            {
                auto b = std::make_unique<StepButton>();
                b->stepIndex = s;
                b->setClickingTogglesState (true);
                b->setToggleState (processor.pattern[ch][s], juce::dontSendNotification);
                b->setVelocity (processor.getStepVelocity (ch, s));
                b->onClick = [this, ch, s]
                {
                    processor.setStep (ch, s, stepButtons[ch][s]->getToggleState());
                    processor.presetIndex[ch] = 0;
                    updateStepColour (ch, s);
                    updatePatternButton (ch);
                };
                // v13: right-click opens the step menu — it never
                // deletes a step. (v11 deleted the step directly;
                // the click model now says single-click toggles.)
                b->onRightClick = [this, ch, s]
                {
                    if (frozen) return;
                    showStepMenu (ch, s);
                };
                // v11: wheel on a step changes its velocity (10% a notch).
                // Off steps ignore the wheel — a velocity needs a hit.
                b->onVelocityWheel = [this, ch, s] (int dir)
                {
                    if (frozen) return;
                    if (! processor.pattern[ch][s]) return;
                    processor.setStepVelocity (ch, s,
                        processor.getStepVelocity (ch, s) + (float) dir * 0.10f);
                    stepButtons[ch][s]->setVelocity (processor.getStepVelocity (ch, s));
                };
                // v14: drop a sample on a step — it fills an open
                // Samples slot for this lane, and the lane plays it
                // when the lane has no sample picked.
                b->onDropFiles = [this, ch] (const juce::StringArray& files)
                {
                    int first = processor.loadSamplesIntoFirstOpenSlot (ch, files);
                    if (first >= 0 && processor.getActiveSample (ch) < 0)
                        processor.selectSample (ch, first);
                    refreshSampleSlots();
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

            // v7 Samples page: 16 storage boxes per channel. Drop a
            // file on a box to load it, click a filled box to hear it.
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
            {
                auto b = std::make_unique<SampleSlotButton>();
                b->setButtonText (juce::String (sl + 1));
                b->setTooltip ("Drop a sample here. Click a filled box to hear it.");
                b->onClick = [this, ch, sl]
                {
                    if (processor.hasSample (ch, sl))
                        processor.triggerPreview (ch, sl);
                };
                // v11: right-click a filled box asks first (inline
                // Delete menu) — it never deletes on its own. An empty
                // box has nothing to delete, so it stays silent.
                b->onRightClick = [this, ch, sl]
                {
                    if (frozen) return;
                    if (! processor.hasSample (ch, sl)) return;
                    showDeleteMenu (sampleSlotButtons[ch][sl].get(), [this, ch, sl]
                    {
                        if (frozen) return;
                        processor.clearSample (ch, sl);
                        refreshSampleSlots();
                    });
                };
                // v11: drop N files and they fill slots in order from
                // this box (10 snares on box 1 fill boxes 1-10).
                b->onDropFiles = [this, ch, sl] (const juce::StringArray& files)
                {
                    processor.loadSamplesIntoSlots (ch, sl, files);
                    refreshSampleSlots();
                };
                addAndMakeVisible (b.get());
                b->setVisible (false); // sequencer page shows first
                sampleSlotButtons[ch][sl] = std::move (b);
            }
        }

        // v13 808 lane header controls.
        label808.setText ("808", juce::dontSendNotification);
        label808.setFont (juce::Font (13.0f).boldened());
        // v13: the 808 label reads as a lane header chip, like the
        // drum channel labels — same button colour, white text.
        label808.setColour (juce::Label::backgroundColourId,
            juce::LookAndFeel::getDefaultLookAndFeel().findColour (
                juce::TextButton::buttonColourId));
        label808.setColour (juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible (label808);
        static const char* rootNames[12] = { "C", "C#", "D", "D#", "E", "F",
                                             "F#", "G", "G#", "A", "A#", "B" };
        for (int i = 0; i < 12; ++i)
            scaleRootBox.addItem (rootNames[i], i + 1);
        scaleRootBox.setSelectedId (processor.get808ScaleRoot() + 1, juce::dontSendNotification);
        scaleRootBox.onChange = [this]
        {
            processor.set808Scale (scaleRootBox.getSelectedId() - 1, processor.get808ScaleType());
            refresh808();
        };
        addAndMakeVisible (scaleRootBox);
        scaleTypeBox.addItem ("Major", 1);
        scaleTypeBox.addItem ("Minor", 2);
        scaleTypeBox.setSelectedId (processor.get808ScaleType() + 1, juce::dontSendNotification);
        scaleTypeBox.onChange = [this]
        {
            processor.set808Scale (processor.get808ScaleRoot(), scaleTypeBox.getSelectedId() - 1);
            refresh808();
        };
        addAndMakeVisible (scaleTypeBox);
        octaveMinusButton.setButtonText ("-");
        octaveMinusButton.onClick = [this]
        {
            processor.set808OctaveView (processor.get808OctaveView() - 1);
            refresh808();
        };
        addAndMakeVisible (octaveMinusButton);
        octavePlusButton.setButtonText ("+");
        octavePlusButton.onClick = [this]
        {
            processor.set808OctaveView (processor.get808OctaveView() + 1);
            refresh808();
        };
        addAndMakeVisible (octavePlusButton);
        octaveLabel808.setFont (juce::Font (11.0f));
        addAndMakeVisible (octaveLabel808);
        collapse808Button.setButtonText ("^");
        collapse808Button.setTooltip ("Hide the 808 strip");
        collapse808Button.onClick = [this] { toggle808Strip(); };
        addAndMakeVisible (collapse808Button);
        fullRollButton.setButtonText ("FULL ROLL");
        fullRollButton.onClick = [this] { openFullRoll(); };
        addAndMakeVisible (fullRollButton);
        drag808Button.setButtonText ("DRAG 808");
        drag808Button.setTooltip ("Drag onto a Studio One track to drop the 808 lane as MIDI");
        drag808Button.onDragStart = [this] { start808Drag(); };
        addAndMakeVisible (drag808Button);
        mixFxButton.setButtonText ("MIX FX");
        mixFxButton.setTooltip ("EQ and compression for each drum part");
        mixFxButton.onClick = [this] { showMixFxPanel(); };
        addAndMakeVisible (mixFxButton);
        stripToggleButton.setButtonText ("808");
        stripToggleButton.setClickingTogglesState (true);
        stripToggleButton.setToggleState (true, juce::dontSendNotification);
        stripToggleButton.setTooltip ("Show or hide the 808 lane");
        stripToggleButton.onClick = [this] { toggle808Strip(); };
        addAndMakeVisible (stripToggleButton);

        // v13 docked 808 strip (shows on startup) + full roll overlay.
        strip808.onChanged = [this] { refresh808(); };
        strip808.onNoteMenu = [this] (int step) { show808NoteMenu (step, &strip808); };
        addAndMakeVisible (strip808);
        fullRollStrip.onChanged = [this] { refresh808(); };
        fullRollStrip.onNoteMenu = [this] (int step) { show808NoteMenu (step, &fullRollStrip); };
        fullRollOverlay.addAndMakeVisible (fullRollStrip);
        fullRollCloseButton.setButtonText ("X");
        fullRollCloseButton.onClick = [this] { closeFullRoll(); };
        fullRollOverlay.addAndMakeVisible (fullRollCloseButton);
        addAndMakeVisible (fullRollOverlay);
        fullRollOverlay.setVisible (false);

        // v13 Mix FX panel (closed on open) + step menu.
        mixFxPanel.onChanged = [this] { refresh808(); };
        addAndMakeVisible (mixFxPanel);
        mixFxPanel.setVisible (false);
        stepMenu.onChanged = [this] { refreshSteps(); refresh808(); };
        stepMenu.onClose = [this] { stepMenu.setVisible (false); };
        addAndMakeVisible (stepMenu);
        stepMenu.setVisible (false);

        // v13 channel reorder grips.
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            auto g = std::make_unique<ReorderGrip>();
            g->channel = ch;
            g->onDragToRow = [this, ch] (int row) { moveChannelToRow (ch, row); };
            addAndMakeVisible (g.get());
            reorderGrips[ch] = std::move (g);
        }

        refreshSteps();
        refreshSampleSlots();
        refresh808();
        showPage (false);
        updateSlotButtons();
        lastSeenSlot = processor.getCurrentSlot();
        startTimer (100); // pick up slot switches from MIDI trigger notes
        setSize (1120, 600);
    }

    void paint (juce::Graphics& g) override
    {
        // The editor must paint its own background: without this the plugin
        // window can show up blank in some hosts.
        g.fillAll (juce::Colour (0xFF1B1B1B));
        g.setColour (juce::Colour (0xFFFF7A1A));
        g.fillRect (0, 0, getWidth(), 3);
        // v13: a divider line separates the drum grid from the 808 lane.
        if (strip808Open)
        {
            g.setColour (juce::Colour (0xFF333333));
            g.drawLine (0.0f, 455.0f, (float) getWidth(), 455.0f, 1.0f);
        }
    }

    void resized() override
    {
        // v7 tabs take the top 28 px; every row below shifts down.
        sequencerTabButton.setBounds (10, 4, 110, 24);
        samplesTabButton.setBounds (124, 4, 110, 24);
        slotLabel.setBounds (10, 36, 40, 24);
        for (int sl = 0; sl < kNumSlots; ++sl)
            slotButtons[sl].setBounds (55 + sl * 36, 36, 32, 24);
        slotHint.setBounds (275, 36, 110, 24);
        syncLabel.setBounds (395, 36, 45, 24);
        syncBox.setBounds (445, 36, 100, 24);

        playButton.setBounds (10, 72, 90, 30);
        masterSlider.setBounds (150, 72, 170, 30);
        autoplayButton.setBounds (340, 72, 110, 30);
        midiDragButton.setBounds (860, 72, 110, 30);
        clearButton.setBounds (980, 72, 90, 30);
        freezeButton.setBounds (700, 72, 90, 30);
        mixFxButton.setBounds (570, 72, 120, 30);
        stripToggleButton.setBounds (800, 72, 56, 30);
        volHeader.setBounds (993, 100, 80, 16);

        // v13: rows lay out in the channel order — a dragged channel
        // moves its whole row (label, output, pattern, steps, mute,
        // volume, sample boxes, grip).
        for (int disp = 0; disp < kNumChannels; ++disp)
        {
            int ch = processor.channelOrder[disp];
            int y = 118 + disp * 42;
            reorderGrips[ch]->setBounds (1, y + 6, 9, 28);
            labels[ch].setBounds (10, y, 50, 40);
            outputBoxes[ch].setBounds (62, y, 120, 40);
            patternButtons[ch].setBounds (184, y, 88, 40);
            for (int s = 0; s < kNumSteps; ++s)
                if (stepButtons[ch][s] != nullptr)
                    stepButtons[ch][s]->setBounds (280 + s * 21, y, 20, 40);
            muteButtons[ch].setBounds (958, y, 30, 40);
            volSliders[ch].setBounds (993, y, 80, 40);
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
                if (sampleSlotButtons[ch][sl] != nullptr)
                    sampleSlotButtons[ch][sl]->setBounds (280 + sl * 21, y, 20, 40);
        }

        // v14: the 808 controls sit in the strip's own row area
        // (two rows, left and right of the strip), so they read as
        // part of the 808 lane, not the drum machine. The strip's
        // step columns still start at 280 (note-name gutter at 236).
        label808.setBounds (10, 506, 40, 24);
        scaleRootBox.setBounds (56, 506, 64, 24);
        scaleTypeBox.setBounds (124, 506, 76, 24);
        octaveMinusButton.setBounds (10, 536, 28, 24);
        octavePlusButton.setBounds (42, 536, 28, 24);
        octaveLabel808.setBounds (74, 536, 50, 24);
        fullRollButton.setBounds (960, 506, 80, 24);
        drag808Button.setBounds (960, 536, 110, 24);
        collapse808Button.setBounds (1080, 506, 30, 24);
        strip808.setBounds (236, 484, strip808.stripWidth(), strip808.stripHeight());
        // Full roll overlay + Mix FX panel.
        fullRollOverlay.setBounds (80, 130, 960, 200);
        fullRollCloseButton.setBounds (920, 6, 30, 22);
        fullRollStrip.setBounds (10, 36, fullRollStrip.stripWidth(), fullRollStrip.stripHeight());
        mixFxPanel.setBounds (596, 40, 524, 272);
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
    // v11: also disarm CLEAR — an armed CLEAR that is not confirmed
    // within 3 s goes back to plain CLEAR.
    void timerCallback() override
    {
        if (processor.getCurrentSlot() != lastSeenSlot)
            refreshSteps();

        processor.reclaimRetiredSamples();

        if (clearArmed
            && juce::Time::getMillisecondCounter() - clearArmedAt > 3000)
            disarmClear();

        // v13: keep the Mix FX bus labels in step with the output
        // pickers, and close the step menu / Mix FX panel once the
        // mouse has left both the control and the thing that opened
        // it. The full roll only closes on its own X button.
        mixFxPanel.refresh();
        if (stepMenu.isVisible() && ! stepMenu.isMouseOver (true))
        {
            bool overSource = false;
            if (! stepMenuIs808 && stepMenuChannel >= 0 && stepMenuStep >= 0)
                overSource = stepButtons[stepMenuChannel][stepMenuStep]->isMouseOver (true);
            else if (stepMenuIs808 && stepMenuStep >= 0)
                overSource = strip808.isMouseOver (true) || fullRollStrip.isMouseOver (true);
            if (! overSource)
                stepMenu.setVisible (false);
        }
        if (mixFxPanel.isVisible()
            && ! mixFxPanel.isMouseOver (true)
            && ! mixFxButton.isMouseOver (true))
            mixFxPanel.setVisible (false);

        juce::String want = processor.isWaitingForBeat() ? "WAIT"
            : processor.getPlayingState() ? "STOP" : "PLAY";
        if (playButton.getButtonText() != want)
            playButton.setButtonText (want);
    }

    // v11: CLEAR back to its resting state (plain text, panel grey).
    void disarmClear()
    {
        clearArmed = false;
        clearButton.setButtonText ("CLEAR");
        clearButton.setColour (juce::TextButton::buttonColourId,
                               juce::Colour (0xFF2A2A2A));
    }

    void updatePatternButton (int ch)
    {
        patternButtons[ch].setButtonText (processor.getPresetName (ch));
        if (patternPopup.isVisible() && popupChannel == ch)
            patternPopup.showFor (ch, processor.presetIndex[ch], getPresetNames (ch), true);
    }

    juce::StringArray getPresetNames (int ch) const
    {
        juce::StringArray names;
        for (int i = 0; i < processor.getPresetCount (ch); ++i)
            names.add (processor.getPresetRowName (ch, i));
        return names;
    }

    // FREEZE on: steps, CLEAR and preset changes stop. Play, BPM, master,
    // mute, volume and MIDI DRAG keep working — they never change
    // the pattern itself.
    void setFrozen (bool f)
    {
        frozen = f;
        // v11: freezing also disarms CLEAR — an armed CLEAR must not
        // survive into a state where the button is disabled.
        disarmClear();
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
        // v9 hover lock: while the list is open for one channel, a hover
        // on another PATTERN button never re-targets it. The list only
        // re-targets once it has closed (hidePatternPopupSoon re-opens
        // it for the button under the mouse). Moving inside the list
        // never changes the channel.
        if (patternPopup.isVisible())
        {
            if (popupChannel == ch)
                patternPopup.showFor (ch, processor.presetIndex[ch], getPresetNames (ch), true);
            return;
        }
        popupChannel = ch;
        patternPopup.onWheel = [this, ch] (int dir)
        {
            if (frozen) return;
            processor.stepPreset (ch, dir);
            refreshSteps();
        };
        int bx = patternButtons[ch].getX();
        int by = patternButtons[ch].getBottom() + 2;
        int height = 8 + processor.getPresetCount (ch) * 20;
        if (by + height > getHeight())
            by = patternButtons[ch].getY() - height - 2;
        patternPopup.setBounds (bx, by, 150, height);
        patternPopup.showFor (ch, processor.presetIndex[ch], getPresetNames (ch), true);
    }

    int getPopupChannel() const { return popupChannel; }
    int getPopupHoverRow() const { return patternPopup.getHoverRow(); }
    int getSamplePopupChannel() const { return samplePopupChannel; }

    void closePatternPopup()
    {
        patternPopup.setVisible (false);
        popupChannel = -1;
    }

    void closeSamplePopup()
    {
        samplePopup.setVisible (false);
        samplePopupChannel = -1;
    }

    // v9: right-click PATTERN opens a menu. Only a click on "Save
    // current pattern" saves, as the next Custom number (max 8).
    // v10: at the cap of 8 the item is greyed out and says why,
    // instead of silently doing nothing on the click.
    void showSavePatternMenu (int ch)
    {
        if (frozen) return;
        juce::PopupMenu menu;
        bool atCap = processor.getPresetCount (ch) >= 4 + kMaxCustomPresets;
        menu.addItem (1, atCap ? "Save current pattern (8 saved — delete one first)"
                               : "Save current pattern", ! atCap);
        juce::Component::SafePointer<TrapboxEditor> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&patternButtons[ch]),
            [safe, ch] (int result)
            {
                if (safe == nullptr || result != 1 || safe->frozen) return;
                if (safe->processor.saveCurrentPatternAsCustom (ch))
                {
                    safe->refreshSteps();
                    safe->showPatternPopup (ch);
                }
            });
    }

    // v7 pages: sequencer controls hide on the Samples page, sample
    // boxes hide on the sequencer page. Tabs, transport and the drum
    // name buttons stay on both pages.
    void showPage (bool samples)
    {
        samplesPage = samples;
        sequencerTabButton.setColour (juce::TextButton::buttonColourId,
            samples ? juce::Colour (0xFF2A2A2A) : juce::Colour (0xFFFF7A1A));
        samplesTabButton.setColour (juce::TextButton::buttonColourId,
            samples ? juce::Colour (0xFFFF7A1A) : juce::Colour (0xFF2A2A2A));
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            patternButtons[ch].setVisible (! samples);
            outputBoxes[ch].setVisible (! samples);
            for (int s = 0; s < kNumSteps; ++s)
                if (stepButtons[ch][s] != nullptr)
                    stepButtons[ch][s]->setVisible (! samples);
            muteButtons[ch].setVisible (! samples);
            volSliders[ch].setVisible (! samples);
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
                if (sampleSlotButtons[ch][sl] != nullptr)
                    sampleSlotButtons[ch][sl]->setVisible (samples);
        }
        volHeader.setVisible (! samples);
        // v14: a tab switch clears BOTH popups — a sample list left
        // open never lingers on the other page.
        patternPopup.setVisible (false);
        popupChannel = -1;
        samplePopup.setVisible (false);
        samplePopupChannel = -1;
    }

    void refreshSampleSlots()
    {
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
            {
                auto* b = sampleSlotButtons[ch][sl].get();
                if (b == nullptr) continue;
                bool filled = processor.hasSample (ch, sl);
                juce::String name = processor.getSampleSlotName (ch, sl);
                b->setButtonText (filled ? name.substring (0, 8)
                                         : juce::String (sl + 1));
                b->setTooltip (filled ? name
                                      : "Drop a sample here. Click a filled box to hear it.");
                b->setColour (juce::TextButton::buttonColourId,
                    filled ? juce::Colour (0xFF8A4B12) : juce::Colour (0xFF242424));
                // The picked sound for the channel gets white text.
                b->setColour (juce::TextButton::textColourOffId,
                    processor.getActiveSample (ch) == sl ? juce::Colours::white
                                                         : juce::Colours::grey);
            }
        }
    }

    void showSamplePopup (int ch)
    {
        // v9 hover lock, as for the preset list: while it is open for
        // one channel, a hover on another drum name never re-targets it.
        if (samplePopup.isVisible())
        {
            if (samplePopupChannel == ch)
                samplePopup.showFor (ch, processor.getSampleRowForActive (ch),
                                     processor.getSampleNames (ch), false);
            return;
        }
        samplePopupChannel = ch;
        samplePopup.onWheel = [this, ch] (int dir)
        {
            processor.stepSample (ch, dir);
            refreshSampleSlots();
        };
        int bx = labels[ch].getX();
        int by = labels[ch].getBottom() + 2;
        int height = 8 + processor.getSampleNames (ch).size() * 20;
        if (by + height > getHeight())
            by = labels[ch].getY() - height - 2;
        samplePopup.setBounds (bx, by, 140, height);
        samplePopup.showFor (ch, processor.getSampleRowForActive (ch),
                             processor.getSampleNames (ch), false);
    }

    void hideSamplePopupSoon()
    {
        juce::Component::SafePointer<TrapboxEditor> safe (this);
        juce::Timer::callAfterDelay (50, [safe]
        {
            if (safe == nullptr || ! safe->samplePopup.isVisible())
                return;
            int ch = safe->samplePopupChannel;
            if (ch < 0)
                return;
            bool overButton = safe->labels[ch].isMouseOver (true);
            bool overPopup = safe->samplePopup.isMouseOver (true);
            if (overButton || overPopup)
                return;
            // Closed: re-target at once if the mouse landed on another
            // drum name button.
            safe->closeSamplePopup();
            for (int i = 0; i < kNumChannels; ++i)
            {
                if (safe->labels[i].isMouseOver (true))
                {
                    safe->showSamplePopup (i);
                    break;
                }
            }
        });
    }

    // The hide timer's decision, with the hover state passed in so it
    // can be tested without a real mouse: overButton = the mouse is
    // over the button that opened the list, overPopup = over the open
    // list, overOther = the channel of another PATTERN button under the
    // mouse, or -1 when there is none.
    void hidePatternPopupCheck (bool overButton, bool overPopup, int overOther)
    {
        if (! patternPopup.isVisible())
            return;
        if (popupChannel < 0)
            return;
        if (overButton || overPopup)
            return;
        // Closed: re-target at once if the mouse landed on another
        // PATTERN button. Moving inside the list never reaches here,
        // so the channel only changes on a real button hover.
        closePatternPopup();
        if (overOther >= 0)
            showPatternPopup (overOther);
    }

    // Hide only once the mouse has left both the button and the list,
    // so moving between them never flickers the list away.
    void hidePatternPopupSoon()
    {
        juce::Component::SafePointer<TrapboxEditor> safe (this);
        juce::Timer::callAfterDelay (50, [safe]
        {
            if (safe == nullptr || ! safe->patternPopup.isVisible())
                return;
            int ch = safe->popupChannel;
            if (ch < 0)
                return;
            int overOther = -1;
            for (int i = 0; i < kNumChannels; ++i)
            {
                if (safe->patternButtons[i].isMouseOver (true))
                {
                    overOther = i;
                    break;
                }
            }
            safe->hidePatternPopupCheck (
                safe->patternButtons[ch].isMouseOver (true),
                safe->patternPopup.isMouseOver (true), overOther);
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

    // v13: write the 808 lane to a temp .mid file and drag it.
    void start808Drag()
    {
        auto file = processor.write808MidiFile();
        if (file.existsAsFile())
            juce::DragAndDropContainer::performExternalDragDropOfFiles (
                { file.getFullPathName() }, false, this);
    }

    // v13: refresh the 808 strip, the full roll, the scale/octave
    // readouts, and the Mix FX bus labels after any 808 or routing
    // change (including a state load).
    void refresh808()
    {
        scaleRootBox.setSelectedId (processor.get808ScaleRoot() + 1, juce::dontSendNotification);
        scaleTypeBox.setSelectedId (processor.get808ScaleType() + 1, juce::dontSendNotification);
        octaveLabel808.setText ("Oct " + juce::String (processor.get808OctaveView()),
                                juce::dontSendNotification);
        // v14: the 808 chip shows a star when the lane plays a loaded
        // sample instead of the built-in synth (the name is the tooltip).
        label808.setText (processor.has808Sample() ? "808*" : "808",
                          juce::dontSendNotification);
        label808.setTooltip (processor.has808Sample()
            ? "808 sample: " + processor.get808SampleName()
            : "808 lane — drop a WAV on the strip to play a sample");
        strip808.refresh();
        fullRollStrip.refresh();
        mixFxPanel.refresh();
    }

    // v13: right-click a drum step opens the step menu above it.
    void showStepMenu (int ch, int s)
    {
        stepMenuChannel = ch;
        stepMenuStep = s;
        stepMenuIs808 = false;
        stepMenu.showDrum (ch, s);
        int bx = stepButtons[ch][s]->getX();
        int by = stepButtons[ch][s]->getY();
        int w = 180, h = 34;
        int x = juce::jlimit (0, getWidth() - w, bx + 20 - w / 2);
        int y = by - h - 10;
        if (y < 0) y = stepButtons[ch][s]->getBottom() + 10;
        stepMenu.setBounds (x, y, w, h);
        stepMenu.toFront (true);
    }

    // v14: right-click an 808 note opens the note menu over the note
    // that was clicked, in whichever strip it sits in. The menu's
    // bottom edge overlaps the strip (it never leaves a gap between
    // the menu and the strip), so the mouse travels from the note to
    // any menu item — including Split at the bottom — without ever
    // sitting over neither the menu nor a strip, which is what made
    // the hover auto-close fire (item 12). The auto-close itself
    // stays: move off the menu and both strips and it still closes.
    void show808NoteMenu (int step, Strip808* sourceStrip = nullptr)
    {
        stepMenuChannel = -1;
        stepMenuStep = step;
        stepMenuIs808 = true;
        stepMenu.showNote808 (step);
        auto* src = sourceStrip != nullptr ? sourceStrip : &strip808;
        auto b = src->blockFor (step);
        auto sp = getLocalPoint (src, juce::Point<int> (0, 0));
        int w = 220, h = 244;
        int x = juce::jlimit (0, getWidth() - w, sp.x + b.getCentreX() - w / 2);
        // The menu bottom sits just above the note's top edge, but
        // never above the strip's top edge + 8 — so the menu always
        // overlaps the strip and the path up from the note never
        // crosses open space.
        int noteTop = sp.y + b.getY();
        int menuBottom = juce::jmax (noteTop - 2, sp.y + 8);
        int y = juce::jmax (0, menuBottom - h);
        stepMenu.setBounds (x, y, w, h);
        stepMenu.toFront (true);
    }

    // v13: drag a channel's grip to move its row up or down. The
    // order is display only — the drum sound, MIDI note, and bus
    // stay with the channel.
    void moveChannelToRow (int ch, int targetRow)
    {
        int cur = -1;
        for (int i = 0; i < kNumChannels; ++i)
            if (processor.channelOrder[i] == ch) cur = i;
        if (cur < 0 || cur == targetRow) return;
        int tmp = processor.channelOrder[cur];
        if (targetRow > cur)
            for (int i = cur; i < targetRow; ++i)
                processor.channelOrder[i] = processor.channelOrder[i + 1];
        else
            for (int i = cur; i > targetRow; --i)
                processor.channelOrder[i] = processor.channelOrder[i - 1];
        processor.channelOrder[targetRow] = tmp;
        resized();
        repaint();
    }

    // v13: show or hide the 808 lane. The strip shows on startup.
    void toggle808Strip()
    {
        strip808Open = ! strip808Open;
        stripToggleButton.setToggleState (strip808Open, juce::dontSendNotification);
        label808.setVisible (strip808Open);
        scaleRootBox.setVisible (strip808Open);
        scaleTypeBox.setVisible (strip808Open);
        octaveMinusButton.setVisible (strip808Open);
        octavePlusButton.setVisible (strip808Open);
        octaveLabel808.setVisible (strip808Open);
        collapse808Button.setVisible (strip808Open);
        fullRollButton.setVisible (strip808Open);
        drag808Button.setVisible (strip808Open);
        strip808.setVisible (strip808Open);
        if (! strip808Open) closeFullRoll();
        setSize (1120, strip808Open ? 600 : 468);
    }

    void openFullRoll()
    {
        fullRollOverlay.setVisible (true);
        fullRollOverlay.toFront (true);
        fullRollStrip.refresh();
    }

    void closeFullRoll()
    {
        fullRollOverlay.setVisible (false);
    }

    void showMixFxPanel()
    {
        mixFxPanel.setVisible (true);
        mixFxPanel.toFront (true);
        mixFxPanel.refresh();
    }

    // v8: the step button paints its own fill from its velocity, so
    // this just syncs the velocity and repaints.
    void updateStepColour (int ch, int s)
    {
        auto* b = stepButtons[ch][s].get();
        if (b == nullptr) return;
        b->setVelocity (processor.getStepVelocity (ch, s));
    }

private:
    // v13 members first: the init list constructs them in this order.
    Strip808 strip808;
    Strip808 fullRollStrip;
    MixFxPanel mixFxPanel;
    StepMenuPopup stepMenu;
    TrapboxProcessor& processor;
    juce::Label volHeader, slotLabel, slotHint, syncLabel;
    juce::ComboBox syncBox;
    juce::TextButton playButton, clearButton, freezeButton;
    juce::TextButton sequencerTabButton, samplesTabButton;
    bool samplesPage = false;
    std::array<SlotButton, kNumSlots> slotButtons;
    int lastSeenSlot = 0;
    MidiDragButton midiDragButton;
    PatternListPopup patternPopup;
    int popupChannel = -1;
    PatternListPopup samplePopup;
    int samplePopupChannel = -1;
    bool frozen = false;
    // v11: CLEAR arm state — first click arms, second click clears.
    bool clearArmed = false;
    juce::uint32 clearArmedAt = 0;
    juce::Slider masterSlider;
    std::array<PatternButton, kNumChannels> labels;
    std::array<PatternButton, kNumChannels> patternButtons;
    std::array<std::array<std::unique_ptr<StepButton>, kNumSteps>, kNumChannels> stepButtons;
    std::array<juce::ComboBox, kNumChannels> outputBoxes;
    std::array<std::array<std::unique_ptr<SampleSlotButton>, kMaxSamplesPerChannel>, kNumChannels> sampleSlotButtons;
    std::array<juce::TextButton, kNumChannels> muteButtons;
    std::array<juce::Slider, kNumChannels> volSliders;
    std::unique_ptr<ButtonAttachment> playAttachment;
    std::unique_ptr<ButtonAttachment> autoplayAttachment;
    std::unique_ptr<ComboBoxAttachment> syncAttachment;
    std::unique_ptr<SliderAttachment> masterAttachment;
    std::array<std::unique_ptr<ButtonAttachment>, kNumChannels> muteAttachments;
    std::array<std::unique_ptr<SliderAttachment>, kNumChannels> volAttachments;
    std::array<std::unique_ptr<ComboBoxAttachment>, kNumChannels> outAttachments;
    // v13 808 lane + Mix FX + step menu + reorder.
    juce::Component fullRollOverlay;
    juce::TextButton fullRollCloseButton;
    juce::Label label808, octaveLabel808;
    juce::ComboBox scaleRootBox, scaleTypeBox;
    juce::TextButton octaveMinusButton, octavePlusButton;
    juce::TextButton autoplayButton;
    juce::TextButton collapse808Button, fullRollButton, mixFxButton, stripToggleButton;
    MidiDragButton drag808Button;
    std::array<std::unique_ptr<ReorderGrip>, kNumChannels> reorderGrips;
    bool strip808Open = true;
    int stepMenuChannel = -1, stepMenuStep = -1;
    bool stepMenuIs808 = false;
};

juce::AudioProcessorEditor* TrapboxProcessor::createEditor()
{
    return new TrapboxEditor (*this);
}

void TrapboxProcessor::setStateInformation (const void* data, int size)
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
                    // v8: velocities (old sessions have no v rows: the
                    // constructor default of 1.0 stands).
                    auto vrow = slots->getStringAttribute (
                        "v" + juce::String (sl) + "ch" + juce::String (ch));
                    if (vrow.isNotEmpty())
                        velocitiesFromString (vrow, slotVelocities[sl][ch]);
                }
            }
            int sl = slots->getIntAttribute ("current", 0);
            currentSlot = 0;
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                for (int s = 0; s < kNumSteps; ++s)
                {
                    pattern[ch][s] = slotPatterns[juce::jlimit (0, kNumSlots - 1, sl)][ch][s];
                    velocity[ch][s] = slotVelocities[juce::jlimit (0, kNumSlots - 1, sl)][ch][s];
                }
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

        // v13: the 808 lane, drum splits, scale, octave view,
        // channel order. Old sessions have no 808 element: the lane
        // starts empty and the defaults stand.
        if (auto* e808 = xml->getChildByName ("808"))
        {
            scaleRoot = juce::jlimit (0, 11, e808->getIntAttribute ("scaleRoot", 0));
            scaleType = juce::jlimit (0, 1, e808->getIntAttribute ("scaleType", 1));
            octaveView = juce::jlimit (0, 8, e808->getIntAttribute ("octaveView", 2));
            juce::StringArray orderParts;
            orderParts.addTokens (e808->getStringAttribute ("order", ""), ",", "");
            if (orderParts.size() == kNumChannels)
            {
                bool seen[8] = {};
                bool ok = true;
                for (int i = 0; i < kNumChannels; ++i)
                {
                    int v = orderParts[i].getIntValue();
                    if (v < 0 || v >= kNumChannels || seen[v]) { ok = false; break; }
                    seen[v] = true;
                    channelOrder[i] = v;
                }
                if (! ok)
                    for (int i = 0; i < kNumChannels; ++i) channelOrder[i] = i;
            }
            for (int sl = 0; sl < kNumSlots; ++sl)
            {
                for (int ch = 0; ch < kNumChannels; ++ch)
                {
                    juce::StringArray parts;
                    parts.addTokens (e808->getStringAttribute (
                        "d" + juce::String (sl) + "ch" + juce::String (ch)), ",", "");
                    for (int s = 0; s < kNumSteps && s < parts.size(); ++s)
                        slotDrumSplit[sl][ch][s] = juce::jlimit (0, 3, parts[s].getIntValue());
                }
                juce::StringArray steps;
                steps.addTokens (e808->getStringAttribute ("s" + juce::String (sl)), ";", "");
                for (int s = 0; s < kNumSteps && s < steps.size(); ++s)
                {
                    juce::StringArray f;
                    f.addTokens (steps[s], ",", "");
                    if (f.size() < 12) continue;
                    Note808 n;
                    n.on = f[0].getIntValue() != 0;
                    n.midi = juce::jlimit (12, 108, f[1].getIntValue());
                    n.offScale = f[2].getIntValue() != 0;
                    n.lengthSteps = juce::jlimit (0.05f, 5.0f, f[3].getFloatValue());
                    n.dive = juce::jlimit (-12, 12, f[4].getIntValue());
                    n.diveTimeMs = juce::jlimit (1.0f, 500.0f, f[5].getFloatValue());
                    n.attack = juce::jlimit (0.001f, 2.0f, f[6].getFloatValue());
                    n.decay = juce::jlimit (0.001f, 5.0f, f[7].getFloatValue());
                    n.sustain = juce::jlimit (0.0f, 1.0f, f[8].getFloatValue());
                    n.release = juce::jlimit (0.001f, 5.0f, f[9].getFloatValue());
                    n.startTrim = juce::jlimit (0.0f, 0.9f, f[10].getFloatValue());
                    n.split = juce::jlimit (0, 3, f[11].getIntValue());
                    slot808[sl][s] = n;
                }
            }
            // The live view follows the current slot.
            int cur = juce::jlimit (0, kNumSlots - 1, currentSlot);
            for (int s = 0; s < kNumSteps; ++s)
                note808[s] = slot808[cur][s];
            for (int ch = 0; ch < kNumChannels; ++ch)
                for (int s = 0; s < kNumSteps; ++s)
                    drumSplit[ch][s] = slotDrumSplit[cur][ch][s];
            // v14: the 808 lane's own sample. Old sessions have none:
            // the lane stays on the built-in synth.
            clear808Sample();
            if (e808->hasAttribute ("s808data"))
            {
                juce::MemoryBlock mb;
                {
                    juce::MemoryOutputStream mos (mb, false);
                    if (juce::Base64::convertFromBase64 (
                            mos, e808->getStringAttribute ("s808data")))
                    {
                        juce::MemoryInputStream* mis = new juce::MemoryInputStream (
                            mb.getData(), mb.getSize(), false);
                        juce::WavAudioFormat wav;
                        std::unique_ptr<juce::AudioFormatReader> reader (
                            wav.createReaderFor (mis, true));
                        if (reader != nullptr)
                        {
                            auto* s = new StoredSample();
                            s->name = e808->getStringAttribute ("s808name");
                            s->sampleRate = e808->getDoubleAttribute ("s808sr", reader->sampleRate);
                            s->buffer.setSize ((int) reader->numChannels,
                                               (int) reader->lengthInSamples);
                            reader->read (&s->buffer, 0, (int) reader->lengthInSamples, 0, true, true);
                            if (! s->isEmpty())
                            {
                                name808 = s->name;
                                retire (sample808.exchange (s, std::memory_order_acq_rel));
                            }
                            else
                            {
                                delete s;
                            }
                        }
                    }
                }
            }
        }

        // v7: custom presets. Old sessions have no CUSTOMS: the lists
        // reset to empty. A fresh state replaces the old customs.
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            customPatterns[ch].clear();
            nextCustomNumber[ch] = 0;
        }
        if (auto* customs = xml->getChildByName ("CUSTOMS"))
        {
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                nextCustomNumber[ch] = customs->getIntAttribute (
                    "ch" + juce::String (ch) + "next", 0);
                for (int i = 0; i < kMaxCustomPresets; ++i)
                {
                    juce::String key = "ch" + juce::String (ch) + "pat" + juce::String (i);
                    if (! customs->hasAttribute (key))
                        break;
                    CustomPreset cp;
                    cp.number = customs->getIntAttribute (
                        "ch" + juce::String (ch) + "num" + juce::String (i), i + 1);
                    auto row = customs->getStringAttribute (key);
                    for (int s = 0; s < kNumSteps && s < row.length(); ++s)
                        cp.steps[s] = (row[s] == '1');
                    auto vrow = customs->getStringAttribute (
                        "ch" + juce::String (ch) + "vel" + juce::String (i));
                    if (vrow.isNotEmpty())
                        velocitiesFromString (vrow, cp.velocities);
                    else
                        for (int s = 0; s < kNumSteps; ++s)
                            cp.velocities[s] = 1.0f;
                    customPatterns[ch].push_back (cp);
                }
            }
        }

        // v7: stored samples. Old sessions have no SAMPLES: the bank
        // resets to empty and every channel plays the built-in kit.
        for (int ch = 0; ch < kNumChannels; ++ch)
        {
            activeSample[ch].store (-1);
            for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
                retire (bank[ch][sl].exchange (nullptr, std::memory_order_acq_rel));
        }
        if (auto* smp = xml->getChildByName ("SAMPLES"))
        {
            for (int ch = 0; ch < kNumChannels; ++ch)
            {
                int act = smp->getIntAttribute ("ch" + juce::String (ch) + "active", -1);
                if (act >= 0 && act < kMaxSamplesPerChannel)
                    activeSample[ch].store (act);
                for (int sl = 0; sl < kMaxSamplesPerChannel; ++sl)
                {
                    juce::String key = "ch" + juce::String (ch) + "s" + juce::String (sl);
                    if (! smp->hasAttribute (key + "data"))
                        continue;
                    juce::MemoryBlock mb;
                    {
                        juce::MemoryOutputStream mos (mb, false);
                        if (! juce::Base64::convertFromBase64 (
                                mos, smp->getStringAttribute (key + "data")))
                            continue;
                    }
                    juce::MemoryInputStream* mis = new juce::MemoryInputStream (
                        mb.getData(), mb.getSize(), false);
                    juce::WavAudioFormat wav;
                    // The reader owns the stream: it deletes it, so the
                    // stream must be heap-allocated, never a stack object.
                    std::unique_ptr<juce::AudioFormatReader> reader (
                        wav.createReaderFor (mis, true));
                    if (reader == nullptr)
                        continue;
                    auto* s = new StoredSample();
                    s->name = smp->getStringAttribute (key + "name");
                    s->sampleRate = smp->getDoubleAttribute (key + "sr", reader->sampleRate);
                    s->buffer.setSize ((int) reader->numChannels,
                                       (int) reader->lengthInSamples);
                    reader->read (&s->buffer, 0, (int) reader->lengthInSamples, 0, true, true);
                    if (s->isEmpty())
                    {
                        delete s;
                        continue;
                    }
                    retire (bank[ch][sl].exchange (s, std::memory_order_acq_rel));
                }
            }
        }

        if (auto* ed = dynamic_cast<TrapboxEditor*> (getActiveEditor()))
        {
            ed->refreshSteps();
            ed->refreshSampleSlots();
            ed->refresh808(); // v13: 808 lane, scale, channel order
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TrapboxProcessor();
}
