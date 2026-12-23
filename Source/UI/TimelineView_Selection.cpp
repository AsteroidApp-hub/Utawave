// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 何を選んでいるか: クリップの選択 (音声 / MIDI) と、範囲選択が対象にする行

#include "TimelineView.h"
#include "RulerRangeMath.h"
#include <algorithm>
#include <set>

// ── 選んでいるクリップ ──
std::vector<ClipRef> TimelineView::selectedClips() const
{
    std::vector<ClipRef> all;
    if (selectedClip.valid()) all.push_back(selectedClip);
    all.insert(all.end(), extraSelections.begin(), extraSelections.end());
    return all;
}

bool TimelineView::isClipInSelection(const AudioClip* clip) const
{
    return selectedClip.clip == clip
        || std::any_of(extraSelections.begin(), extraSelections.end(), [clip](const ClipRef& r) { return r.clip == clip; });
}

void TimelineView::addToSelection(const ClipRef& ref)
{
    if (ref.valid() && ! isClipInSelection(ref.clip)) extraSelections.push_back(ref);
}

void TimelineView::selectAllClips()
{
    clearAllSelections();
    // 見えているクリップだけを選ぶ (閉じたフォルダの中と、折りたたんで隠しているテイクは除く。
    // Cmd+A → Delete で、見えないテイクまで消さないため)
    std::vector<ClipRef> all;
    std::vector<std::pair<MidiClip*, Track*>> midi;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        if (track->getVisibleLaneCount() <= 0) continue;
        for (int li = 0; li < track->getVisibleLaneCount(); ++li)
            for (auto& c : track->getLane(li)->clips)
            {
                ClipRef ref;
                ref.track = track; ref.lane = track->getLane(li); ref.clip = c.get();
                ref.trackIdx = ti; ref.laneIdx = li;
                all.push_back(ref);
            }
        for (int i = 0; i < track->getMidiClipCount(); ++i) midi.push_back({ track->getMidiClip(i), track });
    }
    if (! all.empty())
    {
        selectedClip = all.front();
        extraSelections.assign(all.begin() + 1, all.end());
    }
    setMidiSelection(std::move(midi));
    notifySelectionChanged();
    repaint();
}

void TimelineView::clearAllSelections()
{
    selectedClip.clear();
    extraSelections.clear();
    selectedCrossfade.clear();
    crossfadeNeighbor = nullptr;
    setMidiSelection({});
    hoveredClip   = nullptr;   // 次にマウスが動いた時に決め直す
    hoveredHandle = DragMode::None;
    notifySelectionChanged();
}

// クリップは元に戻す・録音などで作り直される。残っているものだけに絞り、今の場所を引き直す
void TimelineView::pruneStaleClipSelections()
{
    std::vector<ClipRef> live;
    for (auto& r : selectedClips())
        if (const auto now = locate(r.clip); now.valid()) live.push_back(now);
    selectedClip.clear();
    extraSelections.clear();
    if (live.empty()) return;
    selectedClip = live.front();
    extraSelections.assign(live.begin() + 1, live.end());
}

// ── 選んでいる MIDI クリップ ──
Track* TimelineView::ownerOfMidiClip(const MidiClip* clip) const
{
    if (clip != nullptr)
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
            for (int i = 0; i < trackManager.getTrack(ti)->getMidiClipCount(); ++i)
                if (trackManager.getTrack(ti)->getMidiClip(i) == clip) return trackManager.getTrack(ti);
    return nullptr;
}

void TimelineView::setMidiSelection(std::vector<std::pair<MidiClip*, Track*>> clips)
{
    selectedMidiClip  = clips.empty() ? nullptr : clips.front().first;
    selectedMidiTrack = clips.empty() ? nullptr : clips.front().second;
    if (! clips.empty()) clips.erase(clips.begin());
    extraMidiSelections = std::move(clips);
}

