// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <functional>
#include <vector>
#include "../Tracks/TrackManager.h"

class AudioEngine;
class InsertEditor;
struct ClipState;

/** トラックの追加 / 複製 / 削除 / 並べ替え / フォルダへの出し入れと、音量や名前などの変更 (すべて Undo できる)。
    外したトラックは破棄せず Undo の履歴が持つので、戻すと同じプラグインやクリップのまま帰ってくる。 */
class TrackEditor
{
public:
    using Tracks = std::vector<Track*>;

    TrackEditor(TrackManager& t, AudioEngine& e, juce::UndoManager& u, InsertEditor& i) : tracks(t), engine(e), undo(u), inserts(i) {}

    // ── 知らせる先 ──
    std::function<void()>       onAdded;           // 追加した (Undo に積んだ後)
    std::function<void()>       onAddedOrRemoved;  // 元に戻す / やり直しも含めて、増えた / 消えた
    std::function<void()>       onArranged;        // 並びやフォルダが変わった
    std::function<void()>       onValuesChanged;   // 名前・色・音量など
    std::function<void(Track*)> onLeaving;         // 並びから外す直前 (このトラックを使っている窓を閉じる)
    std::function<void(const Tracks&)> onSelect;   // このトラックを選んだ状態にする
    std::function<void()>       onClipsEdited;     // クリップが増えた / 消えた (元に戻す / やり直しでも)
    std::function<void()>       onClipMoved;       // 新しいトラックへ移し終えた
    std::function<int()>        insertAfter;       // 新しいトラックを足す所 (このトラックのすぐ後ろ。-1 = 末尾)

    // ── 追加 ──
    void addAudio(bool stereo, bool atBottom);
    void addMidi();             // 中身は空のまま
    void addFolder();
    void addAppCapture();
    void addClick();            // 今のメトロノームの音色とパンを引き継ぐ
    void duplicate(int index, bool includeTakes);
    // 追加したトラックを Undo に積む。音量などを決めた後に呼ぶ
    void finishAdding(Track*);
    // 同上。続けて積んで 1 回の Undo で戻す時 (取り込みなど)
    void recordAdded(Track*);

    // ── 削除・並び ──
    void remove(const std::vector<int>& indices);
    void moveToFolder(const std::vector<int>& indices, int folderIndex);   // -1 = フォルダから出す
    // トラック欄のドラッグが済ませた並べ替えを積む
    void recordReorder(Tracks before, Tracks after, Tracks moved);
    void recordFolderDrop(Tracks before, Tracks after, Tracks moved, const std::vector<std::pair<Track*, Track*>>& parentsBefore, Track* newParent);

    // クリップをトラックの無い所へ落とした時。新しいトラックを作って移す (1 回の Undo で戻る)
    void moveClipToNewTrack(const ClipState& clip, bool stereo, Lane* from, AudioClip* moved);

    // ── 名前・色・音量・ミュートなど ──
    enum class Step { New, Same };          // 新しい 1 回にする / 今のまとまりに足す
    void change(Track*, const std::function<void()>&, Step step = Step::New);
    void muteAll(const std::vector<int>& indices, bool on);
    void soloAll(const std::vector<int>& indices, bool on);

private:
    void leave(Track*);
    std::function<void()> afterMoving(Tracks moved);
    void setAll(const std::vector<int>& indices, const std::function<void(Track&)>&);
    Tracks at(const std::vector<int>& indices) const;    // 今の並びの順に、重複なし

    TrackManager&      tracks;
    AudioEngine&       engine;
    juce::UndoManager& undo;
    InsertEditor&      inserts;
};
