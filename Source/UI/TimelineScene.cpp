// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TimelineScene.h"
#include "GridSnapMath.h"

double TimelineScene::snap(double secs, const std::vector<BpmChange>& changes) const
{
    return GridSnapMath::snapToGrid(secs, settings.snapMode, layout.bpm, changes, settings.meterNumerator, settings.meterChanges);
}

double TimelineScene::gridUnitSecs() const
{
    const double unit = snapModeUnitSecs(settings.snapMode, layout.bpm);
    return unit > 0.0 ? unit : 60.0 / juce::jmax(1.0, layout.bpm);
}
