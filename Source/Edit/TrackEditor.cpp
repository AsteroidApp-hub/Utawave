// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TrackEditor.h"
#include "EditActions.h"
#include "InsertEditor.h"
#include "TrackActions.h"
#include "../Audio/AudioEngine.h"
#include "../Tracks/TrackState.h"

using namespace EditActions;

TrackEditor::Tracks TrackEditor::at(const std::vector<int>& indices) const
{
    Tracks list;
    for (const int i : std::set<int>(indices.begin(), indices.end()))
        if (auto* t = tracks.getTrack(i)) list.push_back(t);
    return list;
}

static bool contains(const TrackEditor::Tracks& list, const Track* t) { return std::find(list.begin(), list.end(), t) != list.end(); }

// ── 追加 ────────────────────────────────────────────────────────────

void TrackEditor::recordAdded(Track* t)
{
    if (t != nullptr) undo.perform(new TrackAddAction(tracks, t, [this](Track* leaving) { leave(leaving); }, onAddedOrRemoved));
}

void TrackEditor::finishAdding(Track* t)
{
    if (t == nullptr) return;
    undo.beginNewTransaction();
    recordAdded(t);
    onAdded();   // 欄は追加した時の値で作られているので、ここで出し直す
}

void TrackEditor::addAudio(bool stereo, bool atBottom)
{
    finishAdding(tracks.addTrack({}, stereo, atBottom ? -1 : insertAfter()));
}

void TrackEditor::addMidi()
{
    const auto all   = tracks.getTracks();
    const auto count = std::count_if(all.begin(), all.end(), [](const Track* t) { return t->isMidiTrack(); });
    auto* t = tracks.addTrack("MIDI " + juce::String(count + 1), /*stereo*/ true, insertAfter(), /*midi*/ true);
    if (t != nullptr) t->setVolume(Track::newMidiTrackVolume);
    finishAdding(t);
}

void TrackEditor::addFolder()
{
    int after = insertAfter();
    if (auto* selected = tracks.getTrack(after))   // フォルダの中を選んでいれば、そのフォルダの後ろへ
        if (auto* folder = selected->isFolderTrack() ? selected : selected->getFolderParent())
            after = tracks.folderRunEnd(tracks.indexOf(folder)) - 1;
    finishAdding(tracks.addFolderTrack(after));
}

void TrackEditor::addAppCapture() { finishAdding(tracks.addAppCaptureTrack(insertAfter())); }

void TrackEditor::addClick()
{
    auto* t = tracks.addClickTrack();
    if (t == nullptr) return;   // 1 つだけ
    t->setClickSound(engine.getMetronome().getSound());
    t->setClickAccent(engine.getMetronome().getAccent());
    t->setVolume(-7.0f);
    t->setPan(engine.getMetronome().getPan());
    finishAdding(t);
}

void TrackEditor::duplicate(int index, bool includeTakes)
{
    auto* source = tracks.getTrack(index);
    if (source == nullptr || source->isClickTrack()) return;
    inserts.finishLoading();   // 曲を開いた直後の、まだ読み込んでいないプラグインも写す
    auto* copy = tracks.duplicateTrack(index, includeTakes);
    if (copy == nullptr) return;
    inserts.copyAll(source->getPluginChain(), copy->getPluginChain());
    finishAdding(copy);
}

// ── 削除 ────────────────────────────────────────────────────────────

void TrackEditor::leave(Track* t)
{
    if (t == nullptr) return;
    onLeaving(t);
    engine.clearPlayback();   // 音の処理が手放すまで待つ
}

void TrackEditor::remove(const std::vector<int>& indices)
{
    const auto leaving = at(indices);
    if (leaving.empty()) return;
    inserts.finishLoading();   // 読み込み途中のまま消すと、戻した時にプラグインが抜ける

    // フォルダだけを消す時は、残る中のトラックを先に外へ出す
    std::vector<FolderAssignAction::ParentChange> orphans;
    for (auto* folder : leaving)
        if (folder->isFolderTrack())
            for (auto* child : tracks.getFolderChildren(folder))
                if (! contains(leaving, child)) orphans.push_back({ child, folder, nullptr });

    undo.beginNewTransaction();
    if (! orphans.empty()) undo.perform(new FolderAssignAction(tracks, std::move(orphans), {}, {}, onArranged));
    undo.perform(new TrackDeleteAction(tracks, leaving, [this](Track* t) { leave(t); }, onAddedOrRemoved));
}

