// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

/** 音を遅らせる循環バッファ。プラグインの先読みで遅れるトラックに、ほかのトラックを揃えるために使う */
struct DelayLine
{
    juce::AudioBuffer<float> buf;
    int writePos     { 0 };
    int delaySamples { 0 };

    void prepare(int delay, int length)
    {
        delaySamples = delay;
        writePos     = 0;
        buf.setSize(2, length, false, true, true);
    }

    void process(juce::AudioBuffer<float>& audio, int numSamples)
    {
        const int length = buf.getNumSamples();
        // 一度に扱えるのは「長さ − 遅れ」まで。普通は 1 回で済む。再生中に機器のバッファが大きくなった直後は、
        // 前の大きさで確保したものに長いブロックが来るので、分けないと確保した範囲の外へ書く
        const int most = length - delaySamples;
        if (delaySamples == 0 || most <= 0) return;

        const int channels = juce::jmin(2, audio.getNumChannels());
        for (int done = 0; done < numSamples; )
        {
            const int n    = juce::jmin(most, numSamples - done);
            const int from = (writePos - delaySamples + length) % length;
            const int in1  = juce::jmin(n, length - writePos), out1 = juce::jmin(n, length - from);
            for (int ch = 0; ch < channels; ++ch)
            {
                buf.copyFrom(ch, writePos, audio, ch, done, in1);
                if (n > in1) buf.copyFrom(ch, 0, audio, ch, done + in1, n - in1);
                audio.copyFrom(ch, done, buf, ch, from, out1);
                if (n > out1) audio.copyFrom(ch, done + out1, buf, ch, 0, n - out1);
            }
            writePos = (writePos + n) % length;
            done += n;
        }
    }
};
