#include "Project.h"
#include "PluginHost.h"
#include "Effects.h"

#include <cmath>
#include <limits>

namespace
{
constexpr double rate = 48000.0;
constexpr int blockSize = 256;

/** Test/message thread only: model edits and offline callbacks run sequentially. */
struct TrackEditFixture
{
    daw::Engine engine;
    daw::SamplePool pool;
    daw::Project project { engine, pool };
    const juce::File file { "/virtual/track-edit-dc.wav" };

    TrackEditFixture()
    {
        engine.prepare (rate, blockSize);
        auto sample = std::make_shared<daw::SampleData>();
        sample->sampleRate = rate;
        sample->name = "DC";
        sample->buffer.setSize (1, 96000);
        for (int i = 0; i < sample->getNumFrames(); ++i)
            sample->buffer.setSample (0, i, 0.5f);
        pool.insert (daw::SamplePool::keyFor (file), sample);
    }

    juce::ValueTree audio (const juce::String& name, float pan)
    {
        auto track = project.addTrack (name);
        project.setTrackPan (track, pan);
        project.addClip (track, file, 0.0);
        return track;
    }

    juce::ValueTree midi()
    {
        auto track = project.addTrack ("Keys", daw::Project::TrackKind::midi);
        const auto clip = project.addMidiClip (track, 0.0, 4.0);
        project.addNote (clip, 60, 0.0, 2.0, 0.8f);
        return track;
    }

    juce::AudioBuffer<float> render (int samples = 8192)
    {
        juce::AudioBuffer<float> out (2, samples);
        engine.render (out, samples);
        return out;
    }

    juce::AudioBuffer<float> play (int samples = 8192)
    {
        engine.getTransport().setPositionBeats (0.0);
        engine.getTransport().play();
        return render (samples);
    }
};
}

/** Verifies undoable track edits and paste through both the document and rendered audio. */
class TrackEditTests final : public juce::UnitTest
{
public:
    TrackEditTests() : juce::UnitTest ("Track edits", "diyDaw") {}

    void runTest() override
    {
        testSlots();
        testDelete();
        testSlotCollision();
        testDuplicate();
        testMoveAndCapacity();
        testPaste();
        testReplace();
        testPlugins();
    }

private:
    void expectChannel (const juce::AudioBuffer<float>& out, int channel, float value)
    {
        float error = 0.0f;
        for (int i = 4096; i < out.getNumSamples(); ++i)
        {
            const auto sample = out.getSample (channel, i);
            if (! std::isfinite (sample))
            {
                expect (false, "Non-finite rendered sample");
                return;
            }
            error = juce::jmax (error, std::abs (sample - value));
        }
        expectWithinAbsoluteError (error, 0.0f, 2.0e-5f);
    }

    void expectSound (const juce::AudioBuffer<float>& out, int channel)
    {
        expect (out.getRMSLevel (channel, 2048, out.getNumSamples() - 2048) > 1.0e-4f);
    }

    void expectMasterLast (daw::Project& project)
    {
        const auto state = project.getState();
        expect (state.getChild (state.getNumChildren() - 1) == project.getMaster());
    }

    void testSlots()
    {
        beginTest ("Released holes are silent, lowest free slot is reused, specific claims and reset work");
        TrackEditFixture f;
        const auto first = f.engine.addTrack();
        expectEquals (first, 0);
        expectEquals (f.engine.addTrack(), 1);
        expect (! f.engine.claimTrack (first));
        expect (! f.engine.claimTrack (-1));
        expect (! f.engine.claimTrack (daw::Engine::maxTracks));
        auto& old = f.engine.getTrack (first);
        old.setSolo (true);
        old.setMute (true);
        old.setGainDb (-20.0f);
        old.setPan (1.0f);
        old.setInstrumentEnabled (true);
        old.pushLiveNote (60, 1.0f, true);
        f.play();
        f.engine.setIsolatedTrack (first);
        f.engine.releaseTrack (first);
        expectEquals (f.engine.getIsolatedTrack(), -1);
        expectEquals (f.engine.getNumTracks(), 2);
        expectChannel (f.render(), 0, 0.0f);
        expectChannel (f.render(), 1, 0.0f);
        expect (! old.isSoloed() && ! old.isMuted() && ! old.isInstrumentEnabled());
        expectEquals (old.getGainDb(), 0.0f);
        expectEquals (old.getPan(), 0.0f);
        expectEquals (f.engine.addTrack(), first);
        old.setInstrumentEnabled (true);
        expectChannel (f.render(), 0, 0.0f); // old sounding voices must not leak into reuse
        f.engine.resetTracks();
        expectEquals (f.engine.getNumTracks(), 0);
        expect (f.engine.claimTrack (5));
        expectEquals (f.engine.getNumTracks(), 6);
        expectEquals (f.engine.addTrack(), 0);
    }

