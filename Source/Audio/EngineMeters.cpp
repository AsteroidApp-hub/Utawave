// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EngineMeters.h"

void EngineMeters::beginBlock(double sampleRate, int numSamples)
{
    if (numSamples != coefFor)
    {
        coef    = LevelMeter::coefFor(sampleRate, numSamples);
        coefFor = numSamples;
    }
    std::fill(std::begin(fed), std::end(fed), false);
}

void EngineMeters::measureInputs(const float* const* in, int numIn, int numSamples, bool listening)
{
    if (numIn <= 0 || ! listening)
    {
        for (auto& m : inputs) m.decay(coef);
        return;
    }
    for (int ch = 0; ch < kMaxInputs; ++ch)
    {
        if (ch >= numIn)            inputs[ch].showSilence();
        else if (in[ch] != nullptr) inputs[ch].measure(LevelMeter::peakOf(in[ch], numSamples), coef);
    }
}

void EngineMeters::measureTrack(int track, const juce::AudioBuffer<float>& buf, int numSamples, PanGains gains)
{
    if (! isTrack(track)) return;
    tracks[track].measure(buf, numSamples, coef, gains);
    fed[track] = true;
}

void EngineMeters::decayUnfedTracks()
{
    const int count = trackCount.load();
    for (int t = 0; t < count; ++t)
        if (! fed[t]) tracks[t].decay(coef);
}

void EngineMeters::measureMaster(const juce::AudioBuffer<float>& buf, int numSamples)
{
    master.measure(buf, numSamples, coef);
    if (const float db = master.l.peakDb.load(); db > holdL.load()) holdL.store(db);
    if (const float db = master.r.peakDb.load(); db > holdR.load()) holdR.store(db);
}

void EngineMeters::measureStopped(const float* const* out, int numOut, int numSamples)
{
    const float l = numOut >= 1 ? LevelMeter::peakOf(out[0], numSamples) : 0.0f;
    const float r = numOut >= 2 ? LevelMeter::peakOf(out[1], numSamples) : l;
    if (l > 1.0e-6f || r > 1.0e-6f)
    {
        master.l.measure(l, coef);
        master.r.measure(r, coef);
    }
    else
    {
        master.l.decay(coef);
        master.r.decay(coef);
    }
}
