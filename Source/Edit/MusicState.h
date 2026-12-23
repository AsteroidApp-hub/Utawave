// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../AppSettings.h"
#include "../Tracks/Marker.h"
#include <tuple>

// 曲のテンポ・拍子・マーカーの控え (変更を Undo で戻すため)
struct MusicState
{
    double initialBpm { 120.0 };
    int    meterNumerator { 4 }, meterDenominator { 4 };
    std::vector<BpmChange>   bpmChanges;
    std::vector<MeterChange> meterChanges;
    std::vector<Marker>      markers;

    static MusicState of(const AppSettings& s, std::vector<Marker> markers)
    {
        return { s.initialBpm, s.meterNumerator, s.meterDenominator, s.bpmChanges, s.meterChanges, std::move(markers) };
    }

    // マーカーは AppSettings には無い (ルーラーが持つ)
    void writeTo(AppSettings& s) const
    {
        s.initialBpm       = initialBpm;
        s.meterNumerator   = meterNumerator;
        s.meterDenominator = meterDenominator;
        s.bpmChanges       = bpmChanges;
        s.meterChanges     = meterChanges;
    }

    bool operator==(const MusicState& o) const
    {
        return std::tie(initialBpm, meterNumerator, meterDenominator) == std::tie(o.initialBpm, o.meterNumerator, o.meterDenominator)
            && std::equal(bpmChanges.begin(), bpmChanges.end(), o.bpmChanges.begin(), o.bpmChanges.end(),
                          [](auto& a, auto& b) { return a.timeSec == b.timeSec && a.bpm == b.bpm; })
            && std::equal(meterChanges.begin(), meterChanges.end(), o.meterChanges.begin(), o.meterChanges.end(),
                          [](auto& a, auto& b) { return a.barIndex == b.barIndex && a.numerator == b.numerator && a.denominator == b.denominator; })
            && std::equal(markers.begin(), markers.end(), o.markers.begin(), o.markers.end(),
                          [](auto& a, auto& b) { return a.time == b.time && a.name == b.name && a.colour == b.colour; });
    }
    bool operator!=(const MusicState& o) const { return !(*this == o); }
};