    void testDelete()
    {
        beginTest ("Delete / undo / redo / undo restores audio, devices, automation and mixer");
        TrackEditFixture f;
        const auto track = f.audio ("Original", -1.0f);
        f.project.setTrackGain (track, -6.0f);
        const auto effect = f.project.addEffect (track, "delay");
        f.project.setEffectEnabled (effect, false);
        f.project.setDeviceParam (effect, daw::DelayEffect::mix, 0.2f);
        const auto lane = f.project.getOrCreateAutomationLane (track, "pan");
        f.project.addAutomationPoint (lane, 0.0, -1.0f);
        const auto before = f.project.getState().createCopy();
        expectChannel (f.play(), 0, 0.5f * juce::Decibels::decibelsToGain (-6.0f));
        f.project.beginTransaction ("Delete track");
        f.project.deleteTrack (track);
        expectEquals (f.project.getNumTracks(), 0);
        expect (f.project.getEffectInstance (effect) == nullptr);
        expectChannel (f.render(), 0, 0.0f);

        for (int cycle = 0; cycle < 2; ++cycle)
        {
            expect (f.project.undo());
            expect (f.project.getState().isEquivalentTo (before));
            expectEquals (f.project.getEngineTrack (track).getGainDb(), -6.0f);
            expectEquals (f.project.getEngineTrack (track).getPan(), -1.0f);
            const auto instance = f.project.getEffectInstance (effect);
            expect (instance != nullptr);
            if (instance != nullptr)
                expectWithinAbsoluteError (instance->getParam (daw::DelayEffect::mix), 0.2f, 1.0e-6f);
            expectChannel (f.play(), 0, 0.5f * juce::Decibels::decibelsToGain (-6.0f));
            if (cycle == 0)
            {
                expect (f.project.redo());
                expectChannel (f.render(), 0, 0.0f);
            }
        }

        beginTest ("Restored MIDI synth parameters and notes reach the engine");
        TrackEditFixture midi;
        const auto keys = midi.midi();
        midi.project.setDeviceParam (daw::Project::getDevice (keys), daw::Synth::filterCutoff, 1234.0f);
        midi.project.setTrackMute (keys, true);
        midi.project.setTrackSolo (keys, true);
        midi.project.beginTransaction ("Delete MIDI");
        midi.project.deleteTrack (keys);
        expect (midi.project.undo());
        expect (midi.project.getEngineTrack (keys).isMuted());
        expect (midi.project.getEngineTrack (keys).isSoloed());
        expectEquals (midi.project.getEngineTrack (keys).getSynth().getParam (daw::Synth::filterCutoff), 1234.0f);
        midi.project.setTrackMute (keys, false);
        expectSound (midi.play(), 0);
    }

    void testSlotCollision()
    {
        beginTest ("Undo delete after non-undoable track addition relocates the restored track");
        TrackEditFixture f;
        const auto a = f.audio ("A", -1.0f);
        const auto oldIndex = (int) a[daw::ids::engineIndex];
        f.project.beginTransaction ("Delete A");
        f.project.deleteTrack (a);
        auto b = f.project.addTrack ("B");
        // Fixture setup without undo, so undo below still addresses the deletion of A.
        b.setProperty (daw::ids::pan, 1.0, nullptr);
        b.appendChild (a.getChildWithName (daw::ids::CLIP).createCopy(), nullptr);
        expectEquals ((int) b[daw::ids::engineIndex], oldIndex);
        auto out = f.play();
        expectChannel (out, 0, 0.0f);
        expectChannel (out, 1, 0.5f);
        expect (f.project.undo());
        expect ((int) a[daw::ids::engineIndex] != (int) b[daw::ids::engineIndex]);
        out = f.play();
        expectChannel (out, 0, 0.5f);
        expectChannel (out, 1, 0.5f);
        expect (f.project.redo());
        out = f.play();
        expectChannel (out, 0, 0.0f);
        expectChannel (out, 1, 0.5f);
        expect (f.project.undo());
        out = f.play();
        expectChannel (out, 0, 0.5f);
        expectChannel (out, 1, 0.5f);
        expectMasterLast (f.project);

        beginTest ("Device uids in deletion undo history are not reused by new MIDI tracks");
        TrackEditFixture midi;
        const auto original = midi.midi();
        const auto uid = daw::Project::getDevice (original)[daw::ids::uid];
        midi.project.beginTransaction ("Delete");
        midi.project.deleteTrack (original);
        const auto added = midi.project.addTrack ({}, daw::Project::TrackKind::midi);
        expect (daw::Project::getDevice (added)[daw::ids::uid] != uid);
        expect (midi.project.undo());
        expect (daw::Project::getDevice (original)[daw::ids::uid] == uid);
    }

