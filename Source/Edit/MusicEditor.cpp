// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MusicEditor.h"
#include "EditActions.h"

void MusicEditor::apply(const MusicState& music)
{
    music.writeTo(settings);
    bpm = music.initialBpm;
    onChanged(music);
}

void MusicEditor::record(const MusicState& before, const MusicState& after, Step step)
{
    if (before == after) return;
    if (step == Step::New) undo.beginNewTransaction();
    undo.perform(new EditActions::SnapshotAction<MusicState>(before, after, [this](const MusicState& music) { apply(music); }));
}

void MusicEditor::edit(const std::function<void(MusicState&)>& change)
{
    const auto before = now();
    auto after = before;
    change(after);
    std::sort(after.bpmChanges.begin(), after.bpmChanges.end(), [](auto& a, auto& b) { return a.timeSec < b.timeSec; });
    std::sort(after.meterChanges.begin(), after.meterChanges.end(), [](auto& a, auto& b) { return a.barIndex < b.barIndex; });
    record(before, after);
}

bool MusicEditor::refuseWhileRecording()
{
    if (! isRecording()) return false;
    onRefused();
    return true;
}

void MusicEditor::setBpm(double newBpm)
{
    if (! refuseWhileRecording()) edit([=](MusicState& music) { music.initialBpm = newBpm; });
}

void MusicEditor::setBpmAt(double seconds, double newBpm)
{
    if (! (newBpm > 0.0)) return;
    if (seconds < 0.001) { setBpm(newBpm); return; }
    if (refuseWhileRecording()) return;
    edit([=](MusicState& music)
    {
        auto& list = music.bpmChanges;
        const auto same = std::find_if(list.begin(), list.end(), [=](const BpmChange& c) { return std::abs(c.timeSec - seconds) < 0.001; });
        if (same != list.end()) same->bpm = newBpm;
        else                    list.push_back({ seconds, newBpm });
    });
}

void MusicEditor::setMeterAt(int bar, int numerator, int denominator)
{
    if (refuseWhileRecording() || numerator < 1 || denominator < 1) return;
    edit([=](MusicState& music)
    {
        const int index = bar - 1;
        if (index <= 0) { music.meterNumerator = numerator; music.meterDenominator = denominator; return; }   // 曲の頭
        auto& list = music.meterChanges;
        const auto same = std::find_if(list.begin(), list.end(), [=](const MeterChange& c) { return c.barIndex == index; });
        if (same != list.end()) *same = { index, numerator, denominator };
        else                    list.push_back({ index, numerator, denominator });
    });
}

void MusicEditor::clearMarkers() { edit([](MusicState& music) { music.markers.clear(); }); }
