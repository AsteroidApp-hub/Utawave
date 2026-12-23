// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <map>
#include "../Tracks/ClipState.h"
#include "MidiActions.h"

namespace EditActions
{

// 破棄系アクションが「取り除いた AudioClip」の所有権を渡す先 (遅延破棄シンク)。
// AudioEngine::deferClipDestruction に繋ぐ。再生中編集でも他トラックを止めずに済むよう、
// クリップを即破棄せず参照中スナップショットの寿命に合わせて回収させる。
using ClipSink = std::function<void(std::vector<std::unique_ptr<AudioClip>>&&)>;

// 通し番号 (AudioClip::getUid) から、今レーンにあるクリップを探す。無ければ nullptr。
// LaneSnapshotAction / ClipSplitAction / StripSilenceAction は undo/redo でクリップを作り直すため、
// 履歴がポインタを覚えていると破棄済みを触る (v0.5.6 Windows 実クラッシュ) か、見つからずに
// 「録音の前にしたクリップの移動が元に戻らない」ことになる。番号は作り直しても引き継がれる。
// TimelineView::clipResolver (全レーン走査) を繋ぐ。
using ClipResolver = std::function<AudioClip*(juce::int64 uid)>;

inline AudioClip* findClipByUid(const Lane& lane, juce::int64 uid)
{
    for (auto& c : lane.clips)
        if (c->getUid() == uid) return c.get();
    return nullptr;
}

// レーンの並びは前後関係 (後ろが前面 = 重なった部分で鳴る方)。Undo で戻す時は元の位置へ入れる。
// 末尾に足すと、下に隠れていたクリップが前面に出て聞こえる音が変わる
inline void insertClipAt(Lane& lane, std::unique_ptr<AudioClip> clip, size_t index)
{
    lane.clips.insert(lane.clips.begin() + (std::ptrdiff_t) juce::jmin(index, lane.clips.size()), std::move(clip));
}

// レーンから取り外して所有権を返す (無ければ nullptr)。index には並びの中の位置を返す
inline std::unique_ptr<AudioClip> takeClipByUid(Lane& lane, juce::int64 uid, size_t* index = nullptr)
{
    for (auto it = lane.clips.begin(); it != lane.clips.end(); ++it)
        if ((*it)->getUid() == uid)
        {
            if (index != nullptr) *index = (size_t) (it - lane.clips.begin());
            auto taken = std::move(*it);
            lane.clips.erase(it);
            return taken;
        }
    return nullptr;
}

// レーンの末尾 (numBefore 番目以降) に足した片を index の位置へまとめて動かす
inline void placePiecesAt(Lane& lane, size_t numBefore, size_t index)
{
    auto& c = lane.clips;
    if (index < numBefore && numBefore < c.size())
        std::rotate(c.begin() + (std::ptrdiff_t) index, c.begin() + (std::ptrdiff_t) numBefore, c.end());
}

// 最後に足したクリップを、uid のクリップのすぐ後ろへ動かす。並びは重なった所でどちらが聞こえるかを
// 決めるので、分割で残した右側は元のクリップと同じ前後関係に置く
inline void placeLastAfter(Lane& lane, juce::int64 uid)
{
    if (uid == 0 || lane.clips.empty()) return;
    for (size_t i = 0; i + 1 < lane.clips.size(); ++i)
        if (lane.clips[i]->getUid() == uid) { placePiecesAt(lane, lane.clips.size() - 1, i + 1); return; }
}

// レーンの並び (前後関係) だけを変える
class LaneOrderAction : public juce::UndoableAction
{
public:
    LaneOrderAction(Lane* l, std::vector<juce::int64> beforeUids, std::vector<juce::int64> afterUids,
                    std::function<void()> onChangeCb)
        : lane(l), before(std::move(beforeUids)), after(std::move(afterUids)), onChange(std::move(onChangeCb)) {}

    static std::vector<juce::int64> orderOf(const Lane& l)
    {
        std::vector<juce::int64> uids;
        for (auto& c : l.clips) uids.push_back(c->getUid());
        return uids;
    }
    bool perform() override { return apply(after); }
    bool undo()    override { return apply(before); }

private:
    bool apply(const std::vector<juce::int64>& order)
    {
        if (lane == nullptr) return false;
        auto indexIn = [&order](const std::unique_ptr<AudioClip>& c)
        { return std::find(order.begin(), order.end(), c->getUid()) - order.begin(); };
        std::stable_sort(lane->clips.begin(), lane->clips.end(),
                         [&](const auto& a, const auto& b) { return indexIn(a) < indexIn(b); });
        if (onChange) onChange();
        return true;
    }

