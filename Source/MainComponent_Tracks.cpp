// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// トラックの追加 / 複製 / 削除 / 並べ替え / フォルダへの出し入れと、音量や名前などの変更 (すべて Undo できる)

#include "MainComponent.h"
#include "Edit/TrackActions.h"
#include "Project/ProjectPlugins.h"
#include "Tracks/TrackState.h"
#include "VST/PluginChain.h"

bool MainComponent::trackStillExists(const Track* t) const
{
    return t != nullptr && trackManager.indexOf(t) >= 0;
}

// ── 変えた後の画面と再生の更新 ──────────────────────────────────────

void MainComponent::refreshViews()
{
    trackHeaderPanel.refresh();
    timelineView.refresh();
}

void MainComponent::tracksEdited()
{
    refreshViews();
    audioEngine.invalidatePlayback();
    if (trackHeaderPanel.onTrackChanged) trackHeaderPanel.onTrackChanged();
    markProjectDirty();
}

// 並びが変わると番号がずれるので、トラックそのもので選び直す
void MainComponent::selectTracks(const std::vector<Track*>& tracks)
{
    std::vector<int> indices;
    for (auto* t : tracks)
        if (trackStillExists(t)) indices.push_back(trackManager.indexOf(t));
    selectedTrackIndex = indices.empty() ? -1 : indices.front();
    trackHeaderPanel.setSelectedTracks(indices);
}

// TrackManager から知らせが来た時 (追加・削除・並べ替えのどれでも)
void MainComponent::refreshTracks()
{
    // 主選択は番号で持っているので、同じトラックを指すように付け直す (消えたら -1)
    const Track* selected = juce::isPositiveAndBelow(selectedTrackIndex, (int) lastTrackOrder.size())
                              ? lastTrackOrder[(size_t) selectedTrackIndex] : nullptr;
    const auto tracks = trackManager.getTracks();
    lastTrackOrder.assign(tracks.begin(), tracks.end());
    if (selected != nullptr) selectedTrackIndex = trackManager.indexOf(selected);

    refreshViews();
    statusBar.setTrackCount(trackManager.getTrackCount());
    if (playLanesChanged()) audioEngine.invalidatePlayback();
}

// 再生の準備はトラックを番号で持つ。並びや、鳴らすレーン (テイクのソロ) が変わったら作り直す
bool MainComponent::playLanesChanged()
{
    std::vector<std::pair<const Track*, int>> now;
    for (auto* t : trackManager.getTracks()) now.emplace_back(t, t->getPlayLaneIndex());
    if (now == lastPlayLanes) return false;
    lastPlayLanes = std::move(now);
    return true;
}

// ── 追加と複製 ──────────────────────────────────────────────────────

// 選んでいるトラックのうち、いちばん下のもののすぐ後ろ。選んでいなければ末尾 (-1)
int MainComponent::newTrackInsertAfter() const
{
    const auto& selected = trackHeaderPanel.getSelectedTrackIndices();
    return selected.empty() ? -1 : *std::max_element(selected.begin(), selected.end());
}

// 追加したトラックを Undo に積む。音量などを決めた後に呼ぶ (欄は追加した時の値で作られているので、ここで出し直す)
void MainComponent::finishAddingTrack(Track* t)
{
    if (t == nullptr) return;
    pushTrackAddUndo(t);
    refreshViews();
    audioEngine.invalidatePlayback();
    markProjectDirty();
}

void MainComponent::addAudioTrack(bool stereo, bool atBottom)
{
    finishAddingTrack(trackManager.addTrack({}, stereo, atBottom ? -1 : newTrackInsertAfter()));
}

// 中身は空のまま。クリップはタイムラインでダブルクリックか Option+ドラッグで作る
void MainComponent::addMidiTrack()
{
    const auto tracks = trackManager.getTracks();
    const auto count  = std::count_if(tracks.begin(), tracks.end(), [](const Track* t) { return t->isMidiTrack(); });
    auto* t = trackManager.addTrack("MIDI " + juce::String(count + 1), /*stereo*/ true, newTrackInsertAfter(), /*midi*/ true);
    if (t != nullptr) t->setVolume(Track::newMidiTrackVolume);
    finishAddingTrack(t);
}

void MainComponent::addFolderTrack()
{
    int after = newTrackInsertAfter();
    if (auto* selected = trackManager.getTrack(after))   // フォルダの中を選んでいれば、そのフォルダの後ろへ
        if (auto* folder = selected->isFolderTrack() ? selected : selected->getFolderParent())
            after = trackManager.folderRunEnd(trackManager.indexOf(folder)) - 1;
    finishAddingTrack(trackManager.addFolderTrack(after));
}

void MainComponent::addAppCaptureTrack()
{
    finishAddingTrack(trackManager.addAppCaptureTrack(newTrackInsertAfter()));
}