    void testDuplicate()
    {
        beginTest ("Duplicate MIDI track remaps synth/effect uids and automation, and renders independently");
        TrackEditFixture f;
        const auto track = f.midi();
        f.project.setTrackPan (track, -1.0f);
        f.project.setTrackGain (track, -3.0f);
        const auto effect = f.project.addEffect (track, "delay");
        f.project.setEffectEnabled (effect, false);
        const auto target = daw::Project::getDeviceParamTargetId (effect, daw::DelayEffect::mix);
        f.project.addAutomationPoint (f.project.getOrCreateAutomationLane (track, target), 0.0, 0.25f);
        f.project.beginTransaction ("Duplicate track");
        const auto copy = f.project.duplicateTrack (track);
        expect (copy.isValid());
        expect (f.project.getTrack (1) == copy);
        expectEquals (copy[daw::ids::name].toString(), juce::String ("Keys copy"));
        expectEquals (daw::Project::getTrackGain (copy), -3.0f);
        expect ((int) copy[daw::ids::engineIndex] != (int) track[daw::ids::engineIndex]);
        expect (daw::Project::getDevice (copy)[daw::ids::uid] != daw::Project::getDevice (track)[daw::ids::uid]);
        const auto copyEffect = f.project.getEffects (copy)[0];
        expect (copyEffect[daw::ids::uid] != effect[daw::ids::uid]);
        const auto copyTarget = daw::Project::getDeviceParamTargetId (copyEffect, daw::DelayEffect::mix);
        expect (daw::Project::getAutomationLane (copy, copyTarget).isValid());
        expect (! daw::Project::getAutomationLane (copy, target).isValid());
        expect (f.project.getEffectInstance (copyEffect) != f.project.getEffectInstance (effect));
        expectMasterLast (f.project);
        expect (f.project.undo());
        expectEquals (f.project.getNumTracks(), 1);
        expect (f.project.redo());
        f.project.setTrackPan (copy, 1.0f);
        const auto copyLane = daw::Project::getAutomationLane (copy, copyTarget);
        f.project.moveAutomationPoint (copyLane.getChild (0), 0.0, 0.75f);
        const auto out = f.play();
        expectSound (out, 0);
        expectSound (out, 1);
        expectEquals (f.project.getEffectInstance (effect)->getParam (daw::DelayEffect::mix), 0.25f);
        expectEquals (f.project.getEffectInstance (copyEffect)->getParam (daw::DelayEffect::mix), 0.75f);
    }

    void testMoveAndCapacity()
    {
        beginTest ("Moves clamp to the track range, preserve slots and MASTER, and undo/redo");
        TrackEditFixture f;
        const auto a = f.project.addTrack ("A");
        const auto b = f.project.addTrack ("B");
        const auto c = f.project.addTrack ("C");
        const auto before = f.project.getState().createCopy();
        f.project.beginTransaction ("Move A");
        f.project.moveTrack (a, 100);
        expect (f.project.getTrack (0) == b && f.project.getTrack (1) == c && f.project.getTrack (2) == a);
        expectMasterLast (f.project);
        expect (f.project.undo());
        expect (f.project.getState().isEquivalentTo (before));
        expect (f.project.redo());
        f.project.beginTransaction ("Move A back");
        f.project.moveTrack (a, -100);
        expect (f.project.getState().isEquivalentTo (before));
        expectMasterLast (f.project);
        f.project.beginTransaction ("Invalid moves");
        f.project.moveTrack (f.project.getMaster(), 0);
        f.project.moveTrack ({}, 0);
        f.project.deleteTrack (a.createCopy());
        expect (! f.project.duplicateTrack (a.createCopy()).isValid());
        expect (f.project.getState().isEquivalentTo (before));

        beginTest ("Full engine rejects duplication without changing the document or undo history");
        TrackEditFixture full;
        full.project.newDocument (daw::Engine::maxTracks);
        full.project.beginTransaction ("Rename");
        full.project.setTrackName (full.project.getTrack (0), "Renamed");
        const auto allTracks = full.project.getState().createCopy();
        expect (! full.project.duplicateTrack (full.project.getTrack (0)).isValid());
        expect (full.project.getState().isEquivalentTo (allTracks));
        expect (full.project.undo());
        expect (full.project.getTrack (0)[daw::ids::name].toString() != "Renamed");
    }

