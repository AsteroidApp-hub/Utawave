// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MIDI クリップの上のマウス操作 (選択 / 分割 / 端のドラッグ / 移動 / 描く / 右クリックメニュー)。
// 受け持った時は true を返す (TimelineView_Mouse.cpp が振り分ける)

#include "TimelineView.h"
#include "ActionMenu.h"
#include "../MIDI/MidiClipCarve.h"
#include "../Localisation.h"
#include "../Tracks/MidiClip.h"

bool TimelineView::pressOnMidi(const juce::MouseEvent& e)
{
    const auto hit = getMidiClipAt(e.x, e.y);
    const bool alt = e.mods.isAltDown(), adding = e.mods.isCommandDown() || e.mods.isShiftDown();

    if (e.mods.isLeftButtonDown())
    {
        if (hit.clip == nullptr) return alt && ! adding && beginMidiPencil(e);
        if (alt)         splitMidiClip(hit.track, hit.clip, juce::jmax(0.0, xToPosition(e.x)));
        else if (adding) toggleMidiSelection(hit.clip, hit.track);
        else             pressMidiClip(e, hit);
        return true;
    }
    if (e.mods.isRightButtonDown() && hit.clip != nullptr)
    {
        if (isShowing() || isOnDesktop()) grabKeyboardFocus();   // 画面に載せないテストでは呼ばない
        // 複数選んだうちの 1 つなら選択を保ち (まとめて削除などができる)、そうでなければそれだけを選ぶ
        if (! isMidiClipSelected(hit.clip)) selectOnlyMidiClip(hit.clip, hit.track);
        showMidiClipContextMenu(hit.clip, hit.track);
        return true;
    }
    return false;
}

void TimelineView::selectOnlyMidiClip(MidiClip* clip, Track* track)
{
    clearAllSelections();
    selectedMidiClip  = clip;
    selectedMidiTrack = track;
    repaint();
}

// Shift / Cmd + クリック: 選択に足す / 外す (トラックをまたいでもよい)
void TimelineView::toggleMidiSelection(MidiClip* clip, Track* track)
{
    auto& extra = extraMidiSelections;
    const auto found = std::find_if(extra.begin(), extra.end(), [&](const auto& p) { return p.first == clip; });

    if (selectedMidiClip == nullptr)
        selectOnlyMidiClip(clip, track);   // 波形の選択とは混ぜない
    else if (clip == selectedMidiClip)
    {
        // 主に選んでいるものを外す。ほかにもあれば、その 1 つ目が代わりになる
        selectedMidiClip  = extra.empty() ? nullptr : extra.front().first;
        selectedMidiTrack = extra.empty() ? nullptr : extra.front().second;
        if (! extra.empty()) extra.erase(extra.begin());
    }
    else if (found != extra.end()) extra.erase(found);
    else                           extra.emplace_back(clip, track);
    notifySelectionChanged();
    repaint();
}

// 端 = 長さを変える / タイトル = 動かす / それ以外 = 選ぶだけ
void TimelineView::pressMidiClip(const juce::MouseEvent& e, const MidiClipHit& hit)
{
    selectOnlyMidiClip(hit.clip, hit.track);
    if      (hit.leftEdge)  beginMidiDrag(MidiDrag::Kind::resizeLeft,  hit.clip, hit.track, e.x);
    else if (hit.rightEdge) beginMidiDrag(MidiDrag::Kind::resizeRight, hit.clip, hit.track, e.x);
    else if (hit.isHeader)  beginMidiDrag(MidiDrag::Kind::move,        hit.clip, hit.track, e.x);
}

void TimelineView::beginMidiDrag(MidiDrag::Kind kind, MidiClip* clip, Track* track, int x)
{
    midiDrag = { kind, clip, track, x, clip->getStartPosition(), clip->getDuration(), clip->getSequence() };
}

// Option + MIDI トラックの空いている所 = 描く (ドラッグした長さのクリップを作る)
bool TimelineView::beginMidiPencil(const juce::MouseEvent& e)
{
    int index = -1;
    auto* track = midiTrackAtY(e.y, index);
    if (track == nullptr) return false;
    if (auto* clip = track->addMidiClip(snapTime(juce::jmax(0.0, xToPosition(e.x))), gridUnitSecs()))
    {
        clip->setName(track->getName());
        selectOnlyMidiClip(clip, track);
        beginMidiDrag(MidiDrag::Kind::create, clip, track, e.x);
    }
    return true;
}

