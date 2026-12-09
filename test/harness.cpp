// Trapbox v13 harness: a fake DAW playhead drives the processor
// through processBlock, and the tests listen to the output to prove the
// behaviours: quantized start boundaries, pause freeze + resume resync,
// custom presets, the Samples tab (load, 30 s cut, pick, preview,
// session round-trip), and the v9 pitch-class slots (A-F, any octave).
// Usage: trapbox-test       -> audio tests (no display needed)
//        trapbox-test ui    -> editor render + hover-lock + trash tests (run under xvfb-run)

#include "../Trapbox.cpp"
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>

static constexpr double kSr = 44100.0;
static constexpr int kBlock = 512;
static constexpr double kBpm = 140.0;
static constexpr double kPpqPerBlock = (kBlock / kSr) * (kBpm / 60.0);

static int failures = 0;

static void check (bool ok, const char* name)
{
    std::printf ("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (! ok) ++failures;
}

static bool nearPpq (double got, double want, double tol = 0.05)
{
    return std::abs (got - want) <= tol;
}

// Fake Studio One: the test sets ppq + transport state, the processor
// reads them through getPlayHead() exactly like the real host.
struct FakePlayHead : juce::AudioPlayHead
{
    juce::AudioPlayHead::PositionInfo info;
    juce::Optional<juce::AudioPlayHead::PositionInfo> getPosition() const override
    {
        return info;
    }
};

struct Runner
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    double ppq = 0.0;
    bool hostPlaying = false;
    int64_t totalSamples = 0;
    juce::MidiBuffer pendingMidi;
    std::vector<double> onsets; // rising-edge onsets on Mix ch 0
    float prevSample = 0.0f;
    double lastOnsetPpq = -1e9; // refractory: one onset per hit

    void noteOn (int note)
    {
        pendingMidi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
    }

    // v11: a note-off for the same note (the MIDI gate).
    void noteOff (int note)
    {
        pendingMidi.addEvent (juce::MidiMessage::noteOff (1, note), 0);
    }

    Runner()
    {
        proc.setPlayHead (&ph);
        proc.prepareToPlay (kSr, kBlock);
        // Kick on every step, rest blank: every 16th triggers, so the
        // output onsets mark the step grid exactly.
        for (int s = 0; s < 16; ++s)
            proc.setStep (0, s, true);
        syncPlayhead();
    }

    void syncPlayhead()
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (kBpm);
        ph.info.setIsPlaying (hostPlaying);
    }

    void setPlaying (bool on)
    {
        proc.apvts.getParameter ("playing")->setValueNotifyingHost (on ? 1.0f : 0.0f);
    }

    void setQuant (int index) // 0 Beat, 1 = 1 Bar, 2 = 2 Bars, 3 = 4 Bars
    {
        proc.apvts.getParameter ("quant")->setValueNotifyingHost ((float) index / 3.0f);
    }

    // One block. Returns the peak |output| in the block, and records
    // the ppq of the first onset (sample > 0.15) into onsetPpq when set.
    float processBlock (double* onsetPpq)
    {
        syncPlayhead();
        double blockPpq = ppq;
        juce::AudioBuffer<float> buf (2, kBlock);
        buf.clear();
        proc.processBlock (buf, pendingMidi);
        pendingMidi.clear();
        float peak = 0.0f;
        for (int s = 0; s < kBlock; ++s)
        {
            float v = std::abs (buf.getSample (0, s));
            if (v > peak) peak = v;
            if (onsetPpq != nullptr && *onsetPpq < 0.0 && v > 0.15f)
                *onsetPpq = blockPpq + (s / kSr) * (kBpm / 60.0);
            if (prevSample <= 0.15f && v > 0.15f)
            {
                double o = blockPpq + (s / kSr) * (kBpm / 60.0);
                if (o - lastOnsetPpq > 1.0)
                {
                    onsets.push_back (o);
                    lastOnsetPpq = o;
                }
            }
            prevSample = v;
        }
        totalSamples += kBlock;
        if (hostPlaying)
            ppq += kPpqPerBlock;
        return peak;
    }

    // Render n blocks into one vector (channel 0), for sound comparison.
    std::vector<float> renderBlocks (int n)
    {
        std::vector<float> out;
        for (int i = 0; i < n; ++i)
        {
            syncPlayhead();
            juce::AudioBuffer<float> buf (2, kBlock);
            buf.clear();
            juce::MidiBuffer midi;
            proc.processBlock (buf, midi);
            for (int s = 0; s < kBlock; ++s)
                out.push_back (buf.getSample (0, s));
            totalSamples += kBlock;
            if (hostPlaying)
                ppq += kPpqPerBlock;
        }
        return out;
    }
};

static void testQuant (const char* name, int quantIndex, double startPpq, double wantOnset)
{
    Runner r;
    r.setQuant (quantIndex);
    r.ppq = startPpq;
    r.hostPlaying = true;
    r.setPlaying (true);
    double onset = -1.0;
    for (int b = 0; b < 500 && onset < 0.0; ++b)
        r.processBlock (&onset);
    std::printf ("  %s: first onset at ppq %.3f (want %.3f)\n", name, onset, wantOnset);
    check (onset >= 0.0 && nearPpq (onset, wantOnset), name);
}

static void testCustomPresets()
{
    TrapboxProcessor proc;
    proc.prepareToPlay (kSr, kBlock);
    // Kick: steps 0, 4, 8, 12 on.
    for (int s : { 0, 4, 8, 12 })
        proc.setStep (0, s, true);
    check (proc.getPresetCount (0) == 4, "customs: 4 rows before any save");
    check (proc.saveCurrentPatternAsCustom (0), "customs: save Custom 1");
    check (proc.getPresetCount (0) == 5, "customs: 5 rows after save");
    check (proc.getPresetName (0) == "Custom 1", "customs: button reads Custom 1");
    proc.clearPattern();
    check (! proc.pattern[0][0], "customs: clear wipes the pattern");
    proc.selectPreset (0, 4);
    check (proc.pattern[0][0] && proc.pattern[0][4] && ! proc.pattern[0][1],
           "customs: select Custom 1 restores the pattern");
    proc.selectPreset (0, 1); // built-in "Four"
    check (proc.saveCurrentPatternAsCustom (0), "customs: save Custom 2");
    check (proc.getPresetName (0) == "Custom 2", "customs: button reads Custom 2");
    proc.deleteCustomPreset (0, 4); // delete Custom 1
    check (proc.getPresetCount (0) == 5, "customs: 5 rows after delete");
    check (proc.getPresetRowName (0, 4) == "Custom 2", "customs: Custom 2 keeps its name");
    proc.deleteCustomPreset (0, 1); // built-ins never delete
    check (proc.getPresetCount (0) == 5, "customs: built-in delete is a no-op");
    // The cap: 8 customs max. Save up to the cap, the 9th save fails.
    {
        int before = (int) proc.customPatterns[0].size();
        while ((int) proc.customPatterns[0].size() < kMaxCustomPresets)
            check (proc.saveCurrentPatternAsCustom (0), "customs: save up to the cap");
        check (proc.getPresetCount (0) == 4 + kMaxCustomPresets,
               "customs: 8 customs is the cap");
        check (! proc.saveCurrentPatternAsCustom (0),
               "customs: 9th save fails at the cap");
        (void) before;
    }
    // State round-trip: save state, load into a fresh processor.
    juce::MemoryBlock state;
    proc.getStateInformation (state);
    TrapboxProcessor proc2;
    proc2.prepareToPlay (kSr, kBlock);
    proc2.setStateInformation (state.getData(), (int) state.getSize());
    check (proc2.getPresetCount (0) == 4 + kMaxCustomPresets,
           "customs: survive a session reload");
    check (proc2.getPresetRowName (0, 4) == "Custom 2", "customs: name survives reload");
    proc2.selectPreset (0, 4);
    check (proc2.pattern[0][0] && proc2.pattern[0][4]
               && proc2.pattern[0][8] && proc2.pattern[0][12],
           "customs: pattern survives reload");
}

static void testSamples()
{
    TrapboxProcessor proc;
    proc.prepareToPlay (kSr, kBlock);
    juce::File kickFile ("/home/hatch/workspace/boom808-check/samples/kick.wav");
    check (kickFile.existsAsFile(), "samples: test wav exists");
    check (proc.loadSampleFromFile (0, 0, kickFile), "samples: load kick into slot 1");
    check (proc.hasSample (0, 0), "samples: slot 1 filled");
    check (proc.getSampleSlotName (0, 0) == "kick", "samples: slot name is kick");
    check (proc.getActiveSample (0) == -1, "samples: built-in is the default sound");
    check (proc.getSampleNames (0).size() == 2, "samples: picker lists Built-in + slot 1");
    proc.selectSample (0, 0);
    check (proc.getActiveSample (0) == 0, "samples: slot 1 is now the kick sound");
    // A missing file loads nothing.
    check (! proc.loadSampleFromFile (0, 2, juce::File ("/tmp/boom808-nope.wav")),
           "samples: missing file is rejected");
    // 30 s cap: a 40 s file is cut, not rejected.
    juce::File longFile ("/tmp/boom808-long-test.wav");
    {
        juce::WavAudioFormat wav;
        auto out = longFile.createOutputStream();
        std::unique_ptr<juce::AudioFormatWriter> w (
            wav.createWriterFor (out.release(), 44100.0, 1, 16, {}, 0));
        juce::AudioBuffer<float> buf (1, 44100);
        buf.clear();
        for (int i = 0; i < 40; ++i)
            w->writeFromAudioSampleBuffer (buf, 0, 44100);
    }
    check (proc.loadSampleFromFile (0, 1, longFile), "samples: load 40 s file");
    auto* s = proc.getBankSample (0, 1);
    check (s != nullptr && s->buffer.getNumSamples() == 30 * 44100,
           "samples: 40 s file is cut to 30 s");
    // The picked sound changes what the channel plays.
    Runner builtIn;
    builtIn.hostPlaying = true;
    builtIn.setPlaying (true);
    auto vBuiltIn = builtIn.renderBlocks (30);
    Runner picked;
    picked.proc.loadSampleFromFile (0, 0,
        juce::File ("/home/hatch/workspace/boom808-check/samples/snare.wav"));
    picked.proc.selectSample (0, 0);
    picked.hostPlaying = true;
    picked.setPlaying (true);
    auto vPicked = picked.renderBlocks (30);
    float maxDiff = 0.0f;
    for (size_t i = 0; i < vBuiltIn.size() && i < vPicked.size(); ++i)
        maxDiff = std::max (maxDiff, std::abs (vBuiltIn[i] - vPicked[i]));
    std::printf ("  samples: picked vs built-in max diff %.3f\n", maxDiff);
    check (maxDiff > 0.05f, "samples: picked sound changes the output");
    // Preview: a click on a filled box sounds while stopped.
    Runner stopped;
    stopped.proc.loadSampleFromFile (0, 0, kickFile);
    stopped.proc.triggerPreview (0, 0);
    float peak = 0.0f;
    for (int b = 0; b < 30; ++b)
        peak = std::max (peak, stopped.processBlock (nullptr));
    check (peak > 0.1f, "samples: preview sounds while stopped");
    // State round-trip: the sample, its name and the pick survive.
    juce::MemoryBlock state;
    proc.getStateInformation (state);
    TrapboxProcessor proc2;
    proc2.prepareToPlay (kSr, kBlock);
    proc2.setStateInformation (state.getData(), (int) state.getSize());
    check (proc2.hasSample (0, 0), "samples: slot survives a session reload");
    check (proc2.getSampleSlotName (0, 0) == "kick", "samples: name survives reload");
    check (proc2.getActiveSample (0) == 0, "samples: pick survives reload");
    auto* s2 = proc2.getBankSample (0, 1);
    check (s2 != nullptr && s2->buffer.getNumSamples() == 30 * 44100,
           "samples: cut sample survives reload");
}