    void testPaste()
    {
        beginTest ("Audio paste from a detached clipboard preserves properties and overwrites with undo");
        TrackEditFixture f;
        const auto track = f.audio ("Audio", -1.0f);
        const auto original = track.getChildWithName (daw::ids::CLIP);
        f.project.trimClipStart (original, 1.0);
        f.project.trimClipEnd (original, 2.0);
        f.project.setClipLooping (original, true);
        const auto clipboard = original.createCopy();
        f.project.deleteClip (original);
        const auto longClip = f.project.addClip (track, f.file, 0.0); // [0,4)
        const auto before = f.project.getState().createCopy();
        f.project.beginTransaction ("Paste audio");
        const auto pasted = f.project.pasteClip (track, clipboard, 1.0); // [1,2), splits old clip
        expect (pasted.isValid() && pasted != clipboard && ! clipboard.getParent().isValid());
        expectEquals (track.getNumChildren(), 3);
        expectEquals (daw::Project::getClipLength (longClip), 1.0);
        expectEquals (daw::Project::getClipOffset (pasted), 0.5);
        expect (daw::Project::isClipLooping (pasted));
        const auto audio = f.play (72000);
        expectWithinAbsoluteError (audio.getSample (0, 36000), 0.5f, 1.0e-6f); // inside paste
        expectWithinAbsoluteError (audio.getSample (0, 60000), 0.5f, 1.0e-6f); // right remnant
        expect (f.project.undo());
        expect (f.project.getState().isEquivalentTo (before));
        expect (f.project.redo());
        expect (pasted.getParent() == track);

        beginTest ("MIDI paste retains independent note content, loop length and offsets after original deletion");
        const auto midi = f.midi();
        const auto clip = midi.getChildWithName (daw::ids::CLIP);
        f.project.trimClipStart (clip, 0.5);
        const auto notes = clip.createCopy();
        f.project.deleteClip (clip);
        f.project.setTrackPan (midi, 1.0f);
        const auto victim = f.project.addMidiClip (midi, 1.0, 1.0);
        f.project.beginTransaction ("Paste MIDI");
        const auto midiPaste = f.project.pasteClip (midi, notes, -1.0);
        expect (midiPaste.isValid());
        expect (! victim.getParent().isValid());
        expectEquals (daw::Project::getClipStart (midiPaste), 0.0);
        expectEquals (daw::Project::getClipOffsetBeats (midiPaste), 0.5);
        expectEquals (daw::Project::getClipLoopLength (midiPaste), 4.0);
        expect (midiPaste.getChild (0).isEquivalentTo (notes.getChild (0)));
        expect (midiPaste.getChild (0) != notes.getChild (0));
        expect (f.project.undo());
        expect (victim.getParent() == midi);
        expect (f.project.redo());
        f.project.setClipLooping (midiPaste, false);
        f.project.moveNote (midiPaste.getChild (0), 0.5, 60);
        expectSound (f.play(), 1);

        beginTest ("Invalid paste and kind mismatch leave the project unchanged");
        const auto unchanged = f.project.getState().createCopy();
        expect (! f.project.pasteClip (midi, clipboard, 0.0).isValid());
        expect (! f.project.pasteClip (track, notes, 0.0).isValid());
        expect (! f.project.pasteClip (f.project.getMaster(), clipboard, 0.0).isValid());
        expect (! f.project.pasteClip (track.createCopy(), clipboard, 0.0).isValid());
        expect (! f.project.pasteClip (track, {}, 0.0).isValid());
        expect (! f.project.pasteClip (track, juce::ValueTree (daw::ids::CLIP), 0.0).isValid());
        expect (! f.project.pasteClip (track, clipboard, std::numeric_limits<double>::infinity()).isValid());
        expect (! f.project.pasteClip (track, clipboard, std::numeric_limits<double>::quiet_NaN()).isValid());
        auto malformed = clipboard.createCopy();
        malformed.setProperty (daw::ids::kind, "unknown", nullptr);
        expect (! f.project.pasteClip (track, malformed, 0.0).isValid());
        malformed.setProperty (daw::ids::kind, "audio", nullptr);
        malformed.setProperty (daw::ids::length, -1.0, nullptr);
        expect (! f.project.pasteClip (track, malformed, 0.0).isValid());
        expect (f.project.getState().isEquivalentTo (unchanged));
    }

