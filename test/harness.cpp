// Trapbox v10 harness: a fake DAW playhead drives the processor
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
    juce::File kickFile ("/home/hatch/workspace/boom808/samples/kick.wav");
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
        juce::File ("/home/hatch/workspace/boom808/samples/snare.wav"));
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
    check (img.getWidth() == 1120 && img.getHeight() == 468,
           "editor: 1120x468 with tabs on top");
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
    juce::File out ("/home/hatch/workspace/boom808/test/proof-ui-v10.png");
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
        juce::File out2 ("/home/hatch/workspace/boom808/test/proof-popup-v10.png");
        if (auto stream = out2.createOutputStream())
            png.writeImageToStream (img2, *stream);
        // v7 Samples page: load a sample, switch tabs, render again —
        // the 8 x 16 box grid must draw, with the filled box named.
        proc.loadSampleFromFile (0, 0,
            juce::File ("/home/hatch/workspace/boom808/samples/kick.wav"));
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
        juce::File out3 ("/home/hatch/workspace/boom808/test/proof-samples-v10.png");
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
    check (proc.getName() == "Trapbox v10", "v10: name is Trapbox v10");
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
    // The wheel clamps at 5%..100%.
    proc.setStepVelocity (0, 0, 2.0f);
    check (proc.getStepVelocity (0, 0) == 1.0f, "velocity: clamps at 1.0");
    proc.setStepVelocity (0, 0, 0.0f);
    check (proc.getStepVelocity (0, 0) == 0.05f, "velocity: clamps at 0.05");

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
    check (ed->getWidth() == 1120 && ed->getHeight() == 468,
           "v9 editor: 1120x468 with the output column");
    auto* bed = dynamic_cast<TrapboxEditor*> (ed.get());
    check (bed != nullptr, "v9 editor: editor is a TrapboxEditor");
    if (bed == nullptr)
        return 1;

    // 9 combo boxes: 1 SYNC + 8 output pickers. The kick picker reads
    // its default: its own bus, Stereo 2 Kick.
    auto boxes = findChildren<juce::ComboBox> (ed.get());
    check (boxes.size() == 9, "v9 editor: 9 combo boxes (SYNC + 8 outputs)");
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
            // triggerClick posts the click as a message: pump the loop
            // so it lands, then the delete has run.
            row4Trash->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
            check (proc.getPresetCount (0) == 4, "v9 trash: click deletes the custom preset");
        }
        bed->closePatternPopup();
    }

    // Sample picker: click a sample, the list closes at once.
    proc.loadSampleFromFile (0, 0,
        juce::File ("/home/hatch/workspace/boom808/samples/kick.wav"));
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
        return (rc == 0 && rc2 == 0) ? 0 : 1;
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
    testBpmFollowsDaw (100.0, (60.0 / 100.0 / 4.0) * kSr);
    testBpmFollowsDaw (140.0, (60.0 / 140.0 / 4.0) * kSr);

    std::printf (failures == 0 ? "ALL AUDIO TESTS PASSED\n" : "%d TEST(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