    Lane* lane;
    std::vector<juce::int64> before, after;
    std::function<void()> onChange;
};

// ───────────────────────── 汎用スナップショット ─────────────────────────
// 任意の値型 T を before/after で差し替える Undo Action。
// 「状態をまるごと差し替える」系の編集 (マーカー / テンポ・拍子変更 / 曲全体の BPM /
// トラックのプロパティ等) に使う。apply は perform/undo の両方で呼ばれ、与えられた値を
// 実体へ書き戻す責務を持つ (UI 更新・dirty マークも apply 側で行う)。
// T は値 (vector やプレーンな構造体) を保持するため、Track* 等の生ポインタを T に入れない
// 限りダングリングしない。生ポインタを伴う場合は apply 内で存在チェックすること。
template <typename T>
class SnapshotAction : public juce::UndoableAction
{
public:
    SnapshotAction(T beforeVal, T afterVal, std::function<void(const T&)> applyFn)
        : oldV(std::move(beforeVal)), newV(std::move(afterVal)), apply(std::move(applyFn)) {}

    bool perform() override { if (apply) apply(newV); return true; }
    bool undo()    override { if (apply) apply(oldV); return true; }

private:
    T oldV, newV;
    std::function<void(const T&)> apply;
};

// 複数クリップのプロパティ変更（移動・リサイズ・フェード・クロスフェード）
// resolverCb (クリップの探索) は必須引数。本番経路は TimelineView::clipResolver() を渡す。
// nullptr は「対象クリップの寿命を呼び出し側が保証する」テスト等の限定用途のみ (明示させるため
// デフォルト引数にしない。PluginActions の ChainResolver と同じ作法)
class ClipsPropertyAction : public juce::UndoableAction
{
public:
    ClipsPropertyAction(std::vector<ClipState> oldS,
                        std::vector<ClipState> newS,
                        std::function<void()> onChangeCb,
                        ClipResolver resolverCb)
        : oldStates(std::move(oldS)),
          newStates(std::move(newS)),
          onChange(std::move(onChangeCb)),
          resolve(std::move(resolverCb)) {}

    bool perform() override { return applyStates(newStates); }
    bool undo()    override { return applyStates(oldStates); }

private:
    bool applyStates(const std::vector<ClipState>& states)
    {
        for (auto& s : states)
            s.restoreTo(resolve ? resolve(s.uid) : s.clip);  // 見つからないクリップは触らない
        if (onChange) onChange();
        return true;
    }

    std::vector<ClipState> oldStates;
    std::vector<ClipState> newStates;
    std::function<void()>  onChange;
    ClipResolver           resolve;
};

// クリップ追加（コピー＆ペースト・複製で使用、undo で削除）
class ClipAddAction : public juce::UndoableAction
{
public:
    ClipAddAction(Lane* l, ClipState newClip,
                  juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                  std::function<void()> onChangeCb,
                  juce::int64 placeAfterUid = 0)   // 並びをこのクリップのすぐ後ろにする (0 = 最前面)
        : lane(l), params(std::move(newClip)),
          formatMgr(fmt), thumbCache(cache),
          onChange(std::move(onChangeCb)), afterUid(placeAfterUid) {}

    bool perform() override
    {
        if (!lane) return false;
        if (stored)
        {
            // Redo: 保存していたクリップを戻す
            addedPtr = stored.get();
            insertClipAt(*lane, std::move(stored), storedIndex);
        }
        else
        {
            // 初回: 新規作成
            addedPtr = params.addTo(*lane, formatMgr, thumbCache);
            addedUid = addedPtr->getUid();
            placeLastAfter(*lane, afterUid);
        }
        if (onChange) onChange();
        return addedPtr != nullptr;
    }

    bool undo() override
    {
        if (!lane) return false;
        stored = takeClipByUid(*lane, addedUid, &storedIndex);
        if (! stored) return false;
        addedPtr = nullptr;
        if (onChange) onChange();
        return true;
    }

    AudioClip* getAddedClip() const { return addedPtr; }

private:
    Lane*                       lane;
    ClipState                   params;
    juce::AudioFormatManager&   formatMgr;
    juce::AudioThumbnailCache&  thumbCache;
    std::function<void()>       onChange;
    juce::int64                 afterUid;

