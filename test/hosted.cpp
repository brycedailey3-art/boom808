// Hosted proof for the built Trapbox v10.vst3.
// Loads the plugin through VST3PluginFormat (the way Studio One loads
// it), enables all 9 output buses, and proves the pitch-class slot
// trigger reaches the processor: MIDI note 21 (A) turns PLAY on (the
// "playing" parameter flips to 1), while note 43 (G) leaves it off.
// A state with one kick step in slot A is loaded first, so the slot
// trigger has something to play: the kick must land on its own bus,
// not Mix. The full audio path (onset timing, looping, bus routing)
// is proven in-process by the harness; this proves the built binary.
// Then it opens the editor and saves a direct snapshot as proof the
// UI exists at the right size.
// Usage: trapbox-hosted "<path to Trapbox v10.vst3>" <proof.png>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>
#include <cstdio>

namespace
{
    const double kSr = 44100.0;
    const int kBlock = 512;
    const double kBpm = 140.0;
    int failures = 0;

    void check (bool ok, const char* label)
    {
        std::printf ("[%s] hosted: %s\n", ok ? "PASS" : "FAIL", label);
        if (! ok)
            ++failures;
    }

    struct FakePlayHead : juce::AudioPlayHead
    {
        juce::AudioPlayHead::PositionInfo info;
        juce::Optional<juce::AudioPlayHead::PositionInfo> getPosition() const override
        {
            return info;
        }
    };

    // The "playing" parameter, as the host sees it. Returns -1 if the
    // parameter is not found.
    float getPlayingParam (juce::AudioPluginInstance& inst)
    {
        for (auto* p : inst.getParameters())
            if (p->getName (1024) == "Playing")
                return p->getValue();
        return -1.0f;
    }