static void testPauseResume()
{
    // D1: run, pause at ~9.3, resume at the same spot -> next 16th.
    {
        Runner r;
        r.setQuant (0); // Beat: starts at once on ppq 8.0
        r.ppq = 8.0;
        r.hostPlaying = true;
        r.setPlaying (true);
        double onset = -1.0;
        while (r.ppq < 9.3)
            r.processBlock (&onset);
        check (onset >= 0.0 && nearPpq (onset, 8.0), "pause: pattern runs before pause");
        double frozenPpq = r.ppq;
        r.hostPlaying = false; // Studio One pauses: ppq freezes here
        bool silent = true;
        for (int b = 0; b < 20; ++b)
            if (r.processBlock (nullptr) > 1e-5f)
                silent = false;
        check (silent, "pause: output silent while paused");
        double steps = frozenPpq * 4.0;
        double fl = std::floor (steps + 1e-4);
        double frac = steps - fl;
        double want = frac < 1e-3 ? frozenPpq : (fl + 1.0) / 4.0;
        r.hostPlaying = true; // resume at the same spot
        double resumeOnset = -1.0;
        for (int b = 0; b < 60 && resumeOnset < 0.0; ++b)
            r.processBlock (&resumeOnset);
        std::printf ("  pause D1: froze at ppq %.3f, resume onset at ppq %.3f (want %.3f)\n",
                     frozenPpq, resumeOnset, want);
        check (resumeOnset >= 0.0 && nearPpq (resumeOnset, want),
               "pause D1: resume picks up at the playhead step");
    }
    // D2: pause, then resume with the playhead moved to 13.2.
    {
        Runner r;
        r.setQuant (0);
        r.ppq = 8.0;
        r.hostPlaying = true;
        r.setPlaying (true);
        double onset = -1.0;
        while (r.ppq < 9.0)
            r.processBlock (&onset);
        r.hostPlaying = false;
        for (int b = 0; b < 10; ++b)
            r.processBlock (nullptr);
        r.ppq = 13.2; // playhead moved while paused
        r.hostPlaying = true;
        double resumeOnset = -1.0;
        for (int b = 0; b < 60 && resumeOnset < 0.0; ++b)
            r.processBlock (&resumeOnset);
        std::printf ("  pause D2: resume at ppq 13.2, onset at ppq %.3f (want 13.25)\n", resumeOnset);
        check (resumeOnset >= 0.0 && nearPpq (resumeOnset, 13.25),
               "pause D2: resume at a moved playhead picks up at its step");
    }
}

static int testEditor()
{
    juce::ScopedJuceInitialiser_GUI gui;
    TrapboxProcessor proc;
    proc.prepareToPlay (kSr, kBlock);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    if (ed == nullptr)
    {
        check (false, "editor: createEditor returns an editor");
        return 1;
    }
    check (proc.getQuantIndex() == 1, "editor: SYNC defaults to 1 Bar");
    juce::Image img (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
    {
        juce::Graphics g (img);
        ed->paintEntireComponent (g, false);
    }
    int nonBg = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
            if (img.getPixelAt (x, y) != juce::Colour (0xFF1B1B1B))
                ++nonBg;
    std::printf ("  editor: %dx%d, non-background pixels %d\n",
                 img.getWidth(), img.getHeight(), nonBg);
    check (img.getWidth() == 1120 && img.getHeight() == 600,
           "editor: 1120x600 with tabs on top");
    // 6 slot buttons A-F in the top row: count the button-coloured runs
    // across the slot row (y=38 sits above the button text).
    {
        int runs = 0;
        bool inBtn = false;
        for (int x = 50; x < 270; ++x)
        {
            auto c = img.getPixelAt (x, 38);
            bool isBtn = (c != juce::Colour (0xFF1B1B1B));
            if (isBtn && ! inBtn) ++runs;
            inBtn = isBtn;
        }
        std::printf ("  editor: %d slot-button runs in the top row\n", runs);
        check (runs == 6, "editor: 6 slot buttons A-F in the top row");
    }
    check (nonBg > 50000, "editor: renders grid, buttons and SYNC box");
    juce::File out ("/home/hatch/workspace/boom808-check/test/proof-ui-v13.png");
    juce::PNGImageFormat png;
    if (auto stream = out.createOutputStream())
        png.writeImageToStream (img, *stream);
    // v7 popup: hover the kick PATTERN button, render again — the
    // dropdown list must draw (Blank + 3 built-ins + customs).
    auto* bed = dynamic_cast<TrapboxEditor*> (ed.get());
    check (bed != nullptr, "editor: editor is a TrapboxEditor");
    if (bed != nullptr)
    {
        bed->showPatternPopup (0);
        juce::Image img2 (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
        {
            juce::Graphics g2 (img2);
            ed->paintEntireComponent (g2, false);
        }
        int nonBg2 = 0;
        for (int y = 0; y < img2.getHeight(); ++y)
            for (int x = 0; x < img2.getWidth(); ++x)
                if (img2.getPixelAt (x, y) != juce::Colour (0xFF1B1B1B))
                    ++nonBg2;
        std::printf ("  editor popup: non-background pixels %d (was %d)\n", nonBg2, nonBg);
        check (nonBg2 > nonBg, "editor: preset dropdown renders on hover");
        juce::File out2 ("/home/hatch/workspace/boom808-check/test/proof-popup-v13.png");
        if (auto stream = out2.createOutputStream())
            png.writeImageToStream (img2, *stream);
        // v7 Samples page: load a sample, switch tabs, render again —
        // the 8 x 16 box grid must draw, with the filled box named.
        proc.loadSampleFromFile (0, 0,
            juce::File ("/home/hatch/workspace/boom808-check/samples/kick.wav"));
        bed->refreshSampleSlots();
        bed->showPage (true);
        juce::Image img3 (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
        {
            juce::Graphics g3 (img3);
            ed->paintEntireComponent (g3, false);
        }
        int nonBg3 = 0;
        for (int y = 0; y < img3.getHeight(); ++y)
            for (int x = 0; x < img3.getWidth(); ++x)
                if (img3.getPixelAt (x, y) != juce::Colour (0xFF1B1B1B))
                    ++nonBg3;
        std::printf ("  editor samples page: non-background pixels %d\n", nonBg3);
        check (nonBg3 > 50000, "editor: samples page renders the box grid");
        juce::File out3 ("/home/hatch/workspace/boom808-check/test/proof-samples-v13.png");
        if (auto stream = out3.createOutputStream())
            png.writeImageToStream (img3, *stream);
        // v7 sample picker: click the kick name, the list must draw.
        bed->showPage (false);
        bed->showSamplePopup (0);
        juce::Image img4 (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
        {
            juce::Graphics g4 (img4);
            ed->paintEntireComponent (g4, false);
        }
        int nonBg4 = 0;
        for (int y = 0; y < img4.getHeight(); ++y)
            for (int x = 0; x < img4.getWidth(); ++x)
                if (img4.getPixelAt (x, y) != juce::Colour (0xFF1B1B1B))
                    ++nonBg4;
        check (nonBg4 > nonBg, "editor: sample picker renders on the drum name");
    }
    return failures == 0 ? 0 : 1;
}

// ---- v8 tests (append to test/harness.cpp) ----

// Find a child component of the editor by type.
template <typename T>
static std::vector<T*> findChildren (juce::Component* parent)
{
    std::vector<T*> out;
    for (int i = 0; i < parent->getNumChildComponents(); ++i)
    {
        auto* c = parent->getChildComponent (i);
        if (auto* t = dynamic_cast<T*> (c))
            out.push_back (t);
    }
    return out;
}

static int countColour (const juce::Image& img, juce::Colour want,
                        int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int y = juce::jmax (0, y0); y < juce::jmin (img.getHeight(), y1); ++y)
        for (int x = juce::jmax (0, x0); x < juce::jmin (img.getWidth(), x1); ++x)
            if (img.getPixelAt (x, y) == want)
                ++n;
    return n;
}

static juce::MouseEvent synthMouse (juce::Component* target, int x, int y)
{
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const juce::Point<float> pos ((float) x, (float) y);
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent (source, pos, juce::ModifierKeys(),
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             target, target, now, pos, now, 1, false);
}

// v11: same synthetic event with the right button held down.
static juce::MouseEvent synthMouseRight (juce::Component* target, int x, int y)
{
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const juce::Point<float> pos ((float) x, (float) y);
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent (source, pos,
                             juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier),
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             target, target, now, pos, now, 1, false);
}

static void setOutParam (TrapboxProcessor& proc, int ch, int bus)
{
    // AudioParameterChoice: value = index / (count - 1).
    proc.apvts.getParameter ("out" + juce::String (ch))
        ->setValueNotifyingHost ((float) bus / 8.0f);
}

// Render n blocks into an 18-channel buffer (all 9 buses stereo) and
// return the peak per bus.
static std::array<float, 9> renderMultiOut (TrapboxProcessor& proc, FakePlayHead& ph,
                                            double& ppq, bool hostPlaying, int n)
{
    std::array<float, 9> peaks = {};
    for (int i = 0; i < n; ++i)
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (kBpm);
        ph.info.setIsPlaying (hostPlaying);
        juce::AudioBuffer<float> buf (18, kBlock);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buf, midi);
        for (int b = 0; b < 9; ++b)
            for (int c = b * 2; c < b * 2 + 2; ++c)
                for (int s = 0; s < kBlock; ++s)
                    peaks[(size_t) b] = juce::jmax (peaks[(size_t) b],
                                                    std::abs (buf.getSample (c, s)));
        if (hostPlaying)
            ppq += kPpqPerBlock;
    }
    return peaks;
}

static void testV9Basics()
{
    TrapboxProcessor proc;
    check (proc.getName() == "Trapbox v13", "v13: name is Trapbox v13");
    check (proc.apvts.getParameter ("eq0") == nullptr, "v9: EQ param is gone");
    check (proc.apvts.getParameter ("out0") != nullptr, "v9: out param exists");
    check (proc.getBusCount (false) == 9, "v9: 9 output buses");
    check (proc.getOutputBus (0) == 1, "v9: kick defaults to its own bus");
    check (proc.getOutputBus (7) == 8, "v9: crash defaults to its own bus");
    check (proc.getStepVelocity (0, 0) == 1.0f, "v9: step velocity defaults to 1.0");
    proc.selectSlot (5);
    check (proc.getCurrentSlot() == 5, "v9: slot F selects");
    proc.stepSlot (1);
    check (proc.getCurrentSlot() == 0, "v9: wheel wraps F to A");
}