// 今もあるものだけ。トラックも今の持ち主にする
std::vector<std::pair<MidiClip*, Track*>> TimelineView::liveMidiSelection() const
{
    std::vector<std::pair<MidiClip*, Track*>> live;
    if (auto* owner = ownerOfMidiClip(selectedMidiClip)) live.push_back({ selectedMidiClip, owner });
    for (auto& [clip, track] : extraMidiSelections)
        if (auto* owner = ownerOfMidiClip(clip)) live.push_back({ clip, owner });
    return live;
}

std::vector<std::pair<Track*, std::vector<MidiClip*>>> TimelineView::selectedMidiByTrack() const
{
    std::vector<std::pair<Track*, std::vector<MidiClip*>>> groups;
    for (auto& [clip, track] : liveMidiSelection())
    {
        auto it = std::find_if(groups.begin(), groups.end(), [t = track](auto& g) { return g.first == t; });
        if (it == groups.end()) it = groups.insert(groups.end(), { track, {} });
        it->second.push_back(clip);
    }
    return groups;
}

void TimelineView::clearMidiSelectionIfStale() { setMidiSelection(liveMidiSelection()); }

// 範囲選択を変えるたびに、対象の行で範囲と重なる MIDI クリップを選び直す (範囲を縮めれば外れる)
void TimelineView::syncMidiSelectionToRange()
{
    if (! hasSelectionRange()) return;
    std::vector<std::pair<MidiClip*, Track*>> inRange;
    for (auto* track : selectionTargetTracks())
        for (int i = 0; i < track->getMidiClipCount(); ++i)
            if (auto* c = track->getMidiClip(i); c->getEndPosition() > loopStartTV + 1e-6 && c->getStartPosition() < loopEndTV - 1e-6)
                inRange.push_back({ c, track });
    setMidiSelection(std::move(inRange));
}

// ── 範囲選択が対象にする行 ──
void TimelineView::setSelectionFocus(int trackIdx, int laneIdx)
{
    selectionFocusTrackIdx    = trackIdx;
    selectionFocusLaneIdx     = laneIdx;
    selectionFocusTrackEndIdx = -1;   // 1 行だけの選択に戻す
    selectionFocusLaneEndIdx  = -1;
    repaint();
}

bool TimelineView::getSelectionTrackSpan(int& lo, int& hi) const
{
    const int count = trackManager.getTrackCount();
    if (selectionFocusTrackIdx < 0 || selectionFocusTrackIdx >= count) return false;
    const int other = selectionFocusTrackEndIdx < 0 ? selectionFocusTrackIdx : juce::jmin(count - 1, selectionFocusTrackEndIdx);
    lo = juce::jmin(selectionFocusTrackIdx, other);
    hi = juce::jmax(selectionFocusTrackIdx, other);
    return true;
}

std::vector<std::pair<int, int>> TimelineView::getSelectionLaneRows() const
{
    std::vector<std::pair<int, int>> rows;
    int lo = 0, hi = 0;
    if (! getSelectionTrackSpan(lo, hi)) return rows;

    std::pair<int, int> first { selectionFocusTrackIdx, juce::jmax(0, selectionFocusLaneIdx) }, last = first;
    if (selectionFocusTrackEndIdx >= 0)
        last = { selectionFocusTrackIdx == lo ? hi : lo, juce::jmax(0, selectionFocusLaneEndIdx) };
    if (last < first) std::swap(first, last);

    for (int t = lo; t <= hi; ++t)
    {
        // 見えている行だけ (閉じたフォルダの中のトラックと、閉じたテイクリストのレーンは対象外)
        const int bottom = trackManager.getTrack(t)->getVisibleLaneCount() - 1;
        if (bottom < 0) continue;
        const int from = t == lo ? juce::jmin(first.second, bottom) : 0;
        const int to   = t == hi ? juce::jmin(last.second,  bottom) : bottom;
        for (int l = from; l <= to; ++l) rows.push_back({ t, l });
    }
    return rows;
}