    void testReplace()
    {
        beginTest ("loadFrom and newDocument reset sparse/reused slots and clear undo history");
        TrackEditFixture f;
        f.project.newDocument (0, 3);
        const auto first = f.project.getTrack (0);
        f.project.deleteTrack (f.project.getTrack (1));
        juce::TemporaryFile saved (".diydaw");
        expect (f.project.saveTo (saved.getFile()).wasOk());
        f.project.deleteTrack (first);
        expect (f.project.loadFrom (saved.getFile()).wasOk());
        expectEquals (f.project.getNumTracks(), 2);
        expectEquals (f.engine.getNumTracks(), 2);
        expectEquals ((int) f.project.getTrack (0)[daw::ids::engineIndex], 0);
        expectEquals ((int) f.project.getTrack (1)[daw::ids::engineIndex], 1);
        expect (! f.project.undo());
        f.project.deleteTrack (f.project.getTrack (0));
        f.project.newDocument (1);
        expectEquals (f.engine.getNumTracks(), 1);
        expectEquals ((int) f.project.getTrack (0)[daw::ids::engineIndex], 0);
        expectEquals ((int) f.project.addTrack()[daw::ids::engineIndex], 1);
        expect (! f.project.undo());
        expectMasterLast (f.project);
    }

    juce::AudioProcessorParameter* parameter (daw::Project& project, juce::ValueTree device)
    {
        auto* plugin = project.getPluginInstance (device);
        expect (plugin != nullptr, project.getPluginError (device));
        if (plugin != nullptr)
            for (auto* p : plugin->getParameters())
                if (p->getName (64).equalsIgnoreCase (daw::Project::isEffect (device) ? "gain" : "level"))
                    return p;
        expect (false, "Missing test plugin parameter");
        return nullptr;
    }

