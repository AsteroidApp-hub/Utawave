// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TimelineLayout.h"

TimelineLayout::Span TimelineLayout::trackSpan(int trackIdx) const
{
    const auto* t = tracks.getTrack(trackIdx);
    return { area().getY() + tracks.getTrackY(trackIdx) - scrollY, t != nullptr ? t->getTotalHeight() : 0 };
}

TimelineLayout::Span TimelineLayout::laneSpan(int trackIdx, int laneIdx) const
{
    const int top = trackSpan(trackIdx).top;
    if (const auto* t = tracks.getTrack(trackIdx)) return { top + t->getLaneTop(laneIdx), t->getLaneRowHeight(laneIdx) };
    return { top, 0 };
}

std::optional<TimelineLayout::Row> TimelineLayout::rowAt(int y) const
{
    const int inside = y - area().getY() + scrollY;
    const int t      = inside < 0 ? -1 : tracks.trackAtY(inside);
    if (t < 0) return {};
    return Row { t, tracks.getTrack(t)->getLaneAtY(inside - tracks.getTrackY(t)) };
}

std::optional<TimelineLayout::Row> TimelineLayout::nearestRow(int y) const
{
    const int count = tracks.getTrackCount();
    if (count <= 0) return {};
    if (y - area().getY() + scrollY < 0) return Row { 0, 0 };   // 先頭より上
    if (const auto row = rowAt(y)) return row;
    int last = count - 1;                                       // 末尾より下 = 見えている最後の行
    while (last > 0 && tracks.getTrack(last)->getVisibleLaneCount() <= 0) --last;
    return Row { last, juce::jmax(0, tracks.getTrack(last)->getVisibleLaneCount() - 1) };
}

ClipRef TimelineLayout::clipAt(int x, int y) const
{
    const auto row = area().contains(x, y) ? rowAt(y) : std::nullopt;
    if (! row) return {};
    const auto span  = laneSpan(row->track, row->lane);
    auto*      track = tracks.getTrack(row->track);
    auto*      lane  = track->getLane(row->lane);
    if (lane == nullptr || y < span.top + 1 || y >= span.bottom() - 1) return {};
    for (auto it = lane->clips.rbegin(); it != lane->clips.rend(); ++it)   // 後ろにあるものほど手前
        if (const int l = left(**it); x >= l && x < l + width(**it))
            return { track, lane, it->get(), row->track, row->lane };
    return {};
}

TimelineLayout::MidiHit TimelineLayout::midiAt(int x, int y) const
{
    auto* track = midiTrackAt(y);
    if (track == nullptr) return {};
    const double at = timeAt(x);
    for (int i = 0; i < track->getMidiClipCount(); ++i)
    {
        auto* c = track->getMidiClip(i);
        if (at < c->getStartPosition() || at > c->getEndPosition()) continue;

        const auto row = laneSpan(tracks.indexOf(track), 0);
        const int  l = left(*c), w = width(*c);
        MidiHit hit { c, track };
        if (w >= 16 && x <= l + 6)          hit.part = MidiHit::Part::leftEdge;
        else if (w >= 16 && x >= l + w - 6) hit.part = MidiHit::Part::rightEdge;
        else if (y >= row.top + 1 && y <= row.top + juce::jmin(14, row.height / 4)) hit.part = MidiHit::Part::title;
        return hit;
    }
    return {};
}

Track* TimelineLayout::midiTrackAt(int y) const
{
    const auto row   = rowAt(y);
    auto*      track = row && row->lane == 0 ? tracks.getTrack(row->track) : nullptr;
    return track != nullptr && track->isMidiTrack() ? track : nullptr;
}
