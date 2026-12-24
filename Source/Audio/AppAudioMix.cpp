// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AppAudioMix.h"
#include "EngineMeters.h"
#include "EngineParts.h"

bool AppAudioMix::anySoloed(const Voices* list)
{
    return list != nullptr && std::any_of(list->begin(), list->end(),
                                          [](const auto& v) { return v != nullptr && v->solo.load(std::memory_order_relaxed); });
}

void AppAudioMix::prepare(int blockSize)
{
    left .assign((size_t) blockSize, 0.0f);
    right.assign((size_t) blockSize, 0.0f);
}

// 聞こえない間も読み進める (解除した時に、その時点の音から鳴るように)。長すぎるブロックは
// 作業領域の大きさごとに分ける (機器の設定が変わった直後に起きる)
void AppAudioMix::mix(const Voices* list, bool anySolo, float* const* out, int numOut, int numSamples, double sampleRate,
                      juce::AudioPlayHead* head, EngineMeters& meters)
{
    const int most = (int) left.size();
    if (list == nullptr || numOut <= 0 || out[0] == nullptr || most <= 0) return;

    float* scratch[2] = { left.data(), right.data() };
    for (const auto& v : *list)
    {
        if (v == nullptr || v->ring == nullptr) continue;
        const bool audible = ! v->mute.load(std::memory_order_relaxed) && (! anySolo || v->solo.load(std::memory_order_relaxed));
        PanGains g { 0.0f, 0.0f };
        if (audible) g = { v->gainL.load(std::memory_order_relaxed), v->gainR.load(std::memory_order_relaxed) };

        for (int done = 0; done < numSamples; )
        {
            const int n = juce::jmin(numSamples - done, most);
            v->reader.pull(*v->ring, scratch[0], scratch[1], n, sampleRate);
            juce::AudioBuffer<float> buf(scratch, 2, n);
            if (v->chain != nullptr)
            {
                noMidi.clear();
                EngineParts::runInserts(*v->chain, buf, noMidi, head);
            }
            for (int ch = 0; ch < juce::jmin(2, numOut); ++ch)
                if (audible && out[ch] != nullptr)
                    juce::FloatVectorOperations::addWithMultiply(out[ch] + done, scratch[ch], ch == 0 ? g.l : g.r, n);
            done += n;
            if (done == numSamples) meters.measureTrack(v->trackIdx.load(std::memory_order_relaxed), buf, n, g);
        }
    }
}
