#include "Engine.h"

#include <cmath>

namespace daw
{

Engine::Engine()
{
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        tracks[i] = std::make_unique<AudioTrack>();
        tracks[i]->setName ("Audio " + juce::String ((int) i + 1));
    }
}

int Engine::addTrack()
{
    for (int index = 0; index < maxTracks; ++index)
        if (claimTrack (index))
            return index;

    return -1;
}

bool Engine::claimTrack (int index)
{
    if (index < 0 || index >= maxTracks || occupied[(size_t) index].load())
        return false;

    occupied[(size_t) index].store (true);
    numTracks.store (juce::jmax (numTracks.load(), index + 1));
    return true;
}

void Engine::releaseTrack (int index)
{
    if (index < 0 || index >= maxTracks)
        return;

    occupied[(size_t) index].store (false);
    auto& t = *tracks[(size_t) index];
    t.setClips (std::make_unique<ClipList>());
    t.setGainDb (0.0f);
    t.setPan (0.0f);
    t.setMute (false);
    t.setSolo (false);
    t.setInstrumentEnabled (false);
    t.setEffects (std::make_unique<EffectChain>());
    t.setAutomation (std::make_unique<AutomationList>());
    t.setPluginInstrument (nullptr);
    t.getDrumRack().setKit (std::make_unique<DrumRack::Kit>());
    t.setName ("Audio");
    slotGeneration[(size_t) index].fetch_add (1);

    if (isolatedTrack.load() == index)
        isolatedTrack.store (-1);

    auto end = numTracks.load();
    while (end > 0 && ! occupied[(size_t) (end - 1)].load())
        --end;
    numTracks.store (end);
}

void Engine::resetTracks()
{
    for (int i = 0; i < maxTracks; ++i)
        releaseTrack (i);

    isolatedTrack.store (-1);
    masterEffects.publish (std::make_unique<EffectChain>());
}

void Engine::collectGarbage()
{
    for (auto& t : tracks)
        t->collectGarbage();

    masterEffects.collectGarbage();
}

void Engine::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    preparedSampleRate.store (newSampleRate);
    preparedBlockSize.store (maxBlockSize);
    bus.setSize (2, maxBlockSize, false, false, true);
    transport.prepare (sampleRate);
    metronome.prepare (sampleRate);

    for (auto& t : tracks)
        t->prepare (sampleRate, maxBlockSize);

    if (auto* chain = masterEffects.acquire()) // audio is stopped while preparing
        for (auto& e : chain->effects)
            e->prepare (sampleRate, maxBlockSize);

    masterGain.reset (sampleRate, 0.02);
    masterGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (masterGainDb.load()));
}

void Engine::render (juce::AudioBuffer<float>& out, int numSamples) noexcept
{
    out.clear (0, numSamples);

    // Automation is applied once per block, so render in blocks of at most ~5 ms.
    const auto chunk = juce::jmin (bus.getNumSamples(), automationBlockSize);
    if (chunk == 0) // not prepared yet
        return;

    // The transport may hand out shorter blocks (loop end), so keep asking until done.
    for (int start = 0; start < numSamples;)
    {
        const auto block = transport.advance (juce::jmin (chunk, numSamples - start));
        renderBlock (out, start, block);
        start += juce::jmax (1, block.numSamples);
    }
}

void Engine::renderBlock (juce::AudioBuffer<float>& out, int startSample, const Transport::Block& block) noexcept
{
    const auto numSamples = block.numSamples;
    bus.clear (0, numSamples);

    const auto activeTracks = numTracks.load (std::memory_order_acquire);
    const auto isolated = isolatedTrack.load (std::memory_order_relaxed);

    bool anySolo = false;
    for (int i = 0; i < activeTracks; ++i)
        anySolo = anySolo || (occupied[(size_t) i].load() && tracks[(size_t) i]->isSoloed());

    for (int i = 0; i < activeTracks; ++i)
    {
        // A slot may be released and reclaimed between callbacks with the same instrument
        // type. Reset its old voices on the audio thread even in that case.
        const auto generation = slotGeneration[(size_t) i].load();
        if (renderedGeneration[(size_t) i] != generation)
        {
            tracks[(size_t) i]->getSynth().reset();
            tracks[(size_t) i]->getDrumRack().reset();
            renderedGeneration[(size_t) i] = generation;
        }

        if (occupied[(size_t) i].load() && (isolated < 0 || isolated == i))
            tracks[(size_t) i]->process (bus, block, anySolo && isolated < 0);
    }

    if (auto* chain = masterEffects.acquire())
        for (auto& e : chain->effects)
            e->process (bus, numSamples, block);

    const auto db = masterGainDb.load (std::memory_order_relaxed);
    masterGain.setTargetValue (db <= AudioTrack::minGainDb ? 0.0f : juce::Decibels::decibelsToGain (db));

    if (masterGain.isSmoothing())
    {
        // Same gain curve on both channels.
        for (int i = 0; i < numSamples; ++i)
        {
            const auto g = masterGain.getNextValue();
            bus.setSample (0, i, bus.getSample (0, i) * g);
            bus.setSample (1, i, bus.getSample (1, i) * g);
        }
    }
    else
    {
        bus.applyGain (0, numSamples, masterGain.getTargetValue());
    }

    // The click goes after the master fader, like a cue send.
    metronome.process (bus, block);

    masterMeter.push (bus, numSamples);

    for (int ch = 0; ch < juce::jmin (2, out.getNumChannels()); ++ch)
        out.copyFrom (ch, startSample, bus, ch, 0, numSamples);
}

juce::AudioBuffer<float> renderOffline (Engine& engine, double seconds, int blockSize)
{
    const auto total = (int) std::llround (seconds * engine.getSampleRate());
    juce::AudioBuffer<float> result (2, total);
    juce::AudioBuffer<float> block (2, blockSize);

    for (int pos = 0; pos < total; pos += blockSize)
    {
        const auto n = juce::jmin (blockSize, total - pos);
        engine.render (block, n);

        for (int ch = 0; ch < 2; ++ch)
            result.copyFrom (ch, pos, block, ch, 0, n);
    }

    return result;
}

} // namespace daw