    void testPlugins()
    {
        daw::PluginHost host ([] (juce::AudioPluginFormatManager& manager)
        {
            juce::addHeadlessDefaultFormatsToManager (manager);
        });
        host.setExtraSearchPaths (juce::FileSearchPath (DAW_TEST_PLUGIN_DIR));
        host.scanNow();

        for (const auto& format : { "VST3", "LV2" })
        {
            beginTest (juce::String (format) + " track duplication/deletion captures live instrument and effect state");
            juce::PluginDescription synth, gain;
            for (const auto& description : host.getKnownPlugins().getTypes())
                if (description.pluginFormatName == format)
                {
                    if (description.name == "diyDaw Test Synth") synth = description;
                    if (description.name == "diyDaw Test Gain") gain = description;
                }
            expect (synth.name.isNotEmpty() && gain.name.isNotEmpty());
            if (synth.name.isEmpty() || gain.name.isEmpty())
                continue;

            TrackEditFixture f;
            f.project.setPluginHost (&host);
            const auto track = f.midi();
            f.project.setPluginInstrument (track, synth);
            const auto instrument = daw::Project::getDevice (track);
            const auto effect = f.project.addPluginEffect (track, gain);
            for (const auto& device : { instrument, effect })
                if (auto* p = parameter (f.project, device))
                    p->setValueNotifyingHost (0.37f);
            f.render(); // LV2 parameter edits take effect in an audio callback

            f.project.beginTransaction ("Duplicate plugins");
            const auto copy = f.project.duplicateTrack (track);
            const auto copyInstrument = daw::Project::getDevice (copy);
            const auto copyEffect = f.project.getEffects (copy)[0];
            f.render();
            for (const auto& device : { copyInstrument, copyEffect })
                if (auto* p = parameter (f.project, device))
                    expectWithinAbsoluteError (p->getValue(), 0.37f, 1.0e-6f);
            expect (f.project.getPluginInstance (instrument) != f.project.getPluginInstance (copyInstrument));
            expect (f.project.getPluginInstance (effect) != f.project.getPluginInstance (copyEffect));
            for (const auto& device : { copyInstrument, copyEffect })
                if (auto* p = parameter (f.project, device))
                    p->setValueNotifyingHost (0.49f);
            f.render();
            expect (f.project.undo());
            expect (! copy.getParent().isValid());
            expect (f.project.redo());
            f.render();
            for (const auto& device : { copyInstrument, copyEffect })
                if (auto* p = parameter (f.project, device))
                    expectWithinAbsoluteError (p->getValue(), 0.49f, 1.0e-6f);
            for (const auto& device : { instrument, effect })
                if (auto* p = parameter (f.project, device))
                    p->setValueNotifyingHost (0.61f);
            f.render();
            f.project.beginTransaction ("Delete plugins");
            f.project.deleteTrack (track);
            expect (f.project.getPluginInstance (instrument) == nullptr);
            expect (f.project.getPluginInstance (effect) == nullptr);
            for (int cycle = 0; cycle < 2; ++cycle)
            {
                expect (f.project.undo());
                f.render();
                for (const auto& device : { instrument, effect })
                    if (auto* p = parameter (f.project, device))
                        expectWithinAbsoluteError (p->getValue(), 0.61f, 1.0e-6f);
                if (cycle == 0)
                    expect (f.project.redo());
            }
            f.project.setTrackPan (track, -1.0f);
            f.project.setTrackPan (copy, 1.0f);
            const auto out = f.play();
            expectSound (out, 0);
            expectSound (out, 1);
        }

        beginTest ("moveClips moves a group together, keeping identity, as one undo step");
        {
            TrackEditFixture f;
            f.project.newDocument (0, 3);
            const auto a = f.project.getTrack (0), b = f.project.getTrack (1), c = f.project.getTrack (2);
            const auto first = f.project.addMidiClip (a, 0.0, 2.0);
            const auto second = f.project.addMidiClip (a, 2.0, 2.0);
            const auto other = f.project.addMidiClip (b, 0.0, 4.0);
            const auto bystander = f.project.addMidiClip (c, 3.0, 4.0);

            // Overlap inside the group (first lands where second was) must not delete either.
            f.project.beginTransaction ("Move");
            expect (f.project.moveClips ({ first, second, other }, 1, 1.0));
            expect (first.getParent() == b && second.getParent() == b && other.getParent() == c);
            expectWithinAbsoluteError (daw::Project::getClipStart (first), 1.0, 1.0e-9);
            expectWithinAbsoluteError (daw::Project::getClipStart (second), 3.0, 1.0e-9);
            expectWithinAbsoluteError (daw::Project::getClipStart (other), 1.0, 1.0e-9);
            // The non-moving clip it landed on is trimmed to what's left after beat 5.
            expect (bystander.getParent() == c);
            expectWithinAbsoluteError (daw::Project::getClipStart (bystander), 5.0, 1.0e-9);

            expect (f.project.undo());
            expect (first.getParent() == a && second.getParent() == a && other.getParent() == b);
            expectWithinAbsoluteError (daw::Project::getClipStart (second), 2.0, 1.0e-9);
            expectWithinAbsoluteError (daw::Project::getClipStart (bystander), 3.0, 1.0e-9);
            expectWithinAbsoluteError (daw::Project::getClipLength (bystander), 4.0, 1.0e-9);

            // Rejections change nothing.
            expect (! f.project.moveClips ({ first }, 0, -1.0));
            expect (! f.project.moveClips ({ first, other }, 2, 0.0));
            expect (! f.project.moveClips ({ first }, -1, 0.0));
            expect (first.getParent() == a && juce::exactlyEqual (daw::Project::getClipStart (first), 0.0));
        }

        beginTest ("moveClips rejects a kind mismatch");
        {
            TrackEditFixture f;
            f.project.newDocument (1, 1);
            const auto midiIndex = daw::Project::isMidiTrack (f.project.getTrack (0)) ? 0 : 1;
            const auto midi = f.project.getTrack (midiIndex);
            const auto clip = f.project.addMidiClip (midi, 0.0, 1.0);
            expect (clip.isValid());
            expect (! f.project.moveClips ({ clip }, midiIndex == 0 ? 1 : -1, 0.0));
            expect (clip.getParent() == midi);
        }
    }
};

static TrackEditTests trackEditTests;