// ---- v9 pitch-class slots ----
// Slots by pitch class, any octave: A = slot A, B = slot B, C = slot C,
// D = slot D, E = slot E, F = slot F. G keys and sharps/flats do
// nothing. A slot note starts its pattern looping from step 1 at the
// next SYNC boundary, and turns PLAY on while stopped.
static void testPitchClassSlots()
{
    // Slot A: kick step 0. Slot C: kick step 8. Slot F: kick step 4.
    auto setupSlots = [] (TrapboxProcessor& proc)
    {
        proc.clearPattern();          // the Runner starts with all steps on
        proc.setStep (0, 0, true);   // live = slot A: kick step 0
        proc.selectSlot (2);         // save A, load C (blank)
        proc.setStep (0, 8, true);   // slot C: kick step 8
        proc.selectSlot (5);         // save C, load F (blank)
        proc.setStep (0, 4, true);   // slot F: kick step 4
        proc.selectSlot (0);         // save F, load A
    };

    // A in two octaves (21 = A0, 45 = A2) both fire slot A at bar 12.
    for (int note : { 21, 45 })
    {
        Runner r;
        setupSlots (r.proc);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (note);
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        std::printf ("  slots A note %d: onsets", note);
        for (double o : r.onsets) std::printf (" %.3f", o);
        std::printf ("\n");
        check (! r.onsets.empty() && nearPpq (r.onsets[0], 12.0),
               "slots: A note fires slot A at bar 12.0");
        check (r.proc.getPlayingState(), "slots: A note turns PLAY on");
        check (r.proc.getCurrentSlot() == 0, "slots: still on slot A");
        check (r.onsets.size() >= 2 && nearPpq (r.onsets[1], 16.0),
               "slots: slot A loops at bar 16.0");
    }
    // C in two octaves (24 = C1, 36 = C2) both fire slot C: no step-0
    // kick, step-8 kick at 14.0.
    for (int note : { 24, 36 })
    {
        Runner r;
        setupSlots (r.proc);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (note);
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        check (r.proc.getCurrentSlot() == 2, "slots: C note selects slot C");
        check (! r.onsets.empty() && nearPpq (r.onsets[0], 14.0),
               "slots: C note fires slot C, kick at 14.0");
    }
    // F in two octaves (29 = F0, 41 = F2): step-4 kick at 13.0.
    for (int note : { 29, 41 })
    {
        Runner r;
        setupSlots (r.proc);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (note);
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        check (r.proc.getCurrentSlot() == 5, "slots: F note selects slot F");
        check (! r.onsets.empty() && nearPpq (r.onsets[0], 13.0),
               "slots: F note fires slot F, kick at 13.0");
    }
    // G (43) and a sharp (22 = A#0) do nothing.
    for (int note : { 43, 22 })
    {
        Runner r;
        setupSlots (r.proc);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (note);
        for (int b = 0; b < 200; ++b)
            r.processBlock (nullptr);
        check (! r.proc.getPlayingState(), "slots: G/sharp notes do not turn PLAY on");
        check (r.onsets.empty(), "slots: G/sharp notes are silent");
        check (r.proc.getCurrentSlot() == 0, "slots: G/sharp notes do not change the slot");
    }
    // A note while stopped turns PLAY on and starts at 12.0 once the
    // transport plays.
    {
        Runner r;
        setupSlots (r.proc);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = false;
        r.noteOn (21);
        for (int b = 0; b < 50; ++b)
            r.processBlock (nullptr);
        check (r.proc.getPlayingState(), "slots: A note turns PLAY on while stopped");
        check (r.onsets.empty(), "slots: nothing sounds while the transport is stopped");
        r.hostPlaying = true;
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        check (! r.onsets.empty() && nearPpq (r.onsets[0], 12.0),
               "slots: A note while stopped starts at 12.0 once transport plays");
    }
    // Switch mid-song: A running, then a C note switches to slot C at
    // the next bar (20.0), kick at 22.0.
    {
        Runner r;
        setupSlots (r.proc);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (21);
        for (int b = 0; b < 320; ++b)
            r.processBlock (nullptr); // run to ~17.2
        r.noteOn (36);
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        bool found22 = false, bad20 = false;
        for (double o : r.onsets)
        {
            if (nearPpq (o, 22.0)) found22 = true;
            if (nearPpq (o, 20.0)) bad20 = true;
        }
        check (found22, "slots: C note switches to slot C, kick at 22.0");
        check (! bad20, "slots: no step-0 kick after the switch to C");
        check (r.proc.getCurrentSlot() == 2, "slots: now on slot C");
    }
}

// What Studio One does when the instrument's outputs are added:
// enable every bus, stereo. Without this the extra buses read 0
// channels and the drums fall back to Mix.
static void enableAllBuses (TrapboxProcessor& proc)
{
    juce::AudioProcessor::BusesLayout layout;
    for (int b = 0; b < 9; ++b)
        layout.outputBuses.add (juce::AudioChannelSet::stereo());
    check (proc.setBusesLayout (layout), "multi-out: host enables all 9 buses");
}

static void testMultiOut()
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    enableAllBuses (proc);
    proc.prepareToPlay (kSr, kBlock);
    proc.setStep (0, 0, true); // kick on step 0 only
    proc.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f); // Beat: start at once
    proc.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
    double ppq = 0.0;
    auto peaks = renderMultiOut (proc, ph, ppq, true, 250);
    std::printf ("  multi-out default: mix %.3f kick-bus %.3f snare-bus %.3f\n",
                 peaks[0], peaks[1], peaks[2]);
    check (peaks[1] > 0.15f, "multi-out: kick sounds on its own bus");
    check (peaks[0] < 0.01f, "multi-out: Mix stays silent when the kick is on its bus");
    check (peaks[2] < 0.01f, "multi-out: snare bus stays silent");

    setOutParam (proc, 0, 0); // kick -> Mix
    ppq = 0.0;
    peaks = renderMultiOut (proc, ph, ppq, true, 250);
    std::printf ("  multi-out to Mix: mix %.3f kick-bus %.3f\n", peaks[0], peaks[1]);
    check (peaks[0] > 0.15f, "multi-out: kick sounds on Mix when routed there");
    check (peaks[1] < 0.01f, "multi-out: kick bus goes silent when routed to Mix");

    setOutParam (proc, 0, 2); // kick -> snare bus
    ppq = 0.0;
    peaks = renderMultiOut (proc, ph, ppq, true, 250);
    check (peaks[2] > 0.15f, "multi-out: kick sounds on the snare bus when routed there");
    check (peaks[1] < 0.01f, "multi-out: kick bus silent when the kick moves away");

    // A 2-channel buffer only holds Mix: the drum falls back to Mix.
    {
        TrapboxProcessor proc2;
        FakePlayHead ph2;
        proc2.setPlayHead (&ph2);
        proc2.prepareToPlay (kSr, kBlock);
        proc2.setStep (0, 0, true);
        proc2.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f);
        proc2.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
        double ppq2 = 0.0;
        float peak = 0.0f;
        for (int i = 0; i < 100; ++i)
        {
            ph2.info.setPpqPosition (ppq2);
            ph2.info.setBpm (kBpm);
            ph2.info.setIsPlaying (true);
            juce::AudioBuffer<float> buf (2, kBlock);
            buf.clear();
            juce::MidiBuffer midi;
            proc2.processBlock (buf, midi);
            for (int s = 0; s < kBlock; ++s)
                peak = juce::jmax (peak, std::abs (buf.getSample (0, s)));
            ppq2 += kPpqPerBlock;
        }
        check (peak > 0.15f, "multi-out: 2-channel buffer falls back to Mix");
    }
}

static void testVelocity()
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    enableAllBuses (proc);
    proc.prepareToPlay (kSr, kBlock);
    proc.setStep (0, 0, true);
    proc.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f);
    proc.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
    double ppq = 0.0;
    auto full = renderMultiOut (proc, ph, ppq, true, 250);
    // Velocity 0.5: half the hit. The kick bus carries it (default out).
    proc.setStepVelocity (0, 0, 0.5f);
    ppq = 0.0;
    auto half = renderMultiOut (proc, ph, ppq, true, 250);
    std::printf ("  velocity: full %.3f half %.3f\n", full[1], half[1]);
    check (full[1] > 0.15f, "velocity: full hit sounds");
    check (half[1] > 0.05f && half[1] < full[1] * 0.7f,
           "velocity: half velocity is about half as loud");
    check (proc.getStepVelocity (0, 0) == 0.5f, "velocity: getter returns the set value");
    // v11: the wheel clamps at 0%..100% in 10% steps.
    proc.setStepVelocity (0, 0, 2.0f);
    check (proc.getStepVelocity (0, 0) == 1.0f, "velocity: clamps at 1.0");
    proc.setStepVelocity (0, 0, 0.0f);
    check (proc.getStepVelocity (0, 0) == 0.0f, "velocity: 0% stays 0%");

    // MIDI drag writes the step velocity (0.5 -> 64).
    proc.setStepVelocity (0, 0, 0.5f);
    auto file = proc.buildPatternMidiFile();
    auto* track = file.getTrack (0);
    int vel = -1;
    for (int i = 0; i < track->getNumEvents(); ++i)
    {
        auto msg = track->getEventPointer (i)->message;
        if (msg.isNoteOn())
            vel = msg.getVelocity();
    }
    check (vel == 64, "velocity: MIDI drag writes 64 for a half hit");

    // Velocity + output choice survive a session reload.
    setOutParam (proc, 0, 2);
    proc.setStepVelocity (0, 0, 0.5f);
    juce::MemoryBlock mb;
    proc.getStateInformation (mb);
    TrapboxProcessor proc2;
    proc2.setStateInformation (mb.getData(), (int) mb.getSize());
    check (proc2.getStepVelocity (0, 0) == 0.5f, "velocity: survives a session reload");
    check (proc2.getOutputBus (0) == 2, "multi-out: routing survives a session reload");
    check (proc2.pattern[0][0], "velocity: step survives a session reload");

    // Old session (no velocity rows): strip the v rows, load, read 1.0.
    {
        juce::MemoryBlock mb;
        proc.getStateInformation (mb);
        auto xml = TrapboxProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        if (xml != nullptr)
        {
            if (auto* slots = xml->getChildByName ("SLOTS"))
                for (int sl = 0; sl < 6; ++sl)
                    for (int ch = 0; ch < 8; ++ch)
                        slots->removeAttribute ("v" + juce::String (sl)
                                                + "ch" + juce::String (ch));
            juce::MemoryBlock mb2;
            TrapboxProcessor::copyXmlToBinary (*xml, mb2);
            TrapboxProcessor procOld;
            procOld.setStateInformation (mb2.getData(), (int) mb2.getSize());
            check (procOld.getStepVelocity (0, 0) == 1.0f,
                   "velocity: old session defaults to 1.0");
        }
        else
        {
            check (false, "velocity: old session defaults to 1.0");
        }
    }
}


