// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 選択 (ClipSelection / RangeSelection) から決まるもの

#include "TimelineView.h"
#include "RulerRangeMath.h"
#include <set>

bool TimelineView::moveSelectionFocusLane(int delta)
{
    if (! range.moveRow(delta)) return false;
    repaint();
    return true;
}

std::vector<int> TimelineView::getInvolvedTrackIndices() const
{
    std::set<int> tracks;
    for (auto& r : selection.clips()) tracks.insert(r.trackIdx);
    for (auto& r : selection.midi())  tracks.insert(trackManager.indexOf(r.track));
    int lo = 0, hi = 0;
    if (range.exists() && range.trackSpan(lo, hi))
        for (int t = lo; t <= hi; ++t) tracks.insert(t);
    tracks.erase(-1);
    return { tracks.begin(), tracks.end() };
}

bool TimelineView::getRangeForRulerFromSelection(double& start, double& end) const
{
    return RulerRangeMath::rangeForRuler(range.exists(), range.start, range.end, selection.spans(), start, end);
}

bool TimelineView::laneRowAtY(int relY, int& trackIdx, int& laneIdx) const
{
    const int count = trackManager.getTrackCount();
    if (count <= 0) return false;
    trackIdx = laneIdx = 0;
    if (relY < 0) return true;   // 先頭より上
    trackIdx = trackManager.trackAtY(relY);
    if (trackIdx >= 0)
    {
        laneIdx = trackManager.getTrack(trackIdx)->getLaneAtY(relY - trackManager.getTrackY(trackIdx));
        return true;
    }
    // 末尾より下 = 見えている最後の行
    trackIdx = count - 1;
    while (trackIdx > 0 && trackManager.getTrack(trackIdx)->getVisibleLaneCount() <= 0) --trackIdx;
    laneIdx = juce::jmax(0, trackManager.getTrack(trackIdx)->getVisibleLaneCount() - 1);
    return true;
}
