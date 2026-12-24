// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipWave.h"

// トラックの 1 行の中身 (クリップと、重なりの X と、採用中の印) の描画。row = その行
namespace LanePainter
{
    void drawClips(juce::Graphics&, const TimelineScene&, ClipWaveImages&, const Track&, int laneIdx, juce::Rectangle<int> row);
    void drawCrossfadeGrips(juce::Graphics&, const TimelineScene&, const Lane&, juce::Rectangle<int> row);   // 重なりの両端の掴む所
    void drawMidiClips(juce::Graphics&, const TimelineScene&, const Track&, juce::Rectangle<int> row);
}