//==============================================================================
// 動かしている間は見た目だけを変える (再生の準備をやり直すのは、離した時に 1 回)
bool TimelineView::dragMidi(const juce::MouseEvent& e)
{
    const auto& d = midiDrag;
    if (d.clip == nullptr) return false;

    // Cmd / Ctrl を押している間は、長さを変える時の吸着を一時解除する (波形と同じ)
    const bool   resizing = d.kind == MidiDrag::Kind::resizeLeft || d.kind == MidiDrag::Kind::resizeRight;
    const bool   noSnap   = resizing && e.mods.isCommandDown();
    const double mouse    = juce::jmax(0.0, xToPosition(e.x));
    const double at       = noSnap ? mouse : snapTime(mouse);
    const double origEnd  = d.origStart + d.origDuration;
    // 最低 1 グリッド (吸着を解除している間は 10ms)。元からそれより短いクリップは、今の長さまで許す
    // (許さないと、触っただけで長くなり、曲頭の近くでは開始が 0 秒より前になる)
    const double shortest = juce::jmin(noSnap ? 0.01 : gridUnitSecs(), d.origDuration);
    const bool   jitter   = isClickJitter(e);   // クリックの手ぶれでは変えない

    switch (d.kind)
    {
        case MidiDrag::Kind::move:
        {
            const double moved = (e.x - d.startX) / juce::jmax(1.0e-9, pixelsPerBeat * bpm / 60.0);
            d.clip->setStartPosition(jitter ? d.origStart : snapTime(juce::jmax(0.0, d.origStart + moved)));
            break;
        }
        case MidiDrag::Kind::resizeLeft:
        {
            const double start = jitter ? d.origStart : juce::jlimit(0.0, origEnd - shortest, at);
            d.clip->setStartPosition(start);
            d.clip->setDuration(jitter ? d.origDuration : origEnd - start);
            // ノートの時刻はクリップの先頭からの秒なので、先頭が動いた分だけ逆にずらして、曲の中の位置を保つ
            // (前へはみ出したノートは鳴らさず、左端を戻すと元に戻る)
            auto& notes = d.clip->getSequence();
            notes = d.origNotes;
            if (! jitter)
            {
                notes.addTimeToMessages(d.origStart - start);
                notes.updateMatchedPairs();
            }
            break;
        }
        case MidiDrag::Kind::resizeRight:
            d.clip->setDuration(jitter ? d.origDuration : juce::jmax(shortest, at - d.origStart));
            break;
        case MidiDrag::Kind::create:
            d.clip->setDuration(juce::jmax(gridUnitSecs(), at - d.origStart));
            break;
    }
    repaint();
    return true;
}

bool TimelineView::finishMidiDrag()
{
    if (midiDrag.clip == nullptr) return false;
    const auto d = std::exchange(midiDrag, {});
    if (d.kind == MidiDrag::Kind::create) finishMidiPencil(d);
    else                                  commitMidiDrag(d);
    return true;
}

// 動かした / 長さを変えたクリップを Undo に積み、下になったほかのクリップの部分は置き換える
void TimelineView::commitMidiDrag(const MidiDrag& d)
{
    const double start = d.clip->getStartPosition(), duration = d.clip->getDuration();
    const auto differs = [](double a, double b) { return std::abs(a - b) > ClipState::kRounding; };   // 計算の端数だけなら変わっていない
    if (! differs(start, d.origStart) && ! differs(duration, d.origDuration))
    {
        if (editChangeCb) editChangeCb();
        return;
    }
    const auto changed = [this] { if (editChangeCb) editChangeCb(); repaint(); };
    undoManager->beginNewTransaction();
    undoManager->perform(new EditActions::MidiClipPropertyAction(d.clip, d.origStart, d.origDuration, start, duration, changed));
    if (d.kind == MidiDrag::Kind::resizeLeft)
        undoManager->perform(new EditActions::MidiSequenceAction(d.clip, d.origNotes, d.clip->getSequence(),
            [this, changed](MidiClip* c)
            {
                if (onMidiClipContentChanged) onMidiClipContentChanged(c);
                changed();
            }));
    replaceMidiUnderClip(d.clip);
}

// 描き終えたクリップを、Undo できる形で作り直す
void TimelineView::finishMidiPencil(const MidiDrag& d)
{
    EditActions::MidiClipReplaceAction::NewMidiClip made;
    made.startPos = d.clip->getStartPosition();
    made.duration = d.clip->getDuration();
    made.name     = d.clip->getName();
    made.colour   = d.clip->getColour();
    made.channel  = d.clip->getChannel();
    selectedMidiClip = nullptr;   // 消すクリップを指したままにしない
    d.track->extractMidiClip(d.clip);

    std::vector<MidiClip*> removes;
    std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> adds;
    MidiClipCarve::carveRange(*d.track, made.startPos, made.startPos + made.duration, removes, adds);
    adds.push_back(std::move(made));
    pushMidiReplaceAction(d.track, std::move(removes), std::move(adds));
}

//==============================================================================
void TimelineView::showMidiClipContextMenu(MidiClip* clip, Track* track)
{
    // 開くのは、押した時の処理が終わってから (macOS では、中で開くと直後のイベントで閉じてしまうことがある)
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<TimelineView>(this), clip, track]
    {
        if (safe != nullptr) safe->openMidiClipMenu(clip, track);
    });
}

void TimelineView::openMidiClipMenu(MidiClip* clip, Track* track)
{
    if (! midiClipStillExists(clip, track)) return;
    // メニューを開いている間に消えることがあるので、選ばれた時にもう一度確かめる
    const auto whileAlive = [this, clip, track](auto action)
    {
        return [this, clip, track, action] { if (midiClipStillExists(clip, track)) action(); };
    };
    const auto selection = liveMidiSelection();
    const auto counted   = [](const juce::String& text, int n) { return n >= 2 ? text + " (" + juce::String(n) + ")" : text; };
    const int  here = (int) std::count_if(selection.begin(), selection.end(), [&](const auto& s) { return s.second == track; });

    ActionMenu m;
    m.add(tr(u8"ピアノロールを開く"), whileAlive([this, clip, track] { if (onMidiClipDoubleClicked) onMidiClipDoubleClicked(clip, track); }));
    m.add(tr(u8"クォンタイズ (GRID)"), whileAlive([this, clip, track] { quantizeMidiClip(track, clip); }),
          snapModeUnitSecs(appSettings.snapMode, bpm) > 0.0);
    if (here >= 2)
        m.add(counted(tr(u8"選択したMIDIクリップを結合"), here), whileAlive([this, track] { mergeSelectedMidiClips(track); }));
    m.separator();
    m.add(counted(tr(u8"削除"), (int) selection.size()), whileAlive([this] { deleteSelectedMidiClip(); }));
    m.show(*this, juce::PopupMenu::Options());
}
