// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipWave.h"

// 波形クリップ 1 つの描画。row = そのクリップのある行
namespace ClipPainter
{
    void draw(juce::Graphics&, const TimelineScene&, ClipWaveImages&, AudioClip&, const Track&, const Lane&, juce::Rectangle<int> row);
}
