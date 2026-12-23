// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// コピー / カット / 貼り付け / 複製。音声と MIDI のクリップを一緒に扱う

#include "TimelineView.h"
#include "../MIDI/MidiClipCarve.h"
#include <algorithm>
#include <limits>

namespace
{
using NewMidiClip = EditActions::MidiClipReplaceAction::NewMidiClip;
using TimeSpan        = std::pair<double, double>;

// レーンの index 番目のクリップの、前面 (並びの後ろ) のクリップに覆われていない部分
std::vector<TimeSpan> uncovered(const Lane& lane, size_t index)
{
    std::vector<TimeSpan> spans { { lane.clips[index]->getStartPosition(), lane.clips[index]->getEndPosition() } };
    for (size_t j = index + 1; j < lane.clips.size(); ++j)
    {
        const double from = lane.clips[j]->getStartPosition(), to = lane.clips[j]->getEndPosition();
        std::vector<TimeSpan> next;
        for (auto& [a, b] : spans)
        {
            if (to <= a || from >= b) { next.push_back({ a, b }); continue; }
            if (from > a) next.push_back({ a, from });
            if (to < b)   next.push_back({ to, b });
        }
        spans.swap(next);
    }
    return spans;
}
}

// ── コピー ──
void TimelineView::copySelectedClips()
{
    pruneStaleClipSelections();
    // 何も選んでいない時は、前にコピーした内容を消さない
    if (! hasSelectionRange() && ! selectedClip.valid() && liveMidiSelection().empty()) return;
    clipboard.clear();
    midiClipboard.clear();
    clipboardRangeStart = -1.0;
    if (hasSelectionRange()) copyRange();
    else                     copyWholeClips();
}

void TimelineView::copyWholeClips()
{
    for (auto& r : selectedClips())
        clipboard.push_back({ withoutCrossfades(*r.clip, *r.lane), r.track, juce::jmax(0, r.laneIdx) });
    for (auto& [c, t] : liveMidiSelection())
        midiClipboard.push_back({ MidiClipCarve::makePiece(*c, c->getStartPosition(), c->getEndPosition()), t });
}

// 範囲の色が付いている行から、範囲の部分だけを取る。どのトラックの上でもない範囲は何も取らない
void TimelineView::copyRange()
{
    clipboardRangeStart = loopStartTV;
    for (auto [trackIdx, laneIdx] : getSelectionLaneRows())
        if (auto* track = trackManager.getTrack(trackIdx))
        {
            copyRangeOfLane(*track, laneIdx);
            if (laneIdx == 0 && track->isMidiTrack()) copyRangeOfMidi(*track);
        }
}

void TimelineView::copyRangeOfLane(Track& track, int laneIdx)
{
    auto* lane = track.getLane(laneIdx);
    if (lane == nullptr) return;
    for (size_t i = 0; i < lane->clips.size(); ++i)
    {
        const auto whole = withoutCrossfades(*lane->clips[i], *lane);
        for (auto [from, to] : uncovered(*lane, i))
        {
            const double a = juce::jmax(from, loopStartTV), b = juce::jmin(to, loopEndTV);
            if (to <= from + 0.001 || b - a < 0.005) continue;
            auto part = whole;
            if (a > whole.startPos) part.trimStart(a - whole.startPos);
            part.duration = b - a;
            // 途中で切った端には短いフェード
            if (a > whole.startPos + 0.001) part.fadeIn  = 0.010;
            if (b < whole.end() - 0.001)    part.fadeOut = 0.010;
            clipboard.push_back({ part, &track, laneIdx });
        }
    }
}

void TimelineView::copyRangeOfMidi(Track& track)
{
    for (int i = 0; i < track.getMidiClipCount(); ++i)
    {
        auto* c = track.getMidiClip(i);
        const double a = juce::jmax(c->getStartPosition(), loopStartTV), b = juce::jmin(c->getEndPosition(), loopEndTV);
        if (b - a > 1.0e-4) midiClipboard.push_back({ MidiClipCarve::makePiece(*c, a, b), &track });
    }
}

void TimelineView::cutSelectedClips()
{
    copySelectedClips();
    // 範囲選択なら、コピーした範囲の部分だけを消す (Delete キーと同じ)
    if (hasSelectionRange()) deleteSelectionRange();
    else                     deleteSelectedAudioAndMidi();
}

// ── 貼り付け ──
void TimelineView::pasteAtPlayhead(Track* preferredTrack)
{
    if (clipboard.empty() && midiClipboard.empty()) return;

    // 再生位置に合わせる所: 範囲のコピーなら範囲の始まり、それ以外はいちばん早いクリップの始まり
    // (音声と MIDI で共通 = 一緒にコピーしたクリップの位置関係を保つ)
    double origin = clipboardRangeStart;
    if (origin < 0.0)
    {
        origin = std::numeric_limits<double>::max();
        for (auto& e : clipboard)     origin = juce::jmin(origin, e.clip.startPos);
        for (auto& e : midiClipboard) origin = juce::jmin(origin, e.clip.startPos);
    }

    // 複数の行からコピーした時は、選んでいるトラック 1 本へまとめず、それぞれコピー元の行へ貼る
    // (まとめると別の行のクリップ同士が重なり、MIDI は音が二重に鳴る)
    std::vector<std::pair<Track*, int>> rows;
    auto addRow = [&](Track* t, int lane)
    {
        const std::pair<Track*, int> row { t, lane };
        if (trackManager.indexOf(t) >= 0 && std::find(rows.begin(), rows.end(), row) == rows.end()) rows.push_back(row);
    };
    for (auto& e : clipboard)     addRow(e.sourceTrack, e.sourceLaneIdx);
    for (auto& e : midiClipboard) addRow(e.sourceTrack, 0);
    if (rows.size() > 1) preferredTrack = nullptr;

    undoManager->beginNewTransaction();
    pasteMidiClipboard(preferredTrack, playheadSecs - origin);

    std::vector<Placement> list;
    for (auto& e : clipboard)
        if (auto [track, lane] = pasteTarget(e, preferredTrack); lane != nullptr)
        {
            list.push_back({ track, lane, e.clip });
            list.back().clip.startPos += playheadSecs - origin;
        }
    placeClips(list);
    repaint();
}

