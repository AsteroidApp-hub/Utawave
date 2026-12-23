// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// 鳴らす中身が急に入れ替わる所 (再生中の編集 / Undo、ループの継ぎ目) で「プチッ」と鳴らないように、
// 直前に出していた値から新しい音へ短くつなぐ。中身が続いている所では、ほとんど何も変えない。
// audio thread 専用
class Declicker
{
public:
    // 次の process() から、numSamples かけてつなぐ
    void start(int numSamples)
    {
        length = remain = numSamples;
        for (int ch = 0; ch < 2; ++ch) from[ch] = last[ch];
    }

    void process(juce::AudioBuffer<float>& buf, int numSamples)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            float* d = buf.getWritePointer(ch);
            for (int i = 0, left = remain; i < numSamples && left > 0; ++i, --left)
            {
                const float t = (float) left / (float) length;   // 1 → 0
                d[i] = from[ch] * t + d[i] * (1.0f - t);
            }
            last[ch] = d[numSamples - 1];
        }
        remain = juce::jmax(0, remain - numSamples);
    }

    // 止まっている間。次に start() した時は無音からのフェードインになる
    void reset() { last[0] = last[1] = 0.0f; remain = 0; }

private:
    int   length { 1 }, remain { 0 };
    float last[2] { 0.0f, 0.0f };
    float from[2] { 0.0f, 0.0f };
};
