// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// 1 ブロック分の足し込み先 (フォルダ / リバーブ送り)。最初に足す時にだけ空にするので、
// 何も来ないブロックは手間が掛からない。使い終わったら fed を戻す
struct MixBus
{
    juce::AudioBuffer<float> buf;
    bool fed { false };

    juce::AudioBuffer<float>& begin(int numSamples)
    {
        if (! fed)
        {
            buf.setSize(2, numSamples, false, false, true);
            buf.clear();
            fed = true;
        }
        return buf;
    }
};