// 音声クリップの貼り付け先: 選んでいるトラック → コピー元の行 → 最初のオーディオトラック
std::pair<Track*, Lane*> TimelineView::pasteTarget(const ClipboardEntry& e, Track* preferred) const
{
    // コピー元は消えていることがあるので、中を見る前に今もあるかを確かめる
    auto usable = [this](Track* t) { return trackManager.indexOf(t) >= 0 && canHoldAudioClips(t); };
    if (usable(preferred)) return { preferred, preferred->getLane(0) };
    if (usable(e.sourceTrack))
        return { e.sourceTrack, e.sourceTrack->getLane(e.sourceLaneIdx < e.sourceTrack->getLaneCount() ? e.sourceLaneIdx : 0) };
    for (int i = 0; i < trackManager.getTrackCount(); ++i)
        if (auto* t = trackManager.getTrack(i); canHoldAudioClips(t)) return { t, t->getLane(0) };
    return { nullptr, nullptr };
}

// shift = コピーした時の位置から、貼る位置までの差 (秒)
void TimelineView::pasteMidiClipboard(Track* preferred, double shift)
{
    auto usable = [this](Track* t) { return trackManager.indexOf(t) >= 0 && t->isMidiTrack(); };
    Track* firstMidi = nullptr;
    for (int i = trackManager.getTrackCount(); --i >= 0;)
        if (trackManager.getTrack(i)->isMidiTrack()) firstMidi = trackManager.getTrack(i);

    std::vector<std::pair<Track*, std::vector<NewMidiClip>>> perTrack;
    for (const auto& e : midiClipboard)
    {
        auto* target = usable(preferred) ? preferred : usable(e.sourceTrack) ? e.sourceTrack : firstMidi;
        if (target == nullptr) continue;
        auto clip = e.clip;
        clip.startPos = juce::jmax(0.0, clip.startPos + shift);
        auto it = std::find_if(perTrack.begin(), perTrack.end(), [target](auto& p) { return p.first == target; });
        if (it == perTrack.end()) it = perTrack.insert(perTrack.end(), { target, {} });
        it->second.push_back(std::move(clip));
    }
    for (auto& [track, clips] : perTrack) placeMidiClips(*track, std::move(clips));
}

// MIDI クリップを置く。重なる既存の部分は置き換える (MIDI は重なるとノートが二重に鳴る)
void TimelineView::placeMidiClips(Track& track, std::vector<NewMidiClip> clips)
{
    std::vector<MidiClip*>   removes;
    std::vector<NewMidiClip> adds;
    std::vector<TimeSpan>        ranges;   // 実際に置く所だけ (間の空きにある既存のクリップは消さない)
    for (const auto& c : clips) ranges.push_back({ c.startPos, c.startPos + c.duration });
    MidiClipCarve::carveRanges(track, std::move(ranges), removes, adds);
    for (auto& c : clips) adds.push_back(std::move(c));
    pushMidiReplaceAction(&track, std::move(removes), std::move(adds), /*newTransaction*/ false);
}

// ── 複製 ──
// 同じ行で選んだクリップ全体の幅だけ後ろへ並べる (1 つずつ自分の後ろへ置くと、並んだクリップの
// 複製が、隣の元のクリップに重なって隠してしまう)
void TimelineView::duplicateSelectedClips()
{
    pruneStaleClipSelections();
    const auto clips = selectedClips();
    const auto midi  = selectedMidiByTrack();
    if (clips.empty() && midi.empty()) return;

    undoManager->beginNewTransaction();
    for (auto& [track, group] : midi)
    {
        double start = std::numeric_limits<double>::max(), end = 0.0;
        for (auto* c : group) { start = juce::jmin(start, c->getStartPosition()); end = juce::jmax(end, c->getEndPosition()); }
        if (end - start <= 1.0e-6) continue;
        std::vector<NewMidiClip> copies;
        for (auto* c : group)
        {
            copies.push_back(MidiClipCarve::makePiece(*c, c->getStartPosition(), c->getEndPosition()));
            copies.back().startPos += end - start;
        }
        placeMidiClips(*track, std::move(copies));
    }
    for (auto& r : clips)
    {
        double start = std::numeric_limits<double>::max(), end = 0.0;
        for (auto& o : clips)
            if (o.lane == r.lane) { start = juce::jmin(start, o.clip->getStartPosition()); end = juce::jmax(end, o.clip->getEndPosition()); }
        auto copy = withoutCrossfades(*r.clip, *r.lane);
        copy.startPos += end - start;
        undoManager->perform(new EditActions::ClipAddAction(r.lane, copy, r.track->getFormatManager(), r.track->getThumbnailCache(), editChangeCb));
    }
    repaint();
}
