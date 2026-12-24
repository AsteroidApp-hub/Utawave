// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipWave.h"
#include "TimelineGesture.h"

/** タイムラインの行の描画: グリッド → トラック → 選択範囲 → 操作中の見た目 → 再生バー。
    行の中身は LanePainter、波形クリップ 1 つは ClipPainter、波形の画像は ClipWave が受け持つ。 */
class TimelinePainter
{
public:
    explicit TimelinePainter(TimelineScene& s) : waves(s), scene(s) {}

    void paint(juce::Graphics&, juce::Rectangle<int> screen, const TimelineGesture*);

    ClipWaveImages waves;

private:
    void grid(juce::Graphics&, juce::Rectangle<int> area);
    void collectGridLines(juce::Rectangle<int> area, int from, int to);
    void folder(juce::Graphics&, const Track&, juce::Rectangle<int> row) const;
    void track(juce::Graphics&, Track&, juce::Rectangle<int> rows);
    void lane(juce::Graphics&, Track&, int laneIdx, juce::Rectangle<int> row);
    void recordingMidi(juce::Graphics&, const Track&, juce::Rectangle<int> row) const;
    void recordingAudio(juce::Graphics&, Track&, juce::Rectangle<int> row) const;
    void selectedRange(juce::Graphics&, juce::Rectangle<int> area) const;

    TimelineScene&     scene;
    std::vector<float> barLines, gridLines;   // 描くたびに確保しないように使い回す
};
