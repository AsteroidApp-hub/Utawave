// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "RangeSelection.h"

bool RangeSelection::trackSpan(int& first, int& last) const
{
    const int count = tracks.getTrackCount();
    if (anchor.track < 0 || anchor.track >= count) return false;
    const int other = far.track < 0 ? anchor.track : juce::jmin(count - 1, far.track);
    first = juce::jmin(anchor.track, other);
    last  = juce::jmax(anchor.track, other);
    return true;
}

std::vector<RangeSelection::Row> RangeSelection::rows() const
{
    std::vector<Row> list;
    int lo = 0, hi = 0;
    if (! trackSpan(lo, hi)) return list;

    Row first { anchor.track, juce::jmax(0, anchor.lane) }, last = first;
    if (far.track >= 0) last = { anchor.track == lo ? hi : lo, juce::jmax(0, far.lane) };
    if (last < first) std::swap(first, last);

    for (int t = lo; t <= hi; ++t)
    {
        // 見えている行だけ (閉じたフォルダの中のトラックと、閉じたテイクリストのレーンは対象外)
        const int bottom = tracks.getTrack(t)->getVisibleLaneCount() - 1;
        if (bottom < 0) continue;
        const int from = t == lo ? juce::jmin(first.lane, bottom) : 0;
        const int to   = t == hi ? juce::jmin(last.lane,  bottom) : bottom;
        for (int l = from; l <= to; ++l) list.push_back({ t, l });
    }
    return list;
}

bool RangeSelection::coversTrack(int trackIdx) const
{
    int lo = 0, hi = 0;
    if (! exists()) return false;
    return ! trackSpan(lo, hi) || (trackIdx >= lo && trackIdx <= hi);
}

bool RangeSelection::moveRow(int delta)
{
    auto* track = tracks.getTrack(anchor.track);
    if (track == nullptr) return false;
    // 複数の行を選んでいる時は、まず最初の 1 行だけに戻す (テイクの聞き比べは 1 行ずつ)
    const bool multi = rows().size() > 1;
    const int  lane  = anchor.lane + (multi ? 0 : delta);
    if (! multi && (lane < 0 || lane >= track->getLaneCount())) return false;
    setRow({ anchor.track, lane });
    return true;
}

std::vector<std::pair<Track*, Lane*>> RangeSelection::lanes() const
{
    std::vector<std::pair<Track*, Lane*>> targets;
    int lo = 0, hi = 0;
    if (trackSpan(lo, hi))
        for (auto& r : rows()) targets.push_back({ tracks.getTrack(r.track), tracks.getTrack(r.track)->getLane(r.lane) });
    else
        for (int ti = 0; ti < tracks.getTrackCount(); ++ti)
            for (int li = 0; li < tracks.getTrack(ti)->getLaneCount(); ++li)
                targets.push_back({ tracks.getTrack(ti), tracks.getTrack(ti)->getLane(li) });
    return targets;
}

std::vector<Track*> RangeSelection::targetTracks() const
{
    std::vector<Track*> list;
    for (auto& [track, lane] : lanes())
        if (list.empty() || list.back() != track) list.push_back(track);
    return list;
}

std::vector<MidiClipRef> RangeSelection::midiInside() const
{
    std::vector<MidiClipRef> inside;
    for (auto* track : targetTracks())
        for (int i = 0; i < track->getMidiClipCount(); ++i)
            if (auto* c = track->getMidiClip(i); c->getEndPosition() > start + 1e-6 && c->getStartPosition() < end - 1e-6)
                inside.push_back({ c, track });
    return inside;
}