static int testEditorV9()
{
    juce::ScopedJuceInitialiser_GUI gui;
    TrapboxProcessor proc;
    proc.prepareToPlay (kSr, kBlock);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    check (ed != nullptr, "v9 editor: createEditor returns an editor");
    if (ed == nullptr)
        return 1;
    check (ed->getWidth() == 1120 && ed->getHeight() == 600,
           "v9 editor: 1120x600 with the output column");
    auto* bed = dynamic_cast<TrapboxEditor*> (ed.get());
    check (bed != nullptr, "v9 editor: editor is a TrapboxEditor");
    if (bed == nullptr)
        return 1;

    // 11 combo boxes: 1 SYNC + 8 output pickers + 2 scale pickers
    // (root + type, added in v12). The kick picker reads its default: its own
    // bus, Stereo 2 Kick.
    auto boxes = findChildren<juce::ComboBox> (ed.get());
    check (boxes.size() == 11, "v9 editor: 11 combo boxes (SYNC + 8 outputs + 2 scale)");
    juce::ComboBox* kickOut = nullptr;
    for (auto* b : boxes)
        if (b->getBounds().getX() == 62 && b->getBounds().getY() == 118)
            kickOut = b;
    check (kickOut != nullptr, "v9 editor: kick output picker sits by the drum name");
    if (kickOut != nullptr)
        check (kickOut->getText() == "Stereo 2 Kick",
               "v9 editor: kick output defaults to Stereo 2 Kick");

    // No EQ sliders: the only sliders are BPM, master, 8 volumes.
    auto sliders = findChildren<juce::Slider> (ed.get());
    check (sliders.size() == 10, "v9 editor: 10 sliders, no EQ");

    // Velocity fill: kick step 0 at full velocity fills the whole cell,
    // at half velocity it fills the bottom half.
    auto renderEditor = [&ed]()
    {
        juce::Image img (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
        juce::Graphics g (img);
        ed->paintEntireComponent (g, false);
        return img;
    };
    proc.setStep (0, 0, true);
    proc.setStepVelocity (0, 0, 1.0f);
    bed->refreshSteps();
    int fullOrange = countColour (renderEditor(), juce::Colour (0xFFFF7A1A),
                                  280, 118, 320, 158);
    proc.setStepVelocity (0, 0, 0.5f);
    bed->refreshSteps();
    int halfOrange = countColour (renderEditor(), juce::Colour (0xFFFF7A1A),
                                  280, 118, 320, 158);
    std::printf ("  velocity fill: full %d orange px, half %d orange px\n",
                 fullOrange, halfOrange);
    check (fullOrange > 1400, "v9 editor: full velocity fills the step");
    check (halfOrange > 600 && halfOrange < fullOrange * 0.65,
           "v9 editor: half velocity fills half the step");

    // Dropdown hover: move over row 2 of the preset list, it lights up.
    bed->showPatternPopup (0);
    auto popups = findChildren<PatternListPopup> (ed.get());
    PatternListPopup* shown = nullptr;
    for (auto* p : popups)
        if (p->isVisible())
            shown = p;
    check (shown != nullptr, "v9 editor: preset dropdown shows");
    if (shown != nullptr)
    {
        shown->mouseMove (synthMouse (shown, 60, 54)); // row 2
        int hoverPx = countColour (renderEditor(), juce::Colour (0xFF4A4A4A),
                                   shown->getX(), shown->getY(),
                                   shown->getRight(), shown->getBottom());
        std::printf ("  dropdown hover: %d hover-colour px\n", hoverPx);
        check (hoverPx > 1000, "v9 editor: hovered dropdown row lights up");
    }

    // v9 hover lock: the list opens for channel 0, the mouse moves
    // through its rows, and the channel never changes.
    bed->showPatternPopup (0);
    popups = findChildren<PatternListPopup> (ed.get());
    shown = nullptr;
    for (auto* p : popups)
        if (p->isVisible())
            shown = p;
    check (shown != nullptr, "v9 editor: preset dropdown shows for the lock test");
    if (shown != nullptr)
    {
        check (bed->getPopupChannel() == 0, "v9 hover: list opens for channel 0");
        for (int row = 0; row < shown->getNumRows(); ++row)
        {
            shown->mouseMove (synthMouse (shown, 60, 4 + row * 20 + 10));
            check (bed->getPopupChannel() == 0,
                   "v9 hover: moving inside the list keeps channel 0");
            check (shown->getHoverRow() == row,
                   "v9 hover: hovered row tracks the mouse");
        }
        // Hover another PATTERN button while the list is open: locked.
        auto patBtns = findChildren<PatternButton> (ed.get());
        juce::Component* ch1Btn = nullptr;
        for (auto* b : patBtns)
            if (b->getBounds().getX() == 184 && b->getBounds().getY() == 160)
                ch1Btn = b;
        check (ch1Btn != nullptr, "v9 hover: channel 1 PATTERN button found");
        if (ch1Btn != nullptr)
        {
            ch1Btn->mouseEnter (synthMouse (ch1Btn, 10, 10));
            check (bed->getPopupChannel() == 0,
                   "v9 hover: another button never re-targets the open list");
            check (shown->isVisible(), "v9 hover: the list stays open");
            // Close, then hover the same button: it re-targets.
            bed->closePatternPopup();
            ch1Btn->mouseEnter (synthMouse (ch1Btn, 10, 10));
            check (bed->getPopupChannel() == 1,
                   "v9 hover: hover re-targets once the list has closed");
            bed->closePatternPopup();
        }
    }

    // v9 hide timer: the timer's decision, fed the hover state
    // directly. A real mouse never reaches JUCE under this Xvfb (the X
    // server sees the pointer over the window, but no enter event
    // arrives), so the timer's inputs are tested, not the X events.
    bed->showPatternPopup (0);
    check (bed->getPopupChannel() == 0, "v9 hover: list opens for the timer test");
    bed->hidePatternPopupCheck (true, false, -1); // still over its button
    check (bed->getPopupChannel() == 0, "v9 hover: timer keeps the list when over its button");
    bed->hidePatternPopupCheck (false, true, -1); // still over the list
    check (bed->getPopupChannel() == 0, "v9 hover: timer keeps the list when over the list");
    bed->hidePatternPopupCheck (false, false, 3); // landed on channel 3's button
    check (bed->getPopupChannel() == 3, "v9 hover: timer re-targets to the button under the mouse");
    bed->hidePatternPopupCheck (false, false, -1); // mouse is elsewhere
    check (bed->getPopupChannel() == -1, "v9 hover: timer closes the list when the mouse is elsewhere");

    // v9 trash icon: save a custom on channel 0, open the list, the
    // custom row shows a trash icon, built-in rows do not. Clicking
    // the trash deletes that custom.
    proc.saveCurrentPatternAsCustom (0);
    bed->showPatternPopup (0);
    popups = findChildren<PatternListPopup> (ed.get());
    shown = nullptr;
    for (auto* p : popups)
        if (p->isVisible())
            shown = p;
    check (shown != nullptr, "v9 trash: preset dropdown shows");
    if (shown != nullptr)
    {
        check (shown->getNumRows() == 5, "v9 trash: 5 rows after saving Custom 1");
        check (shown->getRowText (4) == "Custom 1", "v9 trash: custom row reads Custom 1");
        check (shown->isTrashVisible (4), "v9 trash: custom row shows a trash icon");
        check (! shown->isTrashVisible (1), "v9 trash: built-in row shows no trash icon");
        auto trashBtns = findChildren<TrashButton> (shown);
        TrashButton* row4Trash = nullptr;
        for (auto* t : trashBtns)
            if (t->isVisible())
                row4Trash = t;
        check (row4Trash != nullptr, "v9 trash: the trash button is visible");
        if (row4Trash != nullptr)
        {
            // v11: the trash icon opens a small Delete menu instead
            // of deleting at once — so the click is NOT driven here.
            // The menu is a native window and cannot open under this
            // Xvfb (BadAtom kills the process); the menu gating is
            // proven by code inspection. What this test proves: the
            // handler is attached, and the delete it guards works.
            check (row4Trash->onTrashClick != nullptr,
                   "v9 trash: trash button has a delete handler");
            proc.deleteCustomPreset (0, 4);
            check (proc.getPresetCount (0) == 4,
                   "v9 trash: the delete the menu guards still works");
        }
        bed->closePatternPopup();
    }

    // Sample picker: click a sample, the list closes at once.
    proc.loadSampleFromFile (0, 0,
        juce::File ("/home/hatch/workspace/boom808-check/samples/kick.wav"));
    bed->refreshSampleSlots();
    bed->showSamplePopup (0);
    popups = findChildren<PatternListPopup> (ed.get());
    PatternListPopup* samplePopup = nullptr;
    for (auto* p : popups)
        if (p->isVisible())
            samplePopup = p;
    check (samplePopup != nullptr, "v9 editor: sample picker shows");
    if (samplePopup != nullptr)
    {
        samplePopup->mouseDown (synthMouse (samplePopup, 60, 34)); // row 1: kick
        check (! samplePopup->isVisible(),
               "v9 editor: sample picker closes at once on a pick");
        check (proc.getActiveSample (0) == 0,
               "v9 editor: the clicked sample is picked");
    }

    return failures == 0 ? 0 : 1;
}


// ---- v10 regression: the step rate follows the DAW BPM from the
// playhead, not the BPM knob. Hat C on every step (short sound, clean
// onsets): at 100 BPM one 16th is 6615 samples, at 140 BPM it is 4725.
static void testBpmFollowsDaw (double dawBpm, double wantStepSamples)
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    proc.prepareToPlay (kSr, kBlock);
    for (int s = 0; s < 16; ++s)
        proc.setStep (3, s, true); // Hat C on every step
    proc.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f); // Beat
    proc.apvts.getParameter ("bpm")->setValueNotifyingHost ((140.0f - 60.0f) / 140.0f);
    proc.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
    double ppq = 0.0;
    std::vector<int64_t> onsets;
    float prev = 0.0f;
    int64_t total = 0;
    for (int b = 0; b < 300 && onsets.size() < 3; ++b)
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (dawBpm);
        ph.info.setIsPlaying (true);
        juce::AudioBuffer<float> buf (2, kBlock);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buf, midi);
        for (int s = 0; s < kBlock; ++s)
        {
            float v = std::abs (buf.getSample (0, s));
            // Noisy hat waveform crosses near zero inside one hit, so
            // re-arm on level alone would double-fire: hold off 2000
            // samples (well under one step) after each onset instead.
            if (prev <= 0.15f && v > 0.15f
                && (onsets.empty() || total + s - onsets.back() > 2000))
                onsets.push_back (total + s);
            prev = v;
        }
        total += kBlock;
        ppq += (kBlock / kSr) * (dawBpm / 60.0);
    }
    double spacing = onsets.size() >= 2
        ? (double) (onsets[1] - onsets[0]) : -1.0;
    std::printf ("  bpm %.0f: step spacing %.0f samples (want %.0f)\n",
                 dawBpm, spacing, wantStepSamples);
    check (spacing > 0.0 && std::abs (spacing - wantStepSamples) < 700.0,
           "bpm: step rate follows the DAW BPM, not the knob");
}

// ---- v10 regression: the pattern-start trigger and the pause-resume
// resync must honour the step velocity, not always fire at 1.0.
// (startPatternNow / resyncToPlayhead used to pass a hardcoded 1.0f,
// so a quiet step 0 hit full volume on every start and resume. The
// old velocity test never caught it: it measured the peak over 250
// blocks of an already-running pattern, where the sequencer path
// already used the right velocity.)
static float probeFirstHitPeak (float vel, int blocks);
static float probeResumeHitPeak (float vel);