// 今のメトロノームの音色とパンを引き継いで、追加してすぐ鳴るようにする
void MainComponent::addClickTrack()
{
    if (auto* t = trackManager.addClickTrack())
    {
        t->setClickSound(audioEngine.getMetronomeSound());
        t->setClickAccent(audioEngine.getMetronomeAccent());
        t->setVolume(-7.0f);
        t->setPan(audioEngine.getMetronomePan());
        finishAddingTrack(t);
    }
    syncClickTrackToEngine();
}

void MainComponent::duplicateTrack(int sourceTrackIdx, bool includeTakeLanes)
{
    auto* source = trackManager.getTrack(sourceTrackIdx);
    if (source == nullptr || source->isClickTrack()) return;
    flushPendingPluginRestores();   // 曲を開いた直後の、まだ読み込んでいないプラグインも写す
    auto* copy = trackManager.duplicateTrack(sourceTrackIdx, includeTakeLanes);
    if (copy == nullptr) return;
    copyPlugins(source->getPluginChain(), copy->getPluginChain());
    finishAddingTrack(copy);
}

// プラグインは写せないので、同じものを作って設定を読ませる
void MainComponent::copyPlugins(PluginChain& from, PluginChain& to)
{
    for (int slot = 0; slot < from.getNumPlugins(); ++slot)
    {
        auto* plugin = from.getPlugin(slot);
        if (plugin == nullptr) continue;
        const auto saved = from.readState(slot);
        juce::MemoryBlock state;
        state.fromBase64Encoding(saved);
        juce::String error;
        if (auto made = createPlugin(plugin->getPluginDescription(), error, &state))
            to.put(slot, { std::move(made), from.isBypassed(slot), saved });
        else if (auto xml = ProjectPlugins::toXml(from, slot))
            to.setMissingPlugin(slot, *xml);   // 作れなければ設定だけ引き継ぐ (枠に ⚠ が付く)。黙って消さない
    }
    to.copyMissingPluginsFrom(from);
}

// ── 追加と削除の Undo ───────────────────────────────────────────────
// 外したトラックは破棄せず Undo の履歴が持つので、戻すと同じプラグインやクリップのまま帰ってくる

// 並びから外す直前。このトラックを使っている窓と再生を先に止める
void MainComponent::releaseTrack(Track* t)
{
    if (t == nullptr) return;
    recordingMgr.trackWillBeRemoved(t);
    auto& chain = t->getPluginChain();
    for (int slot = 0; slot < chain.getNumPlugins(); ++slot) closePluginEditorFor(chain.getPlugin(slot));
    for (int i = 0; i < t->getMidiClipCount(); ++i) closePianoRollFor(t->getMidiClip(i));
    audioEngine.clearPlayback();   // 音の処理が手放すまで待つ
}

void MainComponent::tracksAddedOrRemoved()
{
    selectTracks({});
    scheduleWaveformRefresh();
    tracksEdited();
}

// t は追加済み。newTransaction = false は、続けて積んで 1 回の Undo で戻す時 (MIDI の取り込みなど)
void MainComponent::pushTrackAddUndo(Track* t, bool newTransaction)
{
    if (t == nullptr) return;
    if (newTransaction) undoManager.beginNewTransaction();
    undoManager.perform(new EditActions::TrackAddAction(
        trackManager, t, [this](Track* leaving) { releaseTrack(leaving); }, [this] { tracksAddedOrRemoved(); }));
}

void MainComponent::deleteTracks(const std::vector<int>& indices)
{
    if (isRecording) return;   // 録音先のトラックを消さない
    std::vector<Track*> leaving;
    for (const int i : std::set<int>(indices.begin(), indices.end()))
        if (auto* t = trackManager.getTrack(i)) leaving.push_back(t);
    if (leaving.empty()) return;
    flushPendingPluginRestores();   // 読み込み途中のまま消すと、戻した時にプラグインが抜ける

    // フォルダだけを消す時は、残る中のトラックを先に外へ出す
    std::vector<EditActions::FolderAssignAction::ParentChange> orphans;
    for (auto* folder : leaving)
        if (folder->isFolderTrack())
            for (auto* child : trackManager.getFolderChildren(folder))
                if (std::find(leaving.begin(), leaving.end(), child) == leaving.end()) orphans.push_back({ child, folder, nullptr });

    undoManager.beginNewTransaction();
    if (!orphans.empty())
        undoManager.perform(new EditActions::FolderAssignAction(trackManager, std::move(orphans), {}, {}, [this] { tracksEdited(); }));
    undoManager.perform(new EditActions::TrackDeleteAction(
        trackManager, std::move(leaving), [this](Track* t) { releaseTrack(t); }, [this] { tracksAddedOrRemoved(); }));
}