std::vector<std::pair<Track*, Lane*>> TimelineView::getSelectionTargetLanes() const
{
    std::vector<std::pair<Track*, Lane*>> targets;
    int lo = 0, hi = 0;
    if (getSelectionTrackSpan(lo, hi))
        for (auto [ti, li] : getSelectionLaneRows())
            targets.push_back({ trackManager.getTrack(ti), trackManager.getTrack(ti)->getLane(li) });
    else   // どのトラックの上でもない所からの選択 = 全部
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
            for (int li = 0; li < trackManager.getTrack(ti)->getLaneCount(); ++li)
                targets.push_back({ trackManager.getTrack(ti), trackManager.getTrack(ti)->getLane(li) });
    return targets;
}

std::vector<Track*> TimelineView::selectionTargetTracks() const
{
    std::vector<Track*> tracks;
    for (auto& [track, lane] : getSelectionTargetLanes())
        if (tracks.empty() || tracks.back() != track) tracks.push_back(track);
    return tracks;
}

bool TimelineView::isSelectionMultiRow() const { return getSelectionLaneRows().size() > 1; }

bool TimelineView::selectionRangeCoversTrack(int trackIdx) const
{
    int lo = 0, hi = 0;
    if (! hasSelectionRange()) return false;
    return ! getSelectionTrackSpan(lo, hi) || (trackIdx >= lo && trackIdx <= hi);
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

bool TimelineView::moveSelectionFocusLane(int delta)
{
    auto* track = trackManager.getTrack(selectionFocusTrackIdx);
    if (track == nullptr) return false;
    // 複数の行を選んでいる時は、まず最初の 1 行だけに戻す (テイクの聞き比べは 1 行ずつ)
    const bool multi = isSelectionMultiRow();
    const int  lane  = selectionFocusLaneIdx + (multi ? 0 : delta);
    if (! multi && (lane < 0 || lane >= track->getLaneCount())) return false;
    setSelectionFocus(selectionFocusTrackIdx, lane);
    return true;
}

// ── 選択から決まるもの ──
std::vector<int> TimelineView::getInvolvedTrackIndices() const
{
    std::set<int> tracks;
    for (auto& r : selectedClips()) tracks.insert(r.trackIdx);
    for (auto& [clip, track] : liveMidiSelection()) tracks.insert(trackManager.indexOf(track));
    int lo = 0, hi = 0;
    if (hasSelectionRange() && getSelectionTrackSpan(lo, hi))
        for (int t = lo; t <= hi; ++t) tracks.insert(t);
    tracks.erase(-1);
    return { tracks.begin(), tracks.end() };
}

bool TimelineView::getRangeForRulerFromSelection(double& start, double& end) const
{
    std::vector<std::pair<double, double>> spans;
    for (auto& r : selectedClips())                 spans.push_back({ r.clip->getStartPosition(), r.clip->getEndPosition() });
    for (auto& [clip, track] : liveMidiSelection()) spans.push_back({ clip->getStartPosition(), clip->getEndPosition() });
    return RulerRangeMath::rangeForRuler(hasSelectionRange(), loopStartTV, loopEndTV, spans, start, end);
}

// テイクだけを聞く。範囲選択がテイクの行にあればその行、無ければ選んでいるクリップのテイク
bool TimelineView::toggleFocusLaneSolo()
{
    pruneStaleClipSelections();
    Track* track = nullptr;
    Lane*  lane  = nullptr;
    if (auto* focused = trackManager.getTrack(selectionFocusTrackIdx); focused != nullptr && selectionFocusLaneIdx > 0)
    {
        track = focused;
        lane  = track->getLane(selectionFocusLaneIdx);   // 元に戻すで行が減っていれば nullptr
    }
    else if (selectedClip.valid() && selectedClip.laneIdx > 0)
    {
        track = selectedClip.track;
        lane  = selectedClip.lane;
    }
    if (lane == nullptr) return false;

    const bool on = ! lane->soloed;
    for (int li = 1; li < track->getLaneCount(); ++li) track->getLane(li)->soloed = false;   // 1 トラックに 1 つだけ
    lane->soloed = on;
    if (editChangeCb) editChangeCb();
    repaint();
    return true;
}
