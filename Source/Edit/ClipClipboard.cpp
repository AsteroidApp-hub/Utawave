// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipClipboard.h"
#include "ClipCommands.h"
#include "../MIDI/MidiClipCarve.h"
#include <algorithm>
#include <limits>

namespace
{
using TimeSpan = std::pair<double, double>;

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

// 音声クリップの貼り付け先: 選んでいるトラック → コピー元の行 → 最初のオーディオトラック
std::pair<Track*, Lane*> waveTarget(TrackManager& tracks, Track* from, int laneIdx, Track* preferred)
{
    auto usable = [&tracks](Track* t) { return tracks.indexOf(t) >= 0 && t->isAudioTrack(); };
    if (usable(preferred)) return { preferred, preferred->getLane(0) };
    if (usable(from))      return { from, from->getLane(laneIdx < from->getLaneCount() ? laneIdx : 0) };
    for (int i = 0; i < tracks.getTrackCount(); ++i)
        if (auto* t = tracks.getTrack(i); usable(t)) return { t, t->getLane(0) };
    return { nullptr, nullptr };
}
}

void ClipClipboard::clear()
{
    waves.clear();
    midi.clear();
    rangeStart = -1.0;
}

juce::Array<juce::File> ClipClipboard::files() const
{
    juce::Array<juce::File> list;
    for (const auto& w : waves)
    {
        list.add(w.clip.file);
        if (w.clip.stretch.source != juce::File()) list.add(w.clip.stretch.source);
    }
    return list;
}

// ── コピー ──
void ClipClipboard::copy(EditSession& s)
{
    s.selection.refresh();
    // 何も選んでいない時は、前にコピーした内容を消さない
    if (! s.range.exists() && ! s.selection.primary.valid() && s.selection.midi().empty()) return;
    clear();
    if (s.range.exists()) copyRange(s);
    else                  copyWholeClips(s);
}

void ClipClipboard::copyWholeClips(const EditSession& s)
{
    for (auto& r : s.selection.clips())
        waves.push_back({ ClipEditor::withoutCrossfades(*r.clip, *r.lane), r.track, juce::jmax(0, r.laneIdx) });
    for (auto& r : s.selection.midi())
        midi.push_back({ MidiClipCarve::makePiece(*r.clip, r.clip->getStartPosition(), r.clip->getEndPosition()), r.track });
}

// 範囲の色が付いている行から、範囲の部分だけを取る。どのトラックの上でもない範囲は何も取らない
void ClipClipboard::copyRange(const EditSession& s)
{
    rangeStart = s.range.start;
    for (auto& row : s.range.rows())
    {
        auto& track = *s.tracks.getTrack(row.track);
        copyRangeOfLane(s.range, track, row.lane);
        if (row.lane == 0 && track.isMidiTrack()) copyRangeOfMidi(s.range, track);
    }
}

void ClipClipboard::copyRangeOfLane(const RangeSelection& range, Track& track, int laneIdx)
{
    auto* lane = track.getLane(laneIdx);
    if (lane == nullptr) return;
    for (size_t i = 0; i < lane->clips.size(); ++i)
    {
        const auto whole = ClipEditor::withoutCrossfades(*lane->clips[i], *lane);
        for (auto [from, to] : uncovered(*lane, i))
        {
            const double a = juce::jmax(from, range.start), b = juce::jmin(to, range.end);
            if (to <= from + 0.001 || b - a < 0.005) continue;
            auto part = whole;
            if (a > whole.startPos) part.trimStart(a - whole.startPos);
            part.duration = b - a;
            // 途中で切った端には短いフェード
            if (a > whole.startPos + 0.001) part.fadeIn  = ClipEditor::kShortFadeSecs;
            if (b < whole.end() - 0.001)    part.fadeOut = ClipEditor::kShortFadeSecs;
            waves.push_back({ part, &track, laneIdx });
        }
    }
}