    // One MIDI note in the first block, then render. Returns the peak
    // per bus.
    std::array<float, 9> renderTrigger (juce::AudioPluginInstance& inst,
                                        FakePlayHead& ph, double& ppq,
                                        int note, int numBlocks)
    {
        std::array<float, 9> peaks {};
        peaks.fill (0.0f);
        for (int i = 0; i < numBlocks; ++i)
        {
            ph.info.setPpqPosition (ppq);
            ph.info.setBpm (kBpm);
            ph.info.setIsPlaying (true);
            juce::AudioBuffer<float> buf (18, kBlock);
            buf.clear();
            juce::MidiBuffer midi;
            if (i == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
            inst.processBlock (buf, midi);
            for (int b = 0; b < 9; ++b)
                for (int s = 0; s < kBlock; ++s)
                    for (int c = 0; c < 2; ++c)
                        peaks[(size_t) b] = juce::jmax (peaks[(size_t) b],
                                                        std::abs (buf.getSample (b * 2 + c, s)));
            ppq += (double) kBlock / kSr * kBpm / 60.0;
        }
        return peaks;
    }
}

class HostedApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "TrapboxHosted"; }
    const juce::String getApplicationVersion() override { return "1.0.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        auto args = getCommandLineParameterArray();
        if (args.size() < 2)
        {
            std::printf ("USAGE: trapbox-hosted <plugin.vst3> <screenshot.png>\n");
            quit();
            return;
        }
        pluginPath = args[0];
        pngPath = args[1];

        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> descs;
        format.findAllTypesForFile (descs, pluginPath);
        check (! descs.isEmpty(), "the built .vst3 is found");
        if (descs.isEmpty())
        {
            quit();
            return;
        }
        std::printf ("FOUND: %s\n", descs[0]->name.toRawUTF8());
        check (descs[0]->name == "Trapbox v10", "the built plugin is named Trapbox v10");
        check (descs[0]->version == "10.0.0", "the built plugin is version 10.0.0");

        juce::String error;
        instance = format.createInstanceFromDescription (*descs[0], kSr, kBlock, error);
        check (instance != nullptr, "the instance is created");
        if (instance == nullptr)
        {
            std::printf ("FAIL: createInstance failed: %s\n", error.toRawUTF8());
            quit();
            return;
        }

        // Enable all 9 buses, stereo (what Studio One does when the
        // instrument's outputs are added). Without this the extra buses
        // read 0 channels and the drums fall back to Mix.
        juce::AudioProcessor::BusesLayout layout;
        for (int b = 0; b < 9; ++b)
            layout.outputBuses.add (juce::AudioChannelSet::stereo());
        check (instance->setBusesLayout (layout), "the host enables all 9 buses");
        check (instance->getBusCount (false) == 9, "9 output buses");

        instance->prepareToPlay (kSr, kBlock);

        // Load a state with one kick step in slot A, so the slot
        // trigger has something to play. Only the SLOTS element is
        // needed: missing parameters fall back to their defaults.
        // A VST3PluginInstance takes its state wrapped as base64 in a
        // <VST3PluginState><IComponent> element — a bare processor
        // blob is silently ignored.
        {
            auto xml = std::make_unique<juce::XmlElement> ("STATE");
            auto* slots = new juce::XmlElement ("SLOTS");
            slots->setAttribute ("current", 0);
            slots->setAttribute ("s0ch0", "1000000000000000");
            xml->addChildElement (slots);
            juce::MemoryBlock procState;
            juce::AudioProcessor::copyXmlToBinary (*xml, procState);
            juce::XmlElement wrap ("VST3PluginState");
            wrap.createNewChildElement ("IComponent")
                ->addTextElement (procState.toBase64Encoding());
            juce::MemoryBlock mb;
            juce::AudioProcessor::copyXmlToBinary (wrap, mb);
            instance->setStateInformation (mb.getData(), (int) mb.getSize());
            // Read the state back: the kick step must have landed in slot A.
            {
                juce::MemoryBlock back;
                instance->getStateInformation (back);
                bool ok = false;
                if (auto backXml = juce::AudioProcessor::getXmlFromBinary (back.getData(), (int) back.getSize()))
                {
                    if (auto* comp = backXml->getChildByName ("IComponent"))
                    {
                        juce::MemoryBlock raw;
                        if (raw.fromBase64Encoding (comp->getAllSubText()))
                        {
                            if (auto procXml = juce::AudioProcessor::getXmlFromBinary (raw.getData(), (int) raw.getSize()))
                            {
                                if (auto* s = procXml->getChildByName ("SLOTS"))
                                {
                                    std::printf ("  hosted state back: s0ch0=%s current=%d\n",
                                                 s->getStringAttribute ("s0ch0").toRawUTF8(),
                                                 s->getIntAttribute ("current", -1));
                                    ok = s->getStringAttribute ("s0ch0") == "1000000000000000";
                                }
                            }
                        }
                    }
                }
                check (ok, "the kick step lands in slot A");
            }
        }

        FakePlayHead ph;
        instance->setPlayHead (&ph);
        double ppq = 0.0;

        // Note 43 is a G: inert in v10, PLAY stays off, silence.
        {
            auto peaks = renderTrigger (*instance, ph, ppq, 43, 100);
            check (getPlayingParam (*instance) == 0.0f, "note 43 (G) leaves PLAY off");
            check (peaks[0] < 0.01f && peaks[1] < 0.01f, "note 43 (G) is silent");
        }

        // Note 21 is an A: slot A triggers, PLAY turns on, the kick
        // sounds on its own bus, Mix stays silent. 200 blocks cover
        // the 1-bar boundary at ppq 4.0, where the slot starts.
        ppq = 0.0;
        {
            auto peaks = renderTrigger (*instance, ph, ppq, 21, 200);
            std::printf ("  hosted slot A: mix %.3f kick-bus %.3f snare-bus %.3f\n",
                         peaks[0], peaks[1], peaks[2]);
            check (getPlayingParam (*instance) == 1.0f, "note 21 (A) turns PLAY on");
            check (peaks[1] > 0.15f, "slot A kick sounds on its own bus");
            check (peaks[0] < 0.01f, "Mix stays silent when the kick is on its bus");
            check (peaks[2] < 0.01f, "snare bus stays silent");
        }

        // Note 45 is an A in another octave: slot A again, PLAY stays on.
        ppq = 0.0;
        {
            auto peaks = renderTrigger (*instance, ph, ppq, 45, 200);
            check (getPlayingParam (*instance) == 1.0f, "note 45 (A) keeps PLAY on");
            check (peaks[1] > 0.15f, "slot A kick still sounds on its bus");
        }

        // Mix-only layout: the host has not added the drum outputs,
        // so buses 1-8 are disabled and the kick falls back to Mix.
        // (A host that enables all 9 buses always hands an 18-channel
        // buffer, so a 2-channel buffer with 9 buses enabled cannot
        // happen; the layout, not the buffer size, is the real trigger.)
        {
            instance->releaseResources();
            juce::AudioProcessor::BusesLayout mixOnly;
            mixOnly.outputBuses.add (juce::AudioChannelSet::stereo());
            for (int b = 1; b < 9; ++b)
                mixOnly.outputBuses.add (juce::AudioChannelSet::disabled());
            check (instance->setBusesLayout (mixOnly), "the host enables Mix only");
            check (instance->getChannelCountOfBus (false, 1) == 0,
                   "disabled drum buses read 0 channels");
            instance->prepareToPlay (kSr, kBlock);
            instance->setPlayHead (&ph);
            ppq = 0.0;

            float mixPeak = 0.0f;
            for (int i = 0; i < 200; ++i) // 200 blocks pass the 1-bar boundary
            {
                ph.info.setPpqPosition (ppq);
                ph.info.setBpm (kBpm);
                ph.info.setIsPlaying (true);
                juce::AudioBuffer<float> buf (2, kBlock);
                buf.clear();
                juce::MidiBuffer midi;
                if (i == 0)
                    midi.addEvent (juce::MidiMessage::noteOn (1, 21, (juce::uint8) 100), 0);
                instance->processBlock (buf, midi);
                for (int s = 0; s < kBlock; ++s)
                    mixPeak = juce::jmax (mixPeak, std::abs (buf.getSample (0, s)));
                ppq += (double) kBlock / kSr * kBpm / 60.0;
            }
            std::printf ("  hosted Mix-only fallback: mix %.3f\n", mixPeak);
            check (mixPeak > 0.15f, "Mix-only layout falls back to Mix");
        }

        // Editor proof: size + direct snapshot. The hosted editor is a
        // VST3 view wrapper, so the step buttons are not reachable from
        // here; the in-process UI test covers them.
        std::unique_ptr<juce::AudioProcessorEditor> editor (instance->createEditor());
        check (editor != nullptr, "createEditor returns an editor");
        if (editor != nullptr)
        {
            std::printf ("EDITOR: %d x %d\n", editor->getWidth(), editor->getHeight());
            check (editor->getWidth() == 1120 && editor->getHeight() == 468,
                   "editor is 1120x468");
            // Offscreen paint of the whole editor tree. A plain
            // createComponentSnapshot comes out blank for a hosted VST3
            // view on Linux; paintEntireComponent paints the JUCE
            // component tree directly.
            juce::Image shot (juce::Image::RGB, editor->getWidth(), editor->getHeight(), true);
            {
                juce::Graphics g (shot);
                editor->paintEntireComponent (g, true);
            }
            juce::FileOutputStream out { juce::File (pngPath) };
            if (out.openedOk())
            {
                juce::PNGImageFormat fmt;
                fmt.writeImageToStream (shot, out);
                std::printf ("SCREENSHOT: %s (%d x %d)\n", pngPath.toRawUTF8(),
                             shot.getWidth(), shot.getHeight());
            }
            else
            {
                check (false, "screenshot writes");
            }
        }

        std::printf (failures == 0 ? "ALL HOSTED TESTS PASSED\n"
                                   : "%d HOSTED TEST(S) FAILED\n", failures);
        quit();
    }

    void shutdown() override { instance.reset(); }
    void systemRequestedQuit() override { quit(); }

private:
    juce::String pluginPath, pngPath;
    std::unique_ptr<juce::AudioPluginInstance> instance;
};

START_JUCE_APPLICATION (HostedApp)