// ── 並べ替えとフォルダ ──────────────────────────────────────────────

// 動かしたトラックを選んだままにする
std::function<void()> TrackEditor::afterMoving(Tracks moved)
{
    return [this, moved = std::move(moved)]
    {
        onArranged();
        onSelect(moved);
    };
}

// 並べ替えは済んでいるので、最初の perform は何もしない
void TrackEditor::recordReorder(Tracks before, Tracks after, Tracks moved)
{
    undo.beginNewTransaction();
    undo.perform(new TrackReorderAction(tracks, std::move(before), std::move(after), afterMoving(std::move(moved))));
}

// これも済んでいる (最初の perform は同じ状態にするだけ)
void TrackEditor::recordFolderDrop(Tracks before, Tracks after, Tracks moved, const std::vector<std::pair<Track*, Track*>>& parentsBefore, Track* newParent)
{
    if (parentsBefore.empty()) return;
    std::vector<FolderAssignAction::ParentChange> changes;
    for (auto& [child, oldParent] : parentsBefore) changes.push_back({ child, oldParent, newParent });
    undo.beginNewTransaction();
    undo.perform(new FolderAssignAction(tracks, std::move(changes), std::move(before), std::move(after), afterMoving(std::move(moved))));
}

void TrackEditor::moveToFolder(const std::vector<int>& indices, int folderIndex)
{
    auto* folder = tracks.getTrack(folderIndex);
    if (folder != nullptr && ! folder->isFolderTrack()) return;

    Tracks moved;
    std::vector<FolderAssignAction::ParentChange> changes;
    for (auto* t : at(indices))
    {
        if (t->isFolderTrack() || t->isClickTrack() || t->getFolderParent() == folder) continue;
        moved.push_back(t);
        changes.push_back({ t, t->getFolderParent(), folder });
    }
    if (changes.empty()) return;

    const auto before = tracks.getTracks();
    auto after = before;
    if (folder != nullptr)   // フォルダの中の最後へ。出す時の位置は FolderAssignAction が決める (元のフォルダのすぐ後ろ)
    {
        after.erase(std::remove_if(after.begin(), after.end(), [&](Track* t) { return contains(moved, t); }), after.end());
        auto place = std::find(after.begin(), after.end(), folder) + 1;
        while (place != after.end() && (*place)->getFolderParent() == folder) ++place;
        after.insert(place, moved.begin(), moved.end());
    }
    undo.beginNewTransaction();
    undo.perform(new FolderAssignAction(tracks, std::move(changes), before, std::move(after), afterMoving(moved)));
}

void TrackEditor::moveClipToNewTrack(const ClipState& clip, bool stereo, Lane* from, AudioClip* moved)
{
    if (from == nullptr || moved == nullptr) return;
    auto* track = tracks.addTrack(clip.name.isNotEmpty() ? clip.name : clip.file.getFileNameWithoutExtension(), stereo);
    if (track == nullptr) return;
    undo.beginNewTransaction("Move to New Track");
    recordAdded(track);
    undo.perform(new ClipDeleteAction(from, moved, onClipsEdited));
    undo.perform(new ClipAddAction(track->ensureLane(0), clip, track->getFormatManager(), track->getThumbnailCache(), onClipsEdited));
    onClipMoved();
}

// ── 名前・色・音量・ミュートなど ────────────────────────────────────

void TrackEditor::change(Track* t, const std::function<void()>& with, Step step)
{
    if (t == nullptr || ! with) return;
    const auto before = TrackState::of(*t);
    with();
    const auto after = TrackState::of(*t);
    if (before == after) return;
    if (step == Step::New) undo.beginNewTransaction();
    undo.perform(new SnapshotAction<TrackState>(before, after, [this, t, before, after](const TrackState& state)
    {
        if (tracks.indexOf(t) < 0) return;
        state.applyDifferencesFrom(state == before ? after : before, *t);
        onValuesChanged();
    }));
}

void TrackEditor::setAll(const std::vector<int>& indices, const std::function<void(Track&)>& set)
{
    undo.beginNewTransaction();
    for (auto* t : at(indices)) change(t, [&] { set(*t); }, Step::Same);
}

void TrackEditor::muteAll(const std::vector<int>& indices, bool on) { setAll(indices, [on](Track& t) { t.setMuted(on); }); }
void TrackEditor::soloAll(const std::vector<int>& indices, bool on) { setAll(indices, [on](Track& t) { t.setSoloed(on); }); }