static int testVelocityStart()
{
    float fullStart = probeFirstHitPeak (1.0f, 3);
    float halfStart = probeFirstHitPeak (0.5f, 3);
    std::printf ("  velocity start: full %.3f half %.3f\n", fullStart, halfStart);
    check (fullStart > 0.15f, "velocity start: full step-0 hit sounds");
    check (halfStart > 0.05f && halfStart < fullStart * 0.7f,
           "velocity start: quiet step 0 stays quiet on pattern start");
    float fullResume = probeResumeHitPeak (1.0f);
    float halfResume = probeResumeHitPeak (0.5f);
    std::printf ("  velocity resume: full %.3f half %.3f\n", fullResume, halfResume);
    check (fullResume > 0.15f, "velocity resume: full step sounds on resume");
    check (halfResume > 0.05f && halfResume < fullResume * 0.7f,
           "velocity resume: quiet step stays quiet on pause resume");

    // MIDI drag leaves muted channels out of the file.
    {
        TrapboxProcessor proc;
        proc.setStep (0, 0, true);
        proc.setStep (1, 0, true);
        proc.apvts.getParameter ("mute1")->setValueNotifyingHost (1.0f);
        auto file = proc.buildPatternMidiFile();
        auto* track = file.getTrack (0);
        bool hasKick = false, hasSnare = false;
        for (int i = 0; i < track->getNumEvents(); ++i)
        {
            auto msg = track->getEventPointer (i)->message;
            if (msg.isNoteOn() && msg.getNoteNumber() == 36) hasKick = true;
            if (msg.isNoteOn() && msg.getNoteNumber() == 37) hasSnare = true;
        }
        check (hasKick, "midi drag: unmuted kick is in the file");
        check (! hasSnare, "midi drag: muted snare is left out");
    }
    return failures;
}

static float probeFirstHitPeak (float vel, int blocks)
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    proc.prepareToPlay (kSr, kBlock);
    proc.setStep (0, 0, true);
    proc.setStepVelocity (0, 0, vel);
    proc.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f);
    proc.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
    double ppq = 0.0;
    float peak = 0.0f;
    for (int i = 0; i < blocks; ++i)
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (kBpm);
        ph.info.setIsPlaying (true);
        juce::AudioBuffer<float> buf (2, kBlock);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buf, midi);
        for (int s = 0; s < kBlock; ++s)
            peak = std::max (peak, std::abs (buf.getSample (0, s)));
        ppq += kPpqPerBlock;
    }
    return peak;
}

static float probeResumeHitPeak (float vel)
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    proc.prepareToPlay (kSr, kBlock);
    proc.clearPattern();
    proc.setStep (0, 5, true);
    proc.setStepVelocity (0, 5, vel);
    proc.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f);
    proc.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
    double ppq = 8.0;
    bool hostPlaying = true;
    auto block = [&]() -> float
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (kBpm);
        ph.info.setIsPlaying (hostPlaying);
        juce::AudioBuffer<float> buf (2, kBlock);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buf, midi);
        float peak = 0.0f;
        for (int s = 0; s < kBlock; ++s)
            peak = std::max (peak, std::abs (buf.getSample (0, s)));
        if (hostPlaying)
            ppq += kPpqPerBlock;
        return peak;
    };
    while (ppq < 9.25)
        block();
    ppq = 9.25;
    hostPlaying = false;
    for (int i = 0; i < 10; ++i)
        block();
    hostPlaying = true;
    return block(); // first resume block: step 5 retriggers here
}

// ---- v11 tests ----

// (a) note-off for the active slot turns PLAY off; (b) note-off
// cancels a switch still waiting for the next SYNC boundary;
// (c) a switch queued before Stop never fires on the next Play.
static void testMidiGate()
{
    // (a) A note-on starts the pattern; its note-off stops it.
    {
        Runner r;
        r.setQuant (0); // Beat: starts at once
        r.ppq = 0.0;
        r.hostPlaying = true;
        r.noteOn (21); // A0 -> slot A
        for (int b = 0; b < 20; ++b)
            r.processBlock (nullptr);
        check (r.proc.getPlayingState(), "gate: A note-on turns PLAY on");
        check (! r.onsets.empty(), "gate: pattern sounds while the note is held");
        int onsetsBefore = (int) r.onsets.size();
        r.noteOff (21);
        for (int b = 0; b < 100; ++b)
            r.processBlock (nullptr);
        check (! r.proc.getPlayingState(), "gate: A note-off turns PLAY off");
        check ((int) r.onsets.size() == onsetsBefore,
               "gate: no new hits after the note-off");
    }
    // (b) A note-off while the switch is still waiting cancels it.
    {
        Runner r;
        r.proc.setStep (0, 0, true);   // live = slot A
        r.proc.selectSlot (2);         // save A, load C (blank)
        r.proc.setStep (0, 8, true);   // slot C: kick step 8
        r.proc.selectSlot (0);         // save C, load A
        r.setQuant (1); // 1 Bar
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (24); // C1 -> slot C, waits for bar 12
        for (int b = 0; b < 5; ++b)
            r.processBlock (nullptr);
        check (r.proc.getPlayingState(), "gate: C note-on turns PLAY on while it waits");
        r.noteOff (24);
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        check (! r.proc.getPlayingState(), "gate: C note-off stops the waiting pattern");
        check (r.proc.getCurrentSlot() == 0, "gate: cancelled switch leaves slot A");
        check (r.onsets.empty(), "gate: cancelled switch sounds nothing");
    }
    // (c) Stop clears a queued switch; the next Play stays on slot A.
    {
        Runner r;
        r.proc.setStep (0, 0, true);
        r.proc.selectSlot (2);
        r.proc.setStep (0, 8, true);
        r.proc.selectSlot (0);
        r.setQuant (1);
        r.ppq = 8.5;
        r.hostPlaying = true;
        r.noteOn (24); // C1 -> slot C, waits for bar 12
        for (int b = 0; b < 5; ++b)
            r.processBlock (nullptr);
        r.setPlaying (false); // Stop before the boundary
        for (int b = 0; b < 5; ++b)
            r.processBlock (nullptr);
        r.setPlaying (true); // Play again
        for (int b = 0; b < 400; ++b)
            r.processBlock (nullptr);
        check (r.proc.getCurrentSlot() == 0, "stale switch: Stop clears the queued slot");
        check (! r.onsets.empty() && nearPpq (r.onsets[0], 12.0),
               "stale switch: pattern restarts on slot A at bar 12");
    }
    // The gate falls back to the most recently pressed held note.
    // A switch waits for the next SYNC boundary (Beat here), so each
    // leg runs past a beat before the slot is read back.
    {
        Runner r;
        r.setQuant (0);
        r.ppq = 0.0;
        r.hostPlaying = true;
        r.noteOn (21); // A0 -> slot A
        for (int b = 0; b < 5; ++b)
            r.processBlock (nullptr);
        r.noteOn (24); // C1 -> slot C (blank)
        for (int b = 0; b < 40; ++b)
            r.processBlock (nullptr);
        check (r.proc.getCurrentSlot() == 2, "gate: second note-on switches to slot C");
        r.noteOff (24); // release C: falls back to held A
        for (int b = 0; b < 40; ++b)
            r.processBlock (nullptr);
        check (r.proc.getPlayingState(), "gate: releasing C falls back to held A");
        check (r.proc.getCurrentSlot() == 0, "gate: fallback lands on slot A");
    }
}

// (d) Mute cuts a ringing voice at once. Crash rings longest (1.2 s):
// trigger it, mute mid-ring, the output must go silent in the very
// next block instead of ringing out.
static void testMuteCutsVoice()
{
    TrapboxProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    proc.prepareToPlay (kSr, kBlock);
    proc.clearPattern();
    proc.setStep (7, 0, true); // crash, step 0
    proc.apvts.getParameter ("quant")->setValueNotifyingHost (0.0f);
    proc.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
    double ppq = 0.0;
    auto blockPeak = [&]() -> float
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (kBpm);
        ph.info.setIsPlaying (true);
        juce::AudioBuffer<float> buf (2, kBlock);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buf, midi);
        float peak = 0.0f;
        for (int s = 0; s < kBlock; ++s)
            peak = std::max (peak, std::abs (buf.getSample (0, s)));
        ppq += kPpqPerBlock;
        return peak;
    };
    float ringPeak = 0.0f;
    for (int i = 0; i < 10; ++i)
        ringPeak = std::max (ringPeak, blockPeak());
    check (ringPeak > 0.15f, "mute cut: crash rings before the mute");
    proc.apvts.getParameter ("mute7")->setValueNotifyingHost (1.0f);
    float firstAfterMute = blockPeak();
    float afterMute = firstAfterMute;
    for (int i = 0; i < 9; ++i)
        afterMute = std::max (afterMute, blockPeak());
    std::printf ("  mute cut: ring %.3f first-after-mute %.3f after-mute %.3f\n",
                 ringPeak, firstAfterMute, afterMute);
    check (firstAfterMute < 0.01f, "mute cut: voice stops in the first muted block");
    check (afterMute < 0.01f, "mute cut: voice stays silent while muted");
}

// (f) Multi-file drop fills slots in order and skips unreadable
// files; clearSample empties one slot and falls back to Built-in.
static void testMultiDropAndClearSample()
{
    juce::File srcDir ("/home/hatch/workspace/boom808-check/samples");
    juce::File tmpDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("trapbox-v11-drop");
    tmpDir.createDirectory();
    juce::File a = tmpDir.getChildFile ("a.wav");
    juce::File b = tmpDir.getChildFile ("b.wav");
    juce::File c = tmpDir.getChildFile ("c.wav");
    srcDir.getChildFile ("kick.wav").copyFileTo (a);
    srcDir.getChildFile ("snare.wav").copyFileTo (b);
    srcDir.getChildFile ("clap.wav").copyFileTo (c);
    juce::File bad = tmpDir.getChildFile ("bad.txt");
    bad.replaceWithText ("not audio");

    TrapboxProcessor proc;
    proc.prepareToPlay (kSr, kBlock);
    juce::StringArray files;
    files.add (a.getFullPathName());
    files.add (bad.getFullPathName());
    files.add (b.getFullPathName());
    files.add (c.getFullPathName());
    int loaded = proc.loadSamplesIntoSlots (1, 0, files);
    check (loaded == 3, "multi-drop: 3 audio files load, 1 text file skips");
    check (proc.hasSample (1, 0) && proc.hasSample (1, 1) && proc.hasSample (1, 2),
           "multi-drop: slots 0-2 fill in order");
    check (! proc.hasSample (1, 3), "multi-drop: stops after the last file");
    check (proc.getSampleSlotName (1, 0) == "a"
           && proc.getSampleSlotName (1, 1) == "b"
           && proc.getSampleSlotName (1, 2) == "c",
           "multi-drop: slots hold a, b, c in drop order");

    // The 16-slot cap: 20 files on channel 2 load 16, no more.
    juce::StringArray many;
    for (int i = 0; i < 20; ++i)
        many.add (a.getFullPathName());
    check (proc.loadSamplesIntoSlots (2, 0, many) == 16,
           "multi-drop: stops at slot 16");
    check (proc.hasSample (2, 15), "multi-drop: slot 15 is the last filled");
    // A drop near the end: 3 files on slot 14 fill 14 and 15 only.
    juce::StringArray tail;
    tail.add (a.getFullPathName());
    tail.add (b.getFullPathName());
    tail.add (c.getFullPathName());
    check (proc.loadSamplesIntoSlots (3, 14, tail) == 2,
           "multi-drop: drop on slot 14 fills 14 and 15 only");
    check (proc.hasSample (3, 14) && proc.hasSample (3, 15),
           "multi-drop: tail slots 14 and 15 fill");

    // clearSample: pick slot 1 as the snare sound, then delete it.
    proc.selectSample (1, 1);
    check (proc.getActiveSample (1) == 1, "clear sample: slot 1 is the snare sound");
    proc.clearSample (1, 1);
    check (! proc.hasSample (1, 1), "clear sample: slot empties");
    check (proc.getActiveSample (1) == -1, "clear sample: channel falls back to Built-in");
    check (proc.hasSample (1, 0) && proc.hasSample (1, 2),
           "clear sample: neighbouring slots stay");
    tmpDir.deleteRecursively();
}

