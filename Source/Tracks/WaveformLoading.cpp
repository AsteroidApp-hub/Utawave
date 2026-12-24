// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "WaveformLoading.h"
#include "TrackManager.h"

void WaveformLoading::refresh()
{
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        // 描いた絵は必ず捨てる。録音の直後など、位置が決まる前の絵が残っていることがある
        c.invalidateWaveformCache();
        if (auto& wave = c.getThumbnail(); ! wave.isFullyLoaded())
        {
            wave.removeChangeListener(this);   // 二重に登録しない
            wave.addChangeListener(this);      // 波形が消える時は、向こうから外れる
        }
        return true;
    });
    if (onRedrawAll) onRedrawAll();
    report();
}

void WaveformLoading::report()
{
    int pending = 0, total = 0;
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        ++total;
        if (! c.getThumbnail().isFullyLoaded()) ++pending;
        return true;
    });
    if (onProgress) onProgress(pending, total);
    if (std::exchange(wasLoading, pending > 0) && pending == 0 && onAllLoaded) onAllLoaded();
}

void WaveformLoading::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        if (&c.getThumbnail() != source) return true;
        c.invalidateWaveformCache();
        // 全体を描き直すと、長いクリップでは知らせのたびに画面が固まる。変わったクリップの所だけにする
        if (onClipGrew) onClipGrew(c);
        if (c.getThumbnail().isFullyLoaded()) c.getThumbnail().removeChangeListener(this);
        report();
        return false;
    });
}
