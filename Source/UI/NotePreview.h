// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../CallLater.h"

/** ピアノロールの試聴。ノートに触れた時は少しだけ鳴らし、鍵盤は押している間だけ鳴らす。
    鳴っている間に消えても、音を止めてから消える。 */
class NotePreview
{
public:
    std::function<void(int pitch, float velocity, bool on)> play;

    NotePreview() = default;
    ~NotePreview()
    {
        const int key = heldKey != sounding ? heldKey : -1;
        silence(sounding);
        silence(key);
    }

    void sound(int pitch, float velocity, double secs)
    {
        if (! play) return;
        if (sounding != pitch) silence(sounding);
        play(pitch, juce::jlimit(0.05f, 1.0f, velocity), true);
        sounding = pitch;
        callLater(juce::jlimit(50, 5000, (int) (secs * 1000.0)), [weak = juce::WeakReference<NotePreview>(this), pitch]
        {
            if (weak == nullptr || weak->sounding != pitch) return;
            weak->silence(pitch);
            weak->sounding = -1;
        });
    }

    int  pressedKey() const { return heldKey; }   // 押していなければ -1
    void pressKey(int pitch)
    {
        if (pitch == heldKey) return;
        silence(heldKey);
        if (play) play(pitch, 0.8f, true);
        heldKey = pitch;
    }
    void releaseKey() { silence(heldKey); heldKey = -1; }

private:
    void silence(int pitch) const { if (play && pitch >= 0) play(pitch, 0.0f, false); }

    int sounding { -1 }, heldKey { -1 };

    JUCE_DECLARE_WEAK_REFERENCEABLE(NotePreview)
    JUCE_DECLARE_NON_COPYABLE(NotePreview)
};