// ── 並べ替えとフォルダ ──────────────────────────────────────────────

// 動かしたトラックを選んだままにする
std::function<void()> MainComponent::afterMovingTracks(std::vector<Track*> moved)
{
    return [this, moved = std::move(moved)]
    {
        tracksEdited();
        selectTracks(moved);
    };
}

// 並べ替えはトラック欄が済ませている (最初の perform は何もしない)
void MainComponent::pushTrackReorderUndo(std::vector<Track*> before, std::vector<Track*> after, std::vector<Track*> moved)
{
    undoManager.beginNewTransaction();
    undoManager.perform(new EditActions::TrackReorderAction(trackManager, std::move(before), std::move(after), afterMovingTracks(std::move(moved))));
}

// ドラッグでフォルダに入れた / 出した時。これもトラック欄が済ませている (最初の perform は同じ状態にするだけ)
void MainComponent::pushTrackFolderDropUndo(std::vector<Track*> before, std::vector<Track*> after, std::vector<Track*> moved,
                                            const std::vector<std::pair<Track*, Track*>>& parentsBefore, Track* newParent)
{
    if (parentsBefore.empty()) return;
    std::vector<EditActions::FolderAssignAction::ParentChange> changes;
    for (auto& [child, oldParent] : parentsBefore) changes.push_back({ child, oldParent, newParent });
    undoManager.beginNewTransaction();
    undoManager.perform(new EditActions::FolderAssignAction(trackManager, std::move(changes), std::move(before), std::move(after), afterMovingTracks(std::move(moved))));
}

// 右クリックの「フォルダへ移動」。folderIdx = -1 はフォルダから出す
void MainComponent::moveTracksToFolder(const std::vector<int>& indices, int folderIdx)
{
    auto* folder = trackManager.getTrack(folderIdx);
    if (folder != nullptr && !folder->isFolderTrack()) return;

    std::vector<Track*> moved;
    std::vector<EditActions::FolderAssignAction::ParentChange> changes;
    for (const int i : std::set<int>(indices.begin(), indices.end()))   // 今の並びの順に
    {
        auto* t = trackManager.getTrack(i);
        if (t == nullptr || t->isFolderTrack() || t->isClickTrack() || t->getFolderParent() == folder) continue;
        moved.push_back(t);
        changes.push_back({ t, t->getFolderParent(), folder });
    }
    if (changes.empty()) return;

    const auto before = trackManager.getTracks();
    auto after = before;
    if (folder != nullptr)   // フォルダの中の最後へ。出す時の位置は FolderAssignAction が決める (元のフォルダのすぐ後ろ)
    {
        after.erase(std::remove_if(after.begin(), after.end(), [&](Track* t) { return std::find(moved.begin(), moved.end(), t) != moved.end(); }), after.end());
        auto at = std::find(after.begin(), after.end(), folder) + 1;
        while (at != after.end() && (*at)->getFolderParent() == folder) ++at;
        after.insert(at, moved.begin(), moved.end());
    }
    undoManager.beginNewTransaction();
    undoManager.perform(new EditActions::FolderAssignAction(trackManager, std::move(changes), before, std::move(after), afterMovingTracks(moved)));
}

// ── 名前・色・音量・ミュートなど ────────────────────────────────────

// newTransaction = false は、呼ぶ側が始めた 1 回の Undo に続けて積む時
void MainComponent::applyTrackEditUndoable(Track* t, const std::function<void()>& change, bool newTransaction)
{
    if (t == nullptr || !change) return;
    const auto before = TrackState::of(*t);
    change();
    const auto after = TrackState::of(*t);
    if (before == after) return;
    if (newTransaction) undoManager.beginNewTransaction();
    undoManager.perform(new EditActions::SnapshotAction<TrackState>(before, after, [this, t, before, after](const TrackState& state)
    {
        if (!trackStillExists(t)) return;
        state.applyDifferencesFrom(state == before ? after : before, *t);
        trackHeaderPanel.refresh();
        if (trackHeaderPanel.onTrackChanged) trackHeaderPanel.onTrackChanged();
        audioEngine.invalidatePlayback();
    }));
}

// Shift+Option+クリック: 押したトラックと選んでいるトラックを、まとめて同じ値にする
void MainComponent::applyToggleToSelectedTracks(int clickedIdx, bool value, bool solo)
{
    auto scope = trackHeaderPanel.getSelectedTrackIndices();
    scope.insert(clickedIdx);
    undoManager.beginNewTransaction();
    for (const int i : scope)
        if (auto* t = trackManager.getTrack(i))
            applyTrackEditUndoable(t, [t, solo, value] { if (solo) t->setSoloed(value); else t->setMuted(value); }, /*newTransaction*/ false);
}