void ClipClipboard::copyRangeOfMidi(const RangeSelection& range, Track& track)
{
    for (int i = 0; i < track.getMidiClipCount(); ++i)
    {
        auto* c = track.getMidiClip(i);
        const double a = juce::jmax(c->getStartPosition(), range.start), b = juce::jmin(c->getEndPosition(), range.end);
        if (b - a > 1.0e-4) midi.push_back({ MidiClipCarve::makePiece(*c, a, b), &track });
    }
}

void ClipClipboard::cut(EditSession& s)
{
    copy(s);
    // 範囲選択なら、コピーした範囲の部分だけを消す (Delete キーと同じ)
    if (s.range.exists()) ClipCommands::deleteRange(s);
    else                  ClipCommands::deleteSelected(s);
}

// ── 貼り付け ──
// 貼る位置に合わせる所: 範囲のコピーなら範囲の始まり、それ以外はいちばん早いクリップの始まり
// (音声と MIDI で共通 = 一緒にコピーしたクリップの位置関係を保つ)
double ClipClipboard::origin() const
{
    if (rangeStart >= 0.0) return rangeStart;
    double first = std::numeric_limits<double>::max();
    for (auto& w : waves) first = juce::jmin(first, w.clip.startPos);
    for (auto& m : midi)  first = juce::jmin(first, m.clip.startPos);
    return first;
}

bool ClipClipboard::isFromManyRows(const TrackManager& tracks) const
{
    std::vector<std::pair<Track*, int>> rows;
    auto addRow = [&](Track* t, int lane)
    {
        const std::pair<Track*, int> row { t, lane };
        if (tracks.indexOf(t) >= 0 && std::find(rows.begin(), rows.end(), row) == rows.end()) rows.push_back(row);
    };
    for (auto& w : waves) addRow(w.from, w.laneIdx);
    for (auto& m : midi)  addRow(m.from, 0);
    return rows.size() > 1;
}

void ClipClipboard::paste(EditSession& s, double at, Track* preferred) const
{
    if (waves.empty() && midi.empty()) return;
    // 複数の行からコピーした時は、選んでいるトラック 1 本へまとめず、それぞれコピー元の行へ貼る
    // (まとめると別の行のクリップ同士が重なり、MIDI は音が二重に鳴る)
    if (isFromManyRows(s.tracks)) preferred = nullptr;

    s.edit.begin();
    const double shift = at - origin();   // コピーした時の位置から、貼る位置までの差
    pasteMidi(s, preferred, shift);

    std::vector<ClipEditor::Placement> list;
    for (auto& w : waves)
        if (auto [track, lane] = waveTarget(s.tracks, w.from, w.laneIdx, preferred); lane != nullptr)
        {
            list.push_back({ track, lane, w.clip });
            list.back().clip.startPos += shift;
        }
    s.edit.place(list);
    s.edit.redraw();
}

void ClipClipboard::pasteMidi(EditSession& s, Track* preferred, double shift) const
{
    auto usable = [&s](Track* t) { return s.tracks.indexOf(t) >= 0 && t->isMidiTrack(); };
    Track* firstMidi = nullptr;
    for (int i = s.tracks.getTrackCount(); --i >= 0;)
        if (s.tracks.getTrack(i)->isMidiTrack()) firstMidi = s.tracks.getTrack(i);

    std::vector<std::pair<Track*, std::vector<ClipEditor::NewMidiClip>>> perTrack;
    for (const auto& m : midi)
    {
        auto* target = usable(preferred) ? preferred : usable(m.from) ? m.from : firstMidi;
        if (target == nullptr) continue;
        auto clip = m.clip;
        clip.startPos = juce::jmax(0.0, clip.startPos + shift);
        auto it = std::find_if(perTrack.begin(), perTrack.end(), [target](auto& p) { return p.first == target; });
        if (it == perTrack.end()) it = perTrack.insert(perTrack.end(), { target, {} });
        it->second.push_back(std::move(clip));
    }
    for (auto& [track, clips] : perTrack) s.edit.placeMidi(*track, std::move(clips));
}