    AudioClip*                  addedPtr { nullptr };
    juce::int64                 addedUid { 0 };
    std::unique_ptr<AudioClip>  stored;
    size_t                      storedIndex { 0 };
};

// クリップ削除（unique_ptr で保持して undo で復活）
class ClipDeleteAction : public juce::UndoableAction
{
public:
    ClipDeleteAction(Lane* l, AudioClip* clipToRemove,
                     std::function<void()> onChangeCb)
        : lane(l), clipUid(clipToRemove != nullptr ? clipToRemove->getUid() : 0), onChange(std::move(onChangeCb)) {}

    bool perform() override
    {
        if (!lane || clipUid == 0) return false;
        stored = takeClipByUid(*lane, clipUid, &storedIndex);
        if (! stored) return false;
        if (onChange) onChange();
        return true;
    }

    bool undo() override
    {
        if (!lane || !stored) return false;
        insertClipAt(*lane, std::move(stored), storedIndex);
        if (onChange) onChange();
        return true;
    }

private:
    Lane*                       lane;
    juce::int64                 clipUid;
    std::unique_ptr<AudioClip>  stored;
    size_t                      storedIndex { 0 };
    std::function<void()>       onChange;
};

// 1 つのクリップを、その一部ずつに置き換える (分割 / 無音カット)。元のクリップは持っておき、Undo で戻す
class ClipPiecesAction : public juce::UndoableAction
{
public:
    // 始まりと終わりは元のクリップの先頭からの秒
    struct Piece { double start, end, fadeIn, fadeOut; };

    ClipPiecesAction(Lane* l, AudioClip* original, std::vector<Piece> piecesToKeep,
                     juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                     std::function<void()> onChangeCb, ClipSink deferClipsCb = {})
        : lane(l), whole(ClipState::of(original)), pieces(std::move(piecesToKeep)), uids(pieces.size(), 0),
          formatMgr(fmt), thumbCache(cache), onChange(std::move(onChangeCb)), deferClips(std::move(deferClipsCb)) {}

    bool perform() override
    {
        if (lane == nullptr || whole.uid == 0) return false;
        stored = takeClipByUid(*lane, whole.uid, &index);
        if (stored == nullptr) return false;
        whole.ara = stored->getAra();   // Redo では、元のクリップの今の ARA を引き継ぐ
        const size_t numBefore = lane->clips.size();
        for (size_t i = 0; i < pieces.size(); ++i)
        {
            if (pieces[i].end - pieces[i].start <= 0.001) continue;
            auto* c = cut(pieces[i]).addTo(*lane, formatMgr, thumbCache);
            c->adoptUid(uids[i]);       // Redo では前回と同じ番号にする
            uids[i] = c->getUid();
        }
        placePiecesAt(*lane, numBefore, index);
        if (onChange) onChange();
        return true;
    }

    bool undo() override
    {
        if (lane == nullptr) return false;
        // 作ったクリップは再生中の音声処理がまだ読んでいることがあるので、破棄は deferClips に任せる
        std::vector<std::unique_ptr<AudioClip>> removed;
        for (auto uid : uids)
            if (auto piece = takeClipByUid(*lane, uid)) removed.push_back(std::move(piece));
        if (stored != nullptr)
        {
            whole.restoreTo(stored.get());
            if (! removed.empty()) stored->setAra(removed.front()->getAra());   // ARA は Undo の対象外 = 今の状態を保つ
            insertClipAt(*lane, std::move(stored), index);
        }
        if (deferClips) deferClips(std::move(removed));
        if (onChange) onChange();
        return true;
    }

private:
    ClipState cut(const Piece& p) const
    {
        auto s = whole;
        if (p.start > 0.0) s.trimStart(p.start);
        const double length = p.end - p.start;
        if (p.end < whole.duration && ! s.gainPoints.empty())   // 音量の線も終わりで切る (終わりの高さに点を足す)
        {
            const float atEnd = AudioClip::envelopeDBAt(s.gainPoints, length);
            s.gainPoints.erase(std::remove_if(s.gainPoints.begin(), s.gainPoints.end(),
                                              [length](const GainPoint& g) { return g.time >= length; }), s.gainPoints.end());
            s.gainPoints.push_back({ length, atEnd });
        }
        s.duration = length;
        s.fadeIn   = p.fadeIn;
        s.fadeOut  = p.fadeOut;
        return s;
    }

