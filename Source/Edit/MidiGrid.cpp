// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MidiGrid.h"

bool MidiGrid::setTiming(const AppSettings& p)
{
    const auto sameBpm   = [](const BpmChange& a, const BpmChange& b)     { return a.timeSec == b.timeSec && a.bpm == b.bpm; };
    const auto sameMeter = [](const MeterChange& a, const MeterChange& b) { return a.barIndex == b.barIndex && a.numerator == b.numerator; };
    if (p.initialBpm == timing.initialBpm && p.meterNumerator == timing.meterNumerator
        && std::equal(p.bpmChanges.begin(), p.bpmChanges.end(), timing.bpmChanges.begin(), timing.bpmChanges.end(), sameBpm)
        && std::equal(p.meterChanges.begin(), p.meterChanges.end(), timing.meterChanges.begin(), timing.meterChanges.end(), sameMeter))
        return false;
    timing.initialBpm     = p.initialBpm;
    timing.meterNumerator = p.meterNumerator;
    timing.bpmChanges     = p.bpmChanges;
    timing.meterChanges   = p.meterChanges;
    return true;
}

double MidiGrid::snap(double secs) const
{
    if (! on()) return secs;
    const double at = clip.getStartPosition();
    const double t  = GridSnapMath::snapToGrid(at + secs, mode, timing.initialBpm, timing.bpmChanges,
                                               timing.meterNumerator, timing.meterChanges) - at;
    // グリッドの途中から始まるクリップで、先頭より前の線へは寄せない。先頭の足し引きの端数も消す
    return secs >= 0.0 && t < 1.0e-9 ? 0.0 : t;
}

double MidiGrid::nextLine(double secs) const
{
    double found = secs + 0.01;
    forEachLine(secs + 1.0e-6, true, [&](double t, GridSnapMath::Line, bool onGrid, int) { if (onGrid) found = t; return ! onGrid; });
    return found;
}

double MidiGrid::nextBarLine(double secs) const
{
    double found = secs;
    forEachLine(secs - 1.0e-6, false, [&](double t, GridSnapMath::Line kind, bool, int)
    {
        if (kind != GridSnapMath::Line::Bar) return true;
        found = t;
        return false;
    });
    return found;
}

double MidiGrid::beatsBetween(double a, double b) const
{
    const double at = clip.getStartPosition();
    return timing.beatsAtTime(at + b) - timing.beatsAtTime(at + a);
}

double MidiGrid::advance(double secs, double beats) const
{
    const double at = clip.getStartPosition();
    if (beats >= 0.0) return TempoMap::advance(at + secs, beats, timing.initialBpm, timing.bpmChanges) - at;
    return TempoMap::advance(0.0, juce::jmax(0.0, timing.beatsAtTime(at + secs) + beats), timing.initialBpm, timing.bpmChanges) - at;
}

double MidiGrid::beatsOf(SnapMode length, double secs) const
{
    if (length != SnapMode::Bar) return GridSnapMath::gridBeats(length);
    int bar = 1, beat = 1, numerator = 4, denominator = 4;
    timing.barAndBeatAtTime(clip.getStartPosition() + secs, bar, beat);
    timing.getMeterAtBar(bar, numerator, denominator);
    return juce::jmax(1, numerator);
}