// (g) Velocity snaps to 10% steps at set, at load, and on a session
// reload; a 0% step plays silent; a fresh step starts at full.
static void testVelocitySnap()
{
    TrapboxProcessor proc;
    proc.setStepVelocity (0, 0, 0.37f);
    check (proc.getStepVelocity (0, 0) == 0.4f, "snap: 0.37 stores 0.4");
    proc.setStepVelocity (0, 0, 0.05f);
    check (proc.getStepVelocity (0, 0) == 0.1f, "snap: 0.05 rounds up to 0.1");
    proc.setStepVelocity (0, 0, 0.04f);
    check (proc.getStepVelocity (0, 0) == 0.0f, "snap: 0.04 rounds down to 0.0");
    proc.setStepVelocity (0, 0, 0.95f);
    check (proc.getStepVelocity (0, 0) == 1.0f, "snap: 0.95 rounds up to 1.0");
    // A 0% step reads back as 0.0, not 1.0 (the old getter hid it).
    proc.setStepVelocity (0, 0, 0.0f);
    check (proc.getStepVelocity (0, 0) == 0.0f, "snap: getter returns 0.0 for a 0% step");
    // Wheel step: 0.5 + 0.10 lands exactly on 0.6.
    proc.setStepVelocity (0, 0, 0.5f);
    proc.setStepVelocity (0, 0, proc.getStepVelocity (0, 0) + 0.10f);
    check (proc.getStepVelocity (0, 0) == 0.6f, "snap: wheel step 0.5 -> 0.6");
    // A fresh step starts at full velocity; a step scrolled to 0%
    // stays at 0% until it is edited (no reset on scroll).
    proc.setStepVelocity (0, 0, 0.0f);
    proc.setStep (0, 0, false);
    proc.setStep (0, 0, true);
    check (proc.getStepVelocity (0, 0) == 1.0f, "snap: a fresh step starts at full velocity");
    proc.setStepVelocity (0, 0, 0.0f);
    check (proc.getStepVelocity (0, 0) == 0.0f, "snap: a step scrolled to 0% stays at 0%");
    // Load path: unsnapped values in a state row snap on read.
    {
        float v[16] = {};
        TrapboxProcessor::velocitiesFromString ("0.37,0.05,0.04,0.95", v);
        check (v[0] == 0.4f && v[1] == 0.1f && v[2] == 0.0f && v[3] == 1.0f,
               "snap: load snaps every row to the 10% grid");
    }
    // A 0% step plays silent.
    check (probeFirstHitPeak (0.0f, 3) < 0.001f, "snap: a 0% step plays silent");
}

// MIDI drag exports all 6 slots, one bar each, in order A-F.
static void testMidiDragAllSlots()
{
    TrapboxProcessor proc;
    proc.setStep (0, 0, true);   // slot A: kick step 0
    proc.selectSlot (2);
    proc.setStep (1, 8, true);   // slot C: snare step 8
    proc.selectSlot (5);
    proc.setStep (7, 4, true);   // slot F: crash step 4
    proc.selectSlot (0);
    auto file = proc.buildPatternMidiFile();
    auto* track = file.getTrack (0);
    int totalNotes = 0;
    int perBar[6] = {};
    bool aOk = false, cOk = false, fOk = false;
    for (int i = 0; i < track->getNumEvents(); ++i)
    {
        auto e = track->getEventPointer (i);
        if (! e->message.isNoteOn()) continue;
        ++totalNotes;
        int bar = (int) (track->getEventTime (i) / 3840.0);
        if (bar >= 0 && bar < 6) ++perBar[bar];
        if (e->message.getNoteNumber() == 36 && track->getEventTime (i) == 0.0) aOk = true;
        if (e->message.getNoteNumber() == 37 && track->getEventTime (i) == 9600.0) cOk = true;
        if (e->message.getNoteNumber() == 43 && track->getEventTime (i) == 20160.0) fOk = true;
    }
    check (totalNotes == 3, "drag all slots: 3 notes in the file");
    check (perBar[0] == 1 && perBar[2] == 1 && perBar[5] == 1,
           "drag all slots: A bar 1, C bar 3, F bar 6");
    check (perBar[1] == 0 && perBar[3] == 0 && perBar[4] == 0,
           "drag all slots: empty slots export no notes");
    check (aOk, "drag all slots: kick at tick 0");
    check (cOk, "drag all slots: snare at bar 3 step 8 (tick 9600)");
    check (fOk, "drag all slots: crash at bar 6 step 4 (tick 20160)");
}