    Lane*                          lane;
    ClipState                      whole;
    std::vector<Piece>             pieces;
    std::vector<juce::int64>       uids;            // pieces と同じ並び (0 = 作っていない)
    juce::AudioFormatManager&      formatMgr;
    juce::AudioThumbnailCache&     thumbCache;
    std::function<void()>          onChange;
    ClipSink                       deferClips;
    std::unique_ptr<AudioClip>     stored;
    size_t                         index { 0 };     // 並びの中の位置 (分けても前後関係を変えない)
};

// クリップ分割（Alt+Click = Mac は Option）。切り口には既定の短いフェード
class ClipSplitAction : public ClipPiecesAction
{
public:
    ClipSplitAction(Lane* l, AudioClip* original, double splitPos, juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                    std::function<void()> onChangeCb, ClipSink deferClipsCb = {})
        : ClipPiecesAction(l, original, halves(original, splitPos), fmt, cache, std::move(onChangeCb), std::move(deferClipsCb)) {}

private:
    static std::vector<Piece> halves(const AudioClip* c, double splitPos)
    {
        if (c == nullptr) return {};
        const double at = splitPos - c->getStartPosition(), edge = ClipState().fadeIn;
        return { { 0.0, at, c->getFadeInSecs(), edge }, { at, c->getDuration(), edge, c->getFadeOutSecs() } };
    }
};

// 無音区間カット（Strip Silence）: 残す区間だけのクリップに分ける。両端は元のフェード、間の切り口は fadeSecs
class StripSilenceAction : public ClipPiecesAction
{
public:
    struct Segment { double startInClip; double endInClip; };

    StripSilenceAction(Lane* l, AudioClip* original, const std::vector<Segment>& keep, double fadeSecs,
                       juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                       std::function<void()> onChangeCb, ClipSink deferClipsCb = {})
        : ClipPiecesAction(l, original, toPieces(original, keep, juce::jmax(0.0, fadeSecs)), fmt, cache,
                           std::move(onChangeCb), std::move(deferClipsCb)) {}

private:
    static std::vector<Piece> toPieces(const AudioClip* c, const std::vector<Segment>& keep, double edge)
    {
        std::vector<Piece> out;
        if (c != nullptr) for (auto& s : keep) out.push_back({ s.startInClip, s.endInClip, edge, edge });
        if (! out.empty()) { out.front().fadeIn = c->getFadeInSecs(); out.back().fadeOut = c->getFadeOutSecs(); }
        return out;
    }
};

// レーン全体のスナップショット (テイク差し込み等、複雑な操作の Undo に使用)
class LaneSnapshotAction : public juce::UndoableAction
{
public:
    LaneSnapshotAction(Lane* l,
                       std::vector<ClipState> beforeState,
                       std::vector<ClipState> afterState,
                       juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                       std::function<void()> onChangeCb,
                       ClipSink deferClipsCb = {})
        : lane(l),
          beforeSnap(std::move(beforeState)),
          afterSnap(std::move(afterState)),
          formatMgr(fmt), thumbCache(cache),
          onChange(std::move(onChangeCb)),
          deferClips(std::move(deferClipsCb)) {}

    bool perform() override { applySnap(afterSnap); return true; }
    bool undo()    override { applySnap(beforeSnap); return true; }

private:
    void applySnap(const std::vector<ClipState>& snap)
    {
        if (!lane) return;
        // ARA は Undo の対象外: 今のレーンで同じファイルのクリップが持つ ARA を保つ
        // (そのファイルのクリップが今は無い = 削除の取り消し等なら記録どおり)
        std::map<juce::String, ClipAra> currentAra;
        for (auto& c : lane->clips)
        {
            auto& slot = currentAra[c->getFile().getFullPathName()];
            if (! slot.isActive()) slot = c->getAra();
        }
        // UAF防止: clips を破棄すると再生中スナップショットの sourceClip がダングリングするため、
        // 即破棄せず deferClips で AudioEngine の遅延破棄へ所有権を渡す (参照中スナップショットが
        // 回収されるまで延命される)。deferClips が無い場合のみ即破棄 (フォールバック)。
        if (deferClips) deferClips(std::move(lane->clips));
        lane->clips.clear();
        for (auto& s : snap)
        {
            auto* c = s.addTo(*lane, formatMgr, thumbCache);
            c->adoptUid(s.uid);
            const auto it = currentAra.find(s.file.getFullPathName());
            if (it != currentAra.end()) c->setAra(it->second);
        }
        if (onChange) onChange();
    }

    Lane* lane;
    std::vector<ClipState> beforeSnap;
    std::vector<ClipState> afterSnap;
    juce::AudioFormatManager&  formatMgr;
    juce::AudioThumbnailCache& thumbCache;
    std::function<void()>      onChange;
    ClipSink                   deferClips;  // 取り除いたクリップを遅延破棄へ渡す (audio を止めない)
};

}  // namespace EditActions
