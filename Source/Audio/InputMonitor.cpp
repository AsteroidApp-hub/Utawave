// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "InputMonitor.h"
#include "EngineParts.h"

void InputMonitor::prepare(double sampleRate, int blockSize)
{
    for (auto* b : { &reverbBuf, &chainBuf }) b->setSize(2, blockSize, false, true, true);
    preparedSize = blockSize;
    EngineParts::prepareReverb(reverb, sampleRate);
}

void InputMonitor::mix(const Source& from, bool enabled, const float* const* in, int numIn, float* const* out, int numOut, int numSamples)
{
    const bool  on   = enabled && numIn > 0 && numOut > 0;
    const float send = reverbSend.load();

    // 残響を持ち越すと、次にモニターを入れた瞬間に漏れる
    if ((! on || send <= 0.0001f) && reverbDirty)
    {
        reverb.reset();
        reverbDirty = false;
    }
    if (! on) return;

    const int chL = juce::jlimit(0, numIn - 1, from.inputCh);
    const int chR = from.stereo ? juce::jlimit(0, numIn - 1, from.inputCh + 1) : chL;
    const float* src[2] = { in[chL], in[chR] };

    // 入力そのものは録音に使うので、写しを INS に通す。長さは用意した大きさと比べる (chainBuf の今の長さは、
    // ループの折り返しで短いブロックが来た後は短いまま)
    if (from.chain != nullptr && from.chain->getActivePluginCountAtomic() > 0 && numSamples <= preparedSize)
    {
        chainBuf.setSize(2, numSamples, false, false, true);
        copyOrClear(chainBuf, src, numSamples, 1.0f);
        noMidi.clear();
        from.chain->processBlock(chainBuf, noMidi, nullptr);
        for (int ch = 0; ch < 2; ++ch) src[ch] = chainBuf.getReadPointer(ch);
    }

    const int  channels = juce::jmin(2, numOut);
    const auto g = balancePan(from.pan, from.gain);
    for (int ch = 0; ch < channels; ++ch)
        if (src[ch] != nullptr)
            juce::FloatVectorOperations::addWithMultiply(out[ch], src[ch], ch == 0 ? g.l : g.r, numSamples);

    if (send <= 0.0001f) return;
    reverbBuf.setSize(2, numSamples, false, false, true);
    copyOrClear(reverbBuf, src, numSamples, send * from.gain);
    reverb.processStereo(reverbBuf.getWritePointer(0), reverbBuf.getWritePointer(1), numSamples);
    reverbDirty = true;
    for (int ch = 0; ch < channels; ++ch)
        juce::FloatVectorOperations::add(out[ch], reverbBuf.getReadPointer(ch), numSamples);
}

void InputMonitor::copyOrClear(juce::AudioBuffer<float>& dest, const float* const (&src)[2], int numSamples, float gain)
{
    for (int ch = 0; ch < 2; ++ch)
    {
        if (src[ch] != nullptr) dest.copyFrom(ch, 0, src[ch], numSamples, gain);
        else                    dest.clear(ch, 0, numSamples);
    }
}
