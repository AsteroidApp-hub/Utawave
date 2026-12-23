// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 消す・少し動かす

#include "TimelineView.h"
#include "../MIDI/MidiClipCarve.h"
#include <algorithm>
#include <limits>

void TimelineView::deleteSelectedClips()
{
    pruneStaleClipSelections();
    const auto clips = selectedClips();
    if (clips.empty()) return;
    undoManager->beginNewTransaction();
    for (auto& r : clips) deleteClip(*r.lane, r.clip);
    clearAllSelections();
    repaint();
}

void TimelineView::deleteSelectedMidiClip()
{
    const auto groups = selectedMidiByTrack();
    if (groups.empty()) return;
    undoManager->beginNewTransaction();
    clearAllSelections();
    for (auto& [track, clips] : groups) pushMidiReplaceAction(track, clips, {}, /*newTransaction*/ false);
}

// 音声と MIDI の選択をまとめて消す (Cmd+A で両方を選んだ時など)。元に戻すのは 1 回
void TimelineView::deleteSelectedAudioAndMidi()
{
    pruneStaleClipSelections();
    const auto clips  = selectedClips();
    const auto groups = selectedMidiByTrack();
    if (clips.empty() && groups.empty()) return;
    undoManager->beginNewTransaction();
    for (auto& r : clips) deleteClip(*r.lane, r.clip);
    clearAllSelections();
    for (auto& [track, midi] : groups) pushMidiReplaceAction(track, midi, {}, /*newTransaction*/ false);
    repaint();
}

// 範囲選択の色が付いている行だけを、範囲の部分だけ消す。範囲選択そのものは残す
// (テイクの行を移りながら、同じ範囲を続けて消せる)
void TimelineView::deleteSelectionRange()
{
    if (! hasSelectionRange()) return;
    const auto lanes  = getSelectionTargetLanes();
    const auto tracks = selectionTargetTracks();
    if (lanes.empty()) return;

    clearAllSelections();   // 選んでいたクリップが消えるかもしれない
    undoManager->beginNewTransaction();
    for (auto& [track, lane] : lanes) clearSpace(*track, *lane, loopStartTV, loopEndTV, 0.0, {}, CutEdge::ShortFade);
    for (auto* track : tracks)
    {
        std::vector<MidiClip*> removes;
        std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> adds;
        MidiClipCarve::carveRange(*track, loopStartTV, loopEndTV, removes, adds);
        if (! removes.empty()) pushMidiReplaceAction(track, std::move(removes), std::move(adds), /*newTransaction*/ false);
    }
    repaint();
}

void TimelineView::deleteSelectedCrossfade()
{
    const auto xf = selectedCrossfade;
    selectedCrossfade.clear();
    repaint();
    // 選んだ後に片方が消えた / 動いて重ならなくなった時は何もしない
    if (! clipStillExists(xf.clipA) || ! clipStillExists(xf.clipB)) return;
    const double joint = xf.clipB->getStartPosition();
    if (joint <= xf.clipA->getStartPosition() || xf.clipA->getEndPosition() <= joint) return;

    // 左を右の手前で終わらせ、両方のフェードを短いものに戻す (長いフェードだけが残らないように)
    editClips({ xf.clipA, xf.clipB }, [&](AudioClip& c)
    {
        if (&c == xf.clipB) { c.setFadeInSecs(0.010); return; }
        if (const double length = joint - c.getStartPosition(); length > 0.01) c.setDuration(length);
        c.setFadeOutSecs(0.010);
    });
}

void TimelineView::nudgeSelectedClips(double seconds)
{
    pruneStaleClipSelections();
    std::vector<AudioClip*> clips;
    double first = std::numeric_limits<double>::max();
    for (auto& r : selectedClips())
    {
        clips.push_back(r.clip);
        first = juce::jmin(first, r.clip->getStartPosition());
    }
    // そろって動かす: いちばん左のクリップが曲頭に着いたら全員止まる (間隔を崩さない)
    seconds = juce::jmax(seconds, -first);
    if (clips.empty() || seconds == 0.0) return;
    editClips(clips, [seconds](AudioClip& c) { c.setStartPosition(juce::jmax(0.0, c.getStartPosition() + seconds)); }, "Nudge");
}
