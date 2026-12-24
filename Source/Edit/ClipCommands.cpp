// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipCommands.h"
#include "../MIDI/MidiClipCarve.h"
#include <algorithm>
#include <limits>

namespace
{
using Step = ClipEditor::Step;

struct Extent   // まとめたクリップの始まりと終わり
{
    double start { std::numeric_limits<double>::max() }, end { 0.0 };
    template <typename Clip> void include(const Clip& c)
    {
        start = juce::jmin(start, c.getStartPosition());
        end   = juce::jmax(end, c.getEndPosition());
    }
    double length() const { return end - start; }
};

void deleteAll(EditSession& s, const std::vector<ClipRef>& clips, const std::vector<std::pair<Track*, std::vector<MidiClip*>>>& midi)
{
    if (clips.empty() && midi.empty()) return;
    s.edit.begin();
    for (auto& r : clips) s.edit.remove(*r.lane, r.clip);
    s.selection.clear();   // 消えたものを指したままにしない
    for (auto& [track, group] : midi) s.edit.replaceMidi(*track, group, {}, Step::Same);
    s.edit.redraw();
}
}

void ClipCommands::deleteClips(EditSession& s)
{
    s.selection.refresh();
    deleteAll(s, s.selection.clips(), {});
}

void ClipCommands::deleteMidiClips(EditSession& s) { deleteAll(s, {}, s.selection.midiByTrack()); }

void ClipCommands::deleteSelected(EditSession& s)
{
    s.selection.refresh();
    deleteAll(s, s.selection.clips(), s.selection.midiByTrack());
}

void ClipCommands::deleteRange(EditSession& s)
{
    if (! s.range.exists()) return;
    const auto lanes  = s.range.lanes();
    const auto tracks = s.range.targetTracks();
    if (lanes.empty()) return;

    s.selection.clear();   // 選んでいたクリップが消えるかもしれない
    s.edit.begin();
    for (auto& [track, lane] : lanes)
        s.edit.clearSpace(*track, *lane, s.range.start, s.range.end, 0.0, {}, ClipEditor::CutEdge::ShortFade);
    for (auto* track : tracks) s.edit.clearMidi(*track, s.range.start, s.range.end);
    s.edit.redraw();
}

void ClipCommands::deleteCrossfade(EditSession& s)
{
    const auto xf = std::exchange(s.selection.crossfade, {});
    s.edit.redraw();
    // 選んだ後に片方が消えた / 動いて重ならなくなった時は何もしない
    if (! ClipLookup::locate(s.tracks, xf.clipA).valid() || ! ClipLookup::locate(s.tracks, xf.clipB).valid()) return;
    const double joint = xf.clipB->getStartPosition();
    if (joint <= xf.clipA->getStartPosition() || xf.clipA->getEndPosition() <= joint) return;

    // 左を右の手前で終わらせ、両方のフェードを短いものに戻す (長いフェードだけが残らないように)
    s.edit.change({ xf.clipA, xf.clipB }, [&](AudioClip& c)
    {
        if (&c == xf.clipB) { c.setFadeInSecs(ClipEditor::kShortFadeSecs); return; }
        if (const double length = joint - c.getStartPosition(); length > 0.01) c.setDuration(length);
        c.setFadeOutSecs(ClipEditor::kShortFadeSecs);
    });
}

void ClipCommands::nudge(EditSession& s, double seconds)
{
    s.selection.refresh();
    std::vector<AudioClip*> clips;
    Extent all;
    for (auto& r : s.selection.clips()) { clips.push_back(r.clip); all.include(*r.clip); }
    // そろって動かす: いちばん左のクリップが曲頭に着いたら全員止まる (間隔を崩さない)
    seconds = juce::jmax(seconds, -all.start);
    if (clips.empty() || seconds == 0.0) return;
    s.edit.change(clips, [seconds](AudioClip& c) { c.setStartPosition(juce::jmax(0.0, c.getStartPosition() + seconds)); }, "Nudge");
}

// 同じ行で選んだクリップ全体の幅だけ後ろへ並べる (1 つずつ自分の後ろへ置くと、並んだクリップの
// 複製が、隣の元のクリップに重なって隠してしまう)
void ClipCommands::duplicate(EditSession& s)
{
    s.selection.refresh();
    const auto clips = s.selection.clips();
    const auto midi  = s.selection.midiByTrack();
    if (clips.empty() && midi.empty()) return;

    s.edit.begin();
    for (auto& [track, group] : midi)
    {
        Extent all;
        for (auto* c : group) all.include(*c);
        if (all.length() <= 1.0e-6) continue;
        std::vector<ClipEditor::NewMidiClip> copies;
        for (auto* c : group)
        {
            copies.push_back(MidiClipCarve::makePiece(*c, c->getStartPosition(), c->getEndPosition()));
            copies.back().startPos += all.length();
        }
        s.edit.placeMidi(*track, std::move(copies));
    }
    for (auto& r : clips)
    {
        Extent row;
        for (auto& o : clips) if (o.lane == r.lane) row.include(*o.clip);
        auto copy = ClipEditor::withoutCrossfades(*r.clip, *r.lane);
        copy.startPos += row.length();
        s.edit.add(*r.track, *r.lane, copy);
    }
    s.edit.redraw();
}
