// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TrackSettingsSync.h"
#include "../Tracks/TrackManager.h"

void TrackSettingsSync::inputMonitor(AudioEngine& engine, const TrackManager& tracks, bool throughInserts)
{
    Track* main = nullptr;
    float  reverb = 0.0f;    // いちばん大きい Rev
    bool   armed  = false;
    for (auto* t : tracks.getTracks())
    {
        if (t->isRecArmed() && ! t->isMidiTrack()) armed = true;   // MIDI の録音は、声の入力を使わない
        // 声の入力が無いトラックは、I が点いたままでも鳴らさない (マイクの音が VST の音源へ流れ込むのを防ぐ)
        if (! t->isInputMonitor() || ! t->isAudioTrack()) continue;
        if (main == nullptr) main = t;
        reverb = juce::jmax(reverb, t->getReverbSend());
    }
    engine.setInputMonitoringActive(main != nullptr);
    engine.setAnyTrackRecArmed(armed);
    engine.setMonitorReverbSend(Track::reverbSendGain(reverb));   // 再生と同じ効き方にする
    if (main == nullptr) { engine.setMonitorChain(nullptr, 0, false, 0.0f, 0.0f); return; }
    engine.setMonitorChain(throughInserts ? &main->getPluginChain() : nullptr,
                           main->getInputChannel(), main->isStereo(), main->getPan(), main->getVolume());
}

bool TrackSettingsSync::click(AudioEngine& engine, const TrackManager& tracks)
{
    const auto* t = tracks.getClickTrack();
    if (t == nullptr) return false;
    engine.setMetronomeVolume(juce::Decibels::decibelsToGain(t->getVolume()) * 0.5f);
    engine.setMetronomePan(t->getPan());
    engine.setMetronomeEnabled(! t->isMuted());
    engine.setMetronomeSound(t->getClickSound());
    engine.setMetronomeAccent(t->isClickAccent());
    engine.setMetronomeRateMul(t->getClickRate() == 1 ? 0.5f : t->getClickRate() == 2 ? 2.0f : 1.0f);
    return true;
}
