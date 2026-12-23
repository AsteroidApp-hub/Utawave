// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "Track.h"
#include <tuple>

// トラックの名前・色・音量などの控え (変更を Undo で戻すため)
struct TrackState
{
    juce::String name;
    juce::Colour colour;
    bool  synthEnabled { false };
    int   synthWaveform { 0 }, octaveShift { 0 }, semitoneTranspose { 0 };
    float volume { 0.0f }, pan { 0.0f }, reverbSend { 0.0f };
    bool  muted { false }, soloed { false };

    static TrackState of(const Track& t)
    {
        return { t.getName(), t.getColour(), t.isSynthEnabled(), t.getSynthWaveform(), t.getOctaveShift(), t.getSemitoneTranspose(),
                 t.getVolume(), t.getPan(), t.getReverbSend(), t.isMuted(), t.isSoloed() };
    }

    bool operator==(const TrackState& o) const { return all() == o.all(); }
    bool operator!=(const TrackState& o) const { return !(*this == o); }

    // other と違う項目だけをトラックへ書く。全部を書くと、Undo に積まれない所 (ラウドネスの自動調整など) で
    // 変えた音量まで、名前の変更を戻しただけで巻き戻ってしまう
    void applyDifferencesFrom(const TrackState& other, Track& t) const
    {
        if (name              != other.name)              t.setName(name);
        if (colour            != other.colour)            t.setColour(colour);
        if (synthEnabled      != other.synthEnabled)      t.setSynthEnabled(synthEnabled);
        if (synthWaveform     != other.synthWaveform)     t.setSynthWaveform(synthWaveform);
        if (octaveShift       != other.octaveShift)       t.setOctaveShift(octaveShift);
        if (semitoneTranspose != other.semitoneTranspose) t.setSemitoneTranspose(semitoneTranspose);
        if (volume            != other.volume)            t.setVolume(volume);
        if (pan               != other.pan)               t.setPan(pan);
        if (reverbSend        != other.reverbSend)        t.setReverbSend(reverbSend);
        if (muted             != other.muted)             t.setMuted(muted);
        if (soloed            != other.soloed)            t.setSoloed(soloed);
    }

private:
    auto all() const -> decltype(std::tie(name, colour, synthEnabled, synthWaveform, octaveShift, semitoneTranspose, volume, pan, reverbSend, muted, soloed))
    {
        return std::tie(name, colour, synthEnabled, synthWaveform, octaveShift, semitoneTranspose, volume, pan, reverbSend, muted, soloed);
    }
};
