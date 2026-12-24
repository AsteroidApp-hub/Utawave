// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <functional>
#include <map>
#include <vector>
#include "ClipSelection.h"
#include "EditActions.h"
#include "RangeSelection.h"
#include "../Tracks/CrossfadeKeeper.h"

/** クリップを変える時に必ず通す所。変わった分だけを Undo に積み、変わったことを画面と再生へ知らせる。
    波形はどの操作 (削除・貼り付け・ドラッグ・右クリックなど) も、
      change / record … いくつかのクリップを変えて、変わった分だけを積む
      clearSpace      … ある範囲を空ける (またがるクリップは切る / 分ける)
      place           … 場所を空けてから置き、隣と短いクロスフェードでつなぐ
    の 3 つを、MIDI は replaceMidi を通す。 */
class ClipEditor
{
public:
    enum class Step { New, Same };                 // 新しい 1 回にする / 今のまとまりに足す
    enum class CutEdge { KeepFade, ShortFade };    // 切り口のフェード: 元のまま / 短いフェード
    using NewMidiClip = EditActions::MidiClipReplaceAction::NewMidiClip;

    // つなぎ目に作るクロスフェードの最小の長さ (幾何の計算は ClipInsertGeometry::planInsertOverlap)
    static constexpr double kMinCrossfadeSecs   { 0.030 };
    static constexpr double kOverlapEpsilonSecs { 0.001 };   // これより重なっていれば「重なりあり」
    static constexpr double kShortFadeSecs      { 0.010 };   // 切り口がプチッと鳴らないためのフェード

    explicit ClipEditor(TrackManager& tm) : tracks(tm) {}

    // ── 知らせる先 ──
    std::function<void()>          onEdited;             // 曲が変わった (元に戻す / やり直しでも)
    std::function<void()>          onRedraw;             // 見た目を描き直す
    std::function<void()>          onFilesChanged;       // 波形ファイルが差し替わった
    std::function<void(MidiClip*)> onMidiWillBeRemoved;  // もうすぐ消える (開いているピアノロールを閉じる)
    std::function<void(MidiClip*)> onMidiNotesChanged;   // 中のノートを書き換えた
    std::function<void()>          onMidiReplaced;       // 消えた / 増えた
    EditActions::ClipSink          discard;              // 取り除いたクリップを、再生が読み終わるまで預ける

    // ── Undo ──
    void setUndoManager(juce::UndoManager* um) { undo = um != nullptr ? um : &ownUndo; }
    void begin(const juce::String& name = {})  { undo->beginNewTransaction(name); }
    bool perform(juce::UndoableAction* action) { return undo->perform(action); }
    void edited() const                        { if (onEdited) onEdited(); }
    void redraw() const                        { if (onRedraw) onRedraw(); }

    // ── 波形 ──
    // clips を with で変え、変わった分を積む。返り値は変わった数
    int  change(const std::vector<AudioClip*>& clips, const std::function<void(AudioClip&)>& with,
                const juce::String& name = {}, Step step = Step::New);
    // もう変えてある時に使う。touched = 変える前に控えたもの
    int  record(const std::vector<ClipState>& touched, const juce::String& name = {}, Step step = Step::New);

    // 1 つずつの操作。どれも今のまとまりに足す
    AudioClip* add(Track& track, Lane& lane, const ClipState& clip, juce::int64 behindUid = 0);   // behindUid のすぐ後ろの並びに置く (0 = 最前面)
    void       remove(Lane& lane, AudioClip* clip);
    void       cutIntoPieces(const ClipRef& ref, std::vector<EditActions::StripSilenceAction::Segment> keep, double fade);
    void       split(const ClipRef& ref, double at);
    void       recordLane(Track& track, Lane& lane, std::vector<ClipState> before);               // 行をまるごと変えた後に
    void       recordOrder(Lane& lane, const std::vector<juce::int64>& before);                   // 並び (前後関係) を変えた後に

    // [from, to] を空ける。keep のクリップは触らない。crossfade > 0 なら、その長さだけ残して切り
    // (後で置くクリップと重ねる分)、両端に使えた長さを返す
    struct JoinFades { double left { 0.0 }, right { 0.0 }; };
    JoinFades clearSpace(Track& track, Lane& lane, double from, double to, double crossfade,
                         const std::vector<AudioClip*>& keep, CutEdge edge = CutEdge::KeepFade);
    struct Placement { Track* track; Lane* lane; ClipState clip; };
    std::vector<AudioClip*> place(const std::vector<Placement>& list);

    // クロスフェードの途中や近くを切って残りが短くなった時、短いクロスフェードでつなぎ直す。
    // beforeCut は切る前の重なり、added は今回置いたクリップ (見ない)
    void keepCrossfades(Lane& lane, const CrossfadeKeeper::Snapshot& beforeCut, const std::vector<AudioClip*>& added = {});
    // 別の所へ持っていく時の内容 (クロスフェードのための長いフェードを、短いフェードに直したもの)
    static ClipState withoutCrossfades(AudioClip& clip, const Lane& lane);

    // ── MIDI ──
    // 取り除いて置き換える (分割 / 削除 / 作成)。元に戻すと同じクリップそのものが戻る
    void replaceMidi(Track& track, std::vector<MidiClip*> remove, std::vector<NewMidiClip> add, Step step = Step::New);
    // 置く。重なる既存の部分は置き換える (MIDI は重なるとノートが二重に鳴る)
    void placeMidi(Track& track, std::vector<NewMidiClip> clips, Step step = Step::Same);
    void clearMidi(Track& track, double from, double to);       // [from, to] を空ける
    void clearMidiUnder(MidiClip& clip);                        // 動かした / 作ったクリップの下になった部分を取り除く
    void recordMidiBounds(MidiClip& clip, double oldStart, double oldDuration);
    void recordMidiNotes(MidiClip& clip, juce::MidiMessageSequence before, juce::MidiMessageSequence after);

private:
    TrackManager&      tracks;
    juce::UndoManager  ownUndo;            // 渡されていない時に使う (undo は常に有効)
    juce::UndoManager* undo { &ownUndo };
};

/** タイムラインの編集の状態一式。画面 (TimelineView) が 1 つ持ち、編集の操作 (…Commands / …Tools) に渡す。 */
struct EditSession
{
    explicit EditSession(TrackManager& tm) : tracks(tm), selection(tm), range(tm), edit(tm) {}

    TrackManager&  tracks;
    ClipSelection  selection;
    RangeSelection range;
    ClipEditor     edit;

    // メニューや案内のように後から呼ばれる処理を包む。クリップは作り直されることがあるので、
    // 呼ばれた時に今の場所を探し直し、もう無ければ何もしない
    std::function<void()> forClip(const AudioClip& clip, std::function<void(const ClipRef&)> action);

    JUCE_DECLARE_WEAK_REFERENCEABLE(EditSession)
};