// (e) CLEAR arms, (8) the glass rim and fill, and the step
// right-click menu — editor behaviours, driven with synthetic
// events and read back from the rendered image. v13: right-click
// opens the step menu and never deletes the step.
static int testEditorV13()
{
    juce::ScopedJuceInitialiser_GUI gui;
    TrapboxProcessor proc;
    proc.prepareToPlay (kSr, kBlock);
    proc.setStep (0, 0, true);
    proc.setStep (0, 4, true);
    proc.setStepVelocity (0, 0, 0.5f);
    proc.setStepVelocity (0, 4, 1.0f);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* bed = dynamic_cast<TrapboxEditor*> (ed.get());
    check (bed != nullptr, "v13 editor: editor is a TrapboxEditor");
    if (bed == nullptr)
        return 1;

    // Glass: render the editor, read the step-0 box pixels.
    juce::Image img (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
    {
        juce::Graphics g (img);
        ed->paintEntireComponent (g, false);
    }
    auto steps = findChildren<StepButton> (ed.get());
    check (steps.size() == 128, "v13 editor: 128 step buttons");
    if (steps.size() >= 5)
    {
        auto b0 = steps[0]->getBounds();
        int cx = b0.getCentreX();
        check (img.getPixelAt (cx, b0.getY()) == juce::Colour (0xFF666666),
               "v13 glass: rim reads on the top edge");
        check (img.getPixelAt (cx, b0.getBottom() - 2) == juce::Colour (0xFFFF7A1A),
               "v13 glass: bottom half is orange at 50%");
        check (img.getPixelAt (cx, b0.getY() + 2) == juce::Colour (0xFF3A3A3A),
               "v13 glass: top half is empty glass at 50%");
        auto b4 = steps[4]->getBounds();
        check (img.getPixelAt (b4.getCentreX(), b4.getY() + 2) == juce::Colour (0xFFFF7A1A),
               "v13 glass: full glass reads orange to the top at 100%");
        juce::File out ("/home/hatch/workspace/boom808-check/test/proof-glass-v13.png");
        juce::PNGImageFormat png;
        if (auto stream = out.createOutputStream())
            png.writeImageToStream (img, *stream);

        // v13: right-click a step opens the step menu above it and
        // leaves the step on — it never deletes.
        check (proc.pattern[0][0], "v13 step menu: step 0 is on");
        auto c = steps[0]->getLocalBounds().getCentre();
        steps[0]->mouseDown (synthMouseRight (steps[0], c.x, c.y));
        check (proc.pattern[0][0], "v13 step menu: right-click leaves the step on");
        auto menus = findChildren<StepMenuPopup> (ed.get());
        check (menus.size() == 1 && menus[0]->isVisible(),
               "v13 step menu: the menu opens and is visible");
        if (menus.size() == 1)
            check (menus[0]->getMode() == StepMenuPopup::Drum,
                   "v13 step menu: drum step opens the drum menu");
    }

    // CLEAR arms: one click leaves the pattern intact, two clear it.
    auto clears = findChildren<juce::TextButton> (ed.get());
    juce::TextButton* clearBtn = nullptr;
    for (auto* b : clears)
        if (b->getButtonText() == "CLEAR")
            clearBtn = b;
    check (clearBtn != nullptr, "v13 clear: CLEAR button exists");
    if (clearBtn != nullptr)
    {
        proc.setStep (0, 0, true);
        check (proc.pattern[0][0], "v13 clear: step 0 back on for the clear test");
        clearBtn->onClick();
        check (clearBtn->getButtonText() == "SURE?", "v13 clear: first click arms (SURE?)");
        check (proc.pattern[0][0], "v13 clear: one click leaves the pattern intact");
        clearBtn->onClick();
        check (! proc.pattern[0][0], "v13 clear: second click clears");
        check (clearBtn->getButtonText() == "CLEAR", "v13 clear: button goes back to CLEAR");
        proc.setStep (0, 0, true);
        clearBtn->onClick();
        check (clearBtn->getButtonText() == "SURE?", "v13 clear: re-arms");
        juce::Thread::sleep (3100);
        bed->timerCallback();
        check (clearBtn->getButtonText() == "CLEAR", "v13 clear: timer disarms after 3 s");
        check (proc.pattern[0][0], "v13 clear: timed-out arm leaves the pattern intact");
    }

    // v13: the editor is 1120x600 with the 808 strip showing on startup.
    check (ed->getWidth() == 1120 && ed->getHeight() == 600,
           "v13 editor: 1120x600 with the 808 strip");
    auto strips = findChildren<Strip808> (ed.get());
    check (strips.size() == 1, "v13 strip: the docked strip is a direct child");
    // The full roll strip lives inside the overlay (a grandchild), so
    // it is not a direct child — find it one level down.
    Strip808* rollStrip = nullptr;
    for (int i = 0; i < ed->getNumChildComponents(); ++i)
    {
        auto* c = ed->getChildComponent (i);
        for (int j = 0; j < c->getNumChildComponents(); ++j)
            if (auto* s = dynamic_cast<Strip808*> (c->getChildComponent (j)))
                rollStrip = s;
    }
    check (rollStrip != nullptr, "v13 strip: the full roll strip exists in the overlay");
    check (rollStrip != nullptr && ! rollStrip->getParentComponent()->isVisible(),
           "v13 strip: the full roll starts hidden");
    bool dockedVisible = strips.size() == 1 && strips[0]->isVisible();
    check (dockedVisible, "v13 strip: the docked strip shows on startup");

    // v13: MIX FX opens from its button and starts closed.
    auto panels = findChildren<MixFxPanel> (ed.get());
    check (panels.size() == 1 && ! panels[0]->isVisible(),
           "v13 mix fx: the panel starts closed");
    juce::TextButton* mixFxBtn = nullptr;
    for (auto* b : findChildren<juce::TextButton> (ed.get()))
        if (b->getButtonText() == "MIX FX")
            mixFxBtn = b;
    check (mixFxBtn != nullptr, "v13 mix fx: MIX FX button exists");
    if (mixFxBtn != nullptr && panels.size() == 1)
    {
        mixFxBtn->onClick();
        check (panels[0]->isVisible(), "v13 mix fx: the button opens the panel");
    }

    // v13: channel reorder moves the row, not the drum.
    juce::TextButton* kickLabel = nullptr;
    for (auto* b : findChildren<juce::TextButton> (ed.get()))
        if (b->getButtonText() == "Kick")
            kickLabel = b;
    check (kickLabel != nullptr, "v13 reorder: Kick label exists");
    if (kickLabel != nullptr)
    {
        check (kickLabel->getY() == 118, "v13 reorder: Kick starts on row 0");
        bed->moveChannelToRow (0, 2);
        check (proc.channelOrder[2] == 0, "v13 reorder: Kick moves to display row 2");
        check (kickLabel->getY() == 118 + 2 * 42, "v13 reorder: Kick row moves down");
        check (proc.getOutputBus (0) == 1, "v13 reorder: the bus stays with the drum");
        bed->moveChannelToRow (0, 0);
        check (proc.channelOrder[0] == 0, "v13 reorder: Kick moves back to row 0");
    }

    // v13: the 808 strip paints its notes — a block at the note's
    // pitch, with a glide slope to the next note when the handle
    // reaches it. C2 sits on the bottom row (octave view 2).
    {
        Note808 n1;
        n1.on = true; n1.midi = 36; n1.lengthSteps = 2.5f;
        Note808 n2;
        n2.on = true; n2.midi = 43;
        proc.set808Note (0, n1);
        proc.set808Note (4, n2);
        juce::Image img2 (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
        {
            juce::Graphics g (img2);
            ed->paintEntireComponent (g, false);
        }
        // v13: the strip shares the sequencer grid — downbeat cell
        // 0xFF3A3A3A, plain cell 0xFF242424, rim 0xFF666666, same
        // column alignment as the drum steps (strip at 280,484).
        check (img2.getPixelAt (300, 500) == juce::Colour (0xFF3A3A3A),
               "v13 strip: the downbeat cell reads like a drum step");
        check (img2.getPixelAt (420, 500) == juce::Colour (0xFF242424),
               "v13 strip: the plain cell reads like a drum step");
        check (img2.getPixelAt (407, 500) == juce::Colour (0xFF666666),
               "v13 strip: the cell rim reads");
        // Step 0 block: x 281..386, y 569..581 (strip at 280,484).
        check (img2.getPixelAt (330, 576) == juce::Colour (0xFFFF7A1A),
               "v13 strip: the C2 block paints orange");
        // Step 4 block (G2): x 449..489, y 520..532.
        check (img2.getPixelAt (468, 525) == juce::Colour (0xFFFF7A1A),
               "v13 strip: the G2 block paints orange");
        // v13: the bottom row paints fully — the block's last row
        // (y 580) paints orange and the cell shows below it.
        check (img2.getPixelAt (330, 580) == juce::Colour (0xFFFF7A1A),
               "v13 strip: the bottom-row block paints to its last row");
        check (img2.getPixelAt (300, 581) == juce::Colour (0xFF666666),
               "v13 strip: the cell rim closes the strip's last row");
        check (img2.getPixelAt (330, 583) == juce::Colour (0xFF1B1B1B),
               "v13 strip: the panel shows below the strip");
        juce::File out ("/home/hatch/workspace/boom808-check/test/proof-808-strip-v13.png");
        juce::PNGImageFormat png;
        if (auto stream = out.createOutputStream())
            png.writeImageToStream (img2, *stream);
    }

    // v13 808 feature shots for Bryce: the note menu, the two handles
    // with a glide, an out-of-key note, and the full roll. Each state
    // is set up with the processor API and opened through the same
    // editor code path a real click uses — nothing is hand-drawn.
    {
        auto clear808 = [&]
        {
            for (int s = 0; s < 16; ++s)
            {
                Note808 n;
                proc.set808Note (s, n);
            }
        };
        auto renderEd = [&]
        {
            juce::Image im (juce::Image::RGB, ed->getWidth(), ed->getHeight(), true);
            juce::Graphics g (im);
            ed->paintEntireComponent (g, false);
            return im;
        };
        auto savePng = [] (const juce::Image& im, const char* path)
        {
            juce::File out (path);
            juce::PNGImageFormat png;
            if (auto stream = out.createOutputStream())
                png.writeImageToStream (im, *stream);
        };
        // Hide the Mix FX panel (left open by the earlier test) so it
        // never covers the 808 area in these shots.
        for (auto* p : findChildren<MixFxPanel> (ed.get()))
            p->setVisible (false);

        // 1. The 808 note menu, opened the way a right-click opens it.
        clear808();
        {
            Note808 n;
            n.on = true; n.midi = 36; n.dive = 5; n.split = 1;
            proc.set808Note (2, n);
        }
        bed->show808NoteMenu (2);
        {
            auto menus = findChildren<StepMenuPopup> (ed.get());
            check (menus.size() == 1 && menus[0]->isVisible(),
                   "v13 808 shots: the note menu opens");
            juce::Image im = renderEd();
            // Menu rect (275,254,220,220); (480,460) is clear of every
            // control row, so it reads the menu background 0xFF2A2A2A.
            check (im.getPixelAt (480, 460) == juce::Colour (0xFF2A2A2A),
                   "v13 808 shots: the note menu paints");
            // v13: the ADSR letters read A/D/S/R — v12 rendered "...".
            // A capital letter has strokes at the top and the bottom
            // of its box; an ellipsis only sits on the baseline.
            // Letter boxes (editor coords): x 283..299, y 332/360/388/416.
            auto letterHasStrokes = [&] (int topY)
            {
                bool top = false, bottom = false;
                for (int x = 283; x <= 298; ++x)
                    for (int y = topY; y <= topY + 16; ++y)
                    {
                        auto c = im.getPixelAt (x, y);
                        if (c.getRed() > 200 && c.getGreen() > 200 && c.getBlue() > 200)
                        {
                            if (y <= topY + 8) top = true;
                            if (y >= topY + 9) bottom = true;
                        }
                    }
                return top && bottom;
            };
            check (letterHasStrokes (332), "v13 808 shots: the A label reads");
            check (letterHasStrokes (360), "v13 808 shots: the D label reads");
            check (letterHasStrokes (388), "v13 808 shots: the S label reads");
            check (letterHasStrokes (416), "v13 808 shots: the R label reads");
            savePng (im, "/home/hatch/workspace/boom808-check/test/proof-808-menu-v13.png");
            for (auto* m : menus)
                m->setVisible (false);
        }

        // 2. Two handles: thin grips that only show on hover or
        // selection, with a glide slope when the right handle reaches
        // into the next note. v13 geometry: the C2 block spans
        // x 281..468, y 569..581 (strip at 280,484).
        clear808();
        {
            Note808 n1;
            n1.on = true; n1.midi = 36; n1.lengthSteps = 4.5f; n1.dive = 7;
            proc.set808Note (0, n1);
            Note808 n2;
            n2.on = true; n2.midi = 43;
            proc.set808Note (4, n2);
        }
        auto strips = findChildren<Strip808> (ed.get());
        check (strips.size() == 1, "v13 808 shots: the docked strip is found");
        if (strips.size() == 1)
        {
            strips[0]->clearSelection();
            // No hover, no selection: the grips stay hidden.
            {
                juce::Image im = renderEd();
                check (im.getPixelAt (282, 575) == juce::Colour (0xFFFF7A1A),
                       "v13 808 shots: the left grip hides without hover");
                check (im.getPixelAt (466, 575) == juce::Colour (0xFFFF7A1A),
                       "v13 808 shots: the right grip hides without hover");
            }
            // Hover the note: thin 3 px grips appear at both ends.
            strips[0]->mouseMove (synthMouse (strips[0], 100, 91));
            {
                juce::Image im = renderEd();
                check (im.getPixelAt (282, 575) == juce::Colour (0xFF8A3D00),
                       "v13 808 shots: the left handle grip paints thin and dark");
                check (im.getPixelAt (466, 575) == juce::Colour (0xFF8A3D00),
                       "v13 808 shots: the right handle grip paints thin and dark");
                check (im.getPixelAt (350, 575) == juce::Colour (0xFFFF7A1A),
                       "v13 808 shots: the note block paints orange");
                check (im.getPixelAt (284, 550) == juce::Colour (0xFFC9A227),
                       "v13 808 shots: the dive marker paints muted gold");
                check (im.getPixelAt (458, 550) == juce::Colour (0xFFFF7A1A),
                       "v13 808 shots: the glide slope paints orange");
                savePng (im, "/home/hatch/workspace/boom808-check/test/proof-808-handles-v13.png");
            }
            // Click the note to select it, move the mouse away: the
            // grips stay because the note is selected.
            strips[0]->mouseDown (synthMouse (strips[0], 100, 91));
            strips[0]->mouseUp (synthMouse (strips[0], 100, 91));
            strips[0]->mouseMove (synthMouse (strips[0], 10, 10));
            {
                juce::Image im = renderEd();
                check (im.getPixelAt (282, 575) == juce::Colour (0xFF8A3D00),
                       "v13 808 shots: the grips stay on a selected note");
            }
            strips[0]->clearSelection();
        }

        // 3. Out-of-key note: C# in C minor sits in the gap, purple.
        clear808();
        {
            Note808 n;
            n.on = true; n.midi = 37; n.offScale = true;
            proc.set808Note (6, n);
        }
        {
            juce::Image im = renderEd();
            // Step 6 block: x 533..573, y 562..573 (v13 geometry).
            check (im.getPixelAt (553, 573) == juce::Colour (0xFFB46AFF),
                   "v13 808 shots: the out-of-key note paints purple");
            savePng (im, "/home/hatch/workspace/boom808-check/test/proof-808-outofkey-v13.png");
        }

        // 4. The full piano roll, opened the way the FULL ROLL button
        // opens it: overlay with note names on the left.
        clear808();
        {
            Note808 n1;
            n1.on = true; n1.midi = 36;
            proc.set808Note (0, n1);
            Note808 n2;
            n2.on = true; n2.midi = 43;
            proc.set808Note (4, n2);
        }
        bed->openFullRoll();
        {
            juce::Image im = renderEd();
            // Roll strip block for step 0: x 135..189, y 299..319 —
            // the block now paints fully (v13 geometry fix, no clip).
            check (im.getPixelAt (160, 315) == juce::Colour (0xFFFF7A1A),
                   "v13 808 shots: the full roll paints the note");
            check (im.getPixelAt (160, 300) == juce::Colour (0xFFFF7A1A),
                   "v13 808 shots: the full roll paints the note to its top row");
            savePng (im, "/home/hatch/workspace/boom808-check/test/proof-808-roll-v13.png");
        }
        bed->closeFullRoll();
    }
    return failures;
}

// ---- v13 808 lane ----
// Scale snap, the 808 voice at the right pitch, mono cut (a new note
// retunes the one voice), the dive, the Drag 808 export, and the
// state round-trip (notes, splits, scale, octave, Dives, order).
static double zeroCrossFreq (const std::vector<float>& s, int from, int to)
{
    // Frequency from the sign-change count in [from, to): a clean
    // sine crosses zero twice per cycle. The 2nd harmonic rides on
    // sin(x) * (1 + 0.6 cos x), which never changes sign, and the
    // tanh is monotonic, so the count stays exact.
    int crossings = 0;
    for (int i = from + 1; i < to; ++i)
        if ((s[(size_t) i - 1] < 0.0f) != (s[(size_t) i] < 0.0f))
            ++crossings;
    double secs = (double) (to - from) / kSr;
    return crossings / (2.0 * secs);
}

static std::vector<float> render808 (TrapboxProcessor& proc, FakePlayHead& ph, int blocks)
{
    // Render blocks with the host playing at 140 BPM from ppq 0.
    // The 808 goes to the Mix bus (channels 0-1 of the 2-channel
    // buffer), and no drum steps are set, so channel 0 is the 808.
    std::vector<float> out;
    double ppq = 0.0;
    for (int i = 0; i < blocks; ++i)
    {
        ph.info.setPpqPosition (ppq);
        ph.info.setBpm (kBpm);
        ph.info.setIsPlaying (true);
        juce::AudioBuffer<float> buf (2, kBlock);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buf, midi);
        for (int s = 0; s < kBlock; ++s)
            out.push_back (buf.getSample (0, s));
        ppq += kPpqPerBlock;
    }
    return out;
}

static void test808()
{
    // Scale snap (C minor: C D Eb F G Ab Bb).
    TrapboxProcessor proc;
    proc.set808Scale (0, 1);
    check (proc.snap808ToScale (61) == 62, "808 snap: C# snaps to D in C minor (tie goes up)");
    check (proc.snap808ToScale (62) == 62, "808 snap: D stays D in C minor");
    check (proc.snap808ToScale (63) == 63, "808 snap: Eb stays Eb in C minor");
    check (! proc.note808InScale (61), "808 snap: C# is out of key in C minor");
    check (proc.note808InScale (60), "808 snap: C is in key in C minor");
    check (proc.get808ScaleIntervals().size() == 7, "808 scale: 7 rows for a 7-note scale");
    check (splitPartCount (Note808().split) == 1, "808 split: a new note is whole (1 part)");

    // The 808 voice sounds at the right pitch (C2 = 65.41 Hz).
    {
        TrapboxProcessor p2;
        FakePlayHead ph;
        p2.setPlayHead (&ph);
        p2.prepareToPlay (kSr, kBlock);
        p2.set808Scale (0, 1);
        Note808 n;
        n.on = true; n.midi = 36; n.dive = 0; n.lengthSteps = 5.0f;
        p2.set808Note (0, n);
        p2.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
        auto out = render808 (p2, ph, 60);
        float peak = 0.0f;
        for (float v : out) peak = juce::jmax (peak, std::abs (v));
        check (peak > 0.05f, "808 voice: a C2 note sounds");
        double f = zeroCrossFreq (out, 10 * kBlock, 40 * kBlock);
        std::printf ("  808 voice: measured %.1f Hz (want 65.4)\n", f);
        check (f > 55.0 && f < 76.0, "808 voice: pitch is C2");
    }

    // Mono: a new note cuts the last — the second note retunes the
    // one voice, so the bar after step 4 is the second pitch.
    {
        TrapboxProcessor p2;
        FakePlayHead ph;
        p2.setPlayHead (&ph);
        p2.prepareToPlay (kSr, kBlock);
        p2.set808Scale (0, 1);
        Note808 n1; n1.on = true; n1.midi = 36; n1.lengthSteps = 5.0f;
        Note808 n2; n2.on = true; n2.midi = 43; n2.lengthSteps = 5.0f;
        p2.set808Note (0, n1);
        p2.set808Note (4, n2);
        p2.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
        auto out = render808 (p2, ph, 120);
        double f = zeroCrossFreq (out, 50 * kBlock, 80 * kBlock);
        std::printf ("  808 mono: measured %.1f Hz after step 4 (want 98.0)\n", f);
        check (f > 83.0 && f < 113.0, "808 mono: step 4 retunes the voice to G2");
    }

    // Dive: the note starts sharp and falls to its pitch.
    {
        TrapboxProcessor p2;
        FakePlayHead ph;
        p2.setPlayHead (&ph);
        p2.prepareToPlay (kSr, kBlock);
        Note808 n;
        n.on = true; n.midi = 36; n.dive = 12; n.diveTimeMs = 300.0f; n.lengthSteps = 5.0f;
        p2.set808Note (0, n);
        p2.apvts.getParameter ("playing")->setValueNotifyingHost (1.0f);
        auto out = render808 (p2, ph, 60);
        double early = zeroCrossFreq (out, (int) (0.02 * kSr), (int) (0.12 * kSr));
        double late = zeroCrossFreq (out, (int) (0.35 * kSr), (int) (0.465 * kSr));
        std::printf ("  808 dive: early %.1f Hz, late %.1f Hz\n", early, late);
        check (early > late * 1.3, "808 dive: the note starts sharp and falls");
        check (late > 55.0 && late < 76.0, "808 dive: the note lands on C2");
    }

    // Drag 808 export: notes + pitch bends in the file.
    {
        TrapboxProcessor p2;
        p2.prepareToPlay (kSr, kBlock);
        Note808 n1; n1.on = true; n1.midi = 36; n1.lengthSteps = 5.0f;
        Note808 n2; n2.on = true; n2.midi = 43;
        p2.set808Note (0, n1);
        p2.set808Note (4, n2);
        auto file = p2.write808MidiFile();
        check (file.existsAsFile(), "808 drag: the MIDI file is written");
        juce::MidiFile mf;
        juce::FileInputStream in (file);
        check (mf.readFrom (in), "808 drag: the MIDI file reads back");
        int noteOns = 0, bends = 0;
        bool c2 = false, g2 = false;
        for (int t = 0; t < mf.getNumTracks(); ++t)
        {
            auto* track = mf.getTrack (t);
            for (int i = 0; i < track->getNumEvents(); ++i)
            {
                auto* e = track->getEventPointer (i);
                auto& m = e->message;
                if (m.isNoteOn()) { ++noteOns; if (m.getNoteNumber() == 36) c2 = true; if (m.getNoteNumber() == 43) g2 = true; }
                if (m.isPitchWheel()) ++bends;
            }
        }
        check (noteOns == 2 && c2 && g2, "808 drag: C2 and G2 note-ons export");
        check (bends > 0, "808 drag: the glide exports as pitch bend");
    }

    // State round-trip: notes, splits, scale, octave, Dives, order.
    {
        TrapboxProcessor p2;
        p2.prepareToPlay (kSr, kBlock);
        p2.set808Scale (3, 0);
        p2.set808OctaveView (3);
        p2.set808DivesOn (false);
        p2.setDrumSplit (2, 5, 2);
        for (int i = 0; i < 8; ++i) p2.channelOrder[i] = 7 - i;
        Note808 n;
        n.on = true; n.midi = 41; n.offScale = true; n.lengthSteps = 2.5f;
        n.dive = -4; n.diveTimeMs = 120.0f; n.attack = 0.01f; n.decay = 0.4f;
        n.sustain = 0.6f; n.release = 0.3f; n.startTrim = 0.2f; n.split = 2;
        p2.set808Note (3, n);
        juce::MemoryBlock block;
        p2.getStateInformation (block);
        TrapboxProcessor p3;
        p3.prepareToPlay (kSr, kBlock);
        p3.setStateInformation (block.getData(), (int) block.getSize());
        check (p3.get808ScaleRoot() == 3 && p3.get808ScaleType() == 0, "808 state: scale round-trips");
        check (p3.get808OctaveView() == 3, "808 state: octave view round-trips");
        check (! p3.get808DivesOn(), "808 state: Dives off round-trips");
        check (p3.getDrumSplit (2, 5) == 2, "808 state: drum split round-trips");
        check (p3.channelOrder[0] == 7 && p3.channelOrder[7] == 0, "808 state: channel order round-trips");
        auto m = p3.get808Note (3);
        check (m.on && m.midi == 41 && m.offScale, "808 state: note pitch + off-scale round-trip");
        check (std::abs (m.lengthSteps - 2.5f) < 0.01f, "808 state: note length round-trips");
        check (m.dive == -4 && std::abs (m.diveTimeMs - 120.0f) < 1.0f, "808 state: dive round-trips");
        check (std::abs (m.attack - 0.01f) < 0.002f && std::abs (m.sustain - 0.6f) < 0.01f,
               "808 state: ADSR round-trips");
        check (std::abs (m.startTrim - 0.2f) < 0.01f && m.split == 2, "808 state: trim + split round-trip");
    }
}

int main (int argc, char** argv)
{
    // No "hover" mode: a real mouse never reaches JUCE components
    // under this Xvfb (proven with XQueryPointer: the X server sees
    // the pointer over the window, but no enter event arrives). The
    // hover lock and the hide-timer decision are proven with synthetic
    // events in the "ui" mode instead.
    if (argc > 1 && std::string (argv[1]) == "hover")
    {
        std::printf ("hover mode removed: real-mouse events do not reach JUCE under this Xvfb; see ui mode\n");
        return 0;
    }
    if (argc > 1 && std::string (argv[1]) == "ui")
    {
        int rc = testEditor(); // owns its own GUI init; run under xvfb-run
        int rc2 = testEditorV9();
        int rc3 = testEditorV13();
        return (rc == 0 && rc2 == 0 && rc3 == 0) ? 0 : 1;
    }

    juce::ScopedJuceInitialiser_GUI gui; // GUI init also covers audio mode

    // Default quant is 1 Bar (index 1).
    {
        Runner r;
        check (r.proc.getQuantIndex() == 1, "default quant is 1 Bar");
    }
    testQuant ("quant 1 Bar: PLAY at 8.5 waits for bar 12.0", 1, 8.5, 12.0);
    testQuant ("quant Beat: PLAY at 8.5 waits for beat 9.0", 0, 8.5, 9.0);
    testQuant ("quant 2 Bars: PLAY at 8.5 waits for bar 16.0", 2, 8.5, 16.0);
    testQuant ("quant 4 Bars: PLAY at 8.5 waits for bar 16.0", 3, 8.5, 16.0);
    testQuant ("quant 1 Bar: PLAY on a bar starts at once", 1, 12.0, 12.0);
    testPauseResume();
    testCustomPresets();
    testSamples();
    testV9Basics();
    testPitchClassSlots();
    testMultiOut();
    testVelocity();
    testVelocityStart();
    testMidiGate();
    testMuteCutsVoice();
    testMultiDropAndClearSample();
    testVelocitySnap();
    testMidiDragAllSlots();
    test808();
    testBpmFollowsDaw (100.0, (60.0 / 100.0 / 4.0) * kSr);
    testBpmFollowsDaw (140.0, (60.0 / 140.0 / 4.0) * kSr);

    std::printf (failures == 0 ? "ALL AUDIO TESTS PASSED\n" : "%d TEST(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
