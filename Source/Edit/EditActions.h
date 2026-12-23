// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <map>
#include "../Tracks/AudioClip.h"
#include "../Tracks/Track.h"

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

// クリップ生成用のパラメータ（Add アクションで使用）
struct ClipParams
{
    juce::File   file;
    double       startPos   { 0.0 };
    double       duration   { 0.0 };
    double       fileOffset { 0.0 };
    double       fadeIn     { 0.010 };
    double       fadeOut    { 0.010 };
    float        gain       { 1.0f };
    juce::String name;
    juce::Colour colour     { juce::Colour(0xff3a6ea5) };
    // true の時だけ colour を明示色 (customColour) として焼き付ける。false (既定) は
    // トラック色追従のまま。旧実装は無条件に setColour していたため、トラック色追従の
    // クリップを移動/コピーすると getColour() の無意味な既定値 (青) が明示色として
    // 焼き付き「移動すると色が変わる」バグになっていた。ソースクリップから作る時は
    // 必ず customColour = src->hasCustomColour() を入れること
    bool         customColour { false };
    ClipStretch  stretch;   // ソースクリップから作る時は src->getStretch() を渡す (伸縮情報の継承)
    ClipAra     ara;
    // ソースクリップから作る時は copyCurvesFrom で渡す (渡さないとコピー/移動で音量カーブが消える)
    FadeCurve   fadeInCurve  { FadeCurve::Linear };
    FadeCurve   fadeOutCurve { FadeCurve::Linear };
    std::vector<GainPoint> gainPoints;

    // src の offset 秒目から始まるクリップとして、カーブ類を引き継ぐ
    void copyCurvesFrom(const AudioClip& src, double offset = 0.0)
    {
        fadeInCurve  = src.getFadeInCurve();
        fadeOutCurve = src.getFadeOutCurve();
        gainPoints   = AudioClip::trimmedEnvelope(src.getGainPoints(), offset);
    }
};

// クリップ全プロパティのスナップショット
// ARA (Melodyne 等) の有無は Undo の対象にしない (ユーザー決定 2026-12): 元に戻すで ARA が外れると
// プラグイン側の編集が消えたように見えて危険なため。同じ音声ファイルのクリップを復元するときは
// 今の ARA をそのまま保ち、ファイルが入れ替わる操作 (レンダー) だけ記録どおりに戻す。
inline ClipAra araForRestore(const ClipAra& recorded, const juce::File& recordedFile, const AudioClip* current)
{
    if (current != nullptr && (recordedFile == juce::File() || current->getFile() == recordedFile))
        return current->getAra();
    return recorded;
}

struct ClipState
{
    AudioClip* clip       { nullptr };
    juce::int64 uid       { 0 };
    juce::File file;          // タイムストレッチ / キー変更でファイルが差し替わるため保持
    ClipStretch stretch;
    ClipAra ara;
    double     startPos   { 0.0 };
    double     duration   { 0.0 };
    double     fileOffset { 0.0 };
    double     fadeIn     { 0.0 };
    double     fadeOut    { 0.0 };
    float      gain       { 1.0f };
    FadeCurve  fadeInCurve  { FadeCurve::Linear };
    FadeCurve  fadeOutCurve { FadeCurve::Linear };
    juce::String name;
    juce::Colour colour;
    bool         customColour { false };
    std::vector<GainPoint> gainPoints;

    void capture(AudioClip* c)
    {
        clip = c;
        if (!c) return;
        uid          = c->getUid();
        file         = c->getFile();
        stretch      = c->getStretch();
        ara      = c->getAra();
        startPos     = c->getStartPosition();
        duration     = c->getDuration();
        fileOffset   = c->getFileOffset();
        fadeIn       = c->getFadeInSecs();
        fadeOut      = c->getFadeOutSecs();
        gain         = c->getGain();
        fadeInCurve  = c->getFadeInCurve();
        fadeOutCurve = c->getFadeOutCurve();
        name         = c->getName();
        colour       = c->getColour();
        customColour = c->hasCustomColour();
        gainPoints   = c->getGainPoints();
    }

    void restore() const { restoreTo(clip); }

    void restoreTo(AudioClip* target) const
    {
        auto* clip = target;
        if (!clip) return;
        const auto araToSet = araForRestore(ara, file, clip);
        if (file != juce::File() && clip->getFile() != file)
        {
            clip->setFile(file);
            clip->invalidateWaveformCache();
            clip->refreshThumbnail();
        }
        clip->setStretch(stretch);
        clip->setAra(araToSet);
        clip->setStartPosition(startPos);
        clip->setDuration(duration);
        clip->setFileOffset(fileOffset);
        clip->setFadeInSecs(fadeIn);
        clip->setFadeOutSecs(fadeOut);
        clip->setGain(gain);
        clip->setFadeInCurve(fadeInCurve);
        clip->setFadeOutCurve(fadeOutCurve);
        if (name.isNotEmpty()) clip->setName(name);
        clip->restoreColour(colour, customColour);
        clip->getGainPointsRW() = gainPoints;
    }

    // 計算の端数 (1 サンプルの 1/100 未満) だけの差か。これだけの時は「変わっていない」とみなし、
    // 履歴に積まずに元の値へ戻す (kRounding を渡して判定する)
    static constexpr double kRounding = 2.0e-7;

    bool differsFrom(const ClipState& other, double tolerance = 0.0) const
    {
        auto timeDiffers = [tolerance](double a, double b) { return ! (std::abs(a - b) <= tolerance); };
        if (file         != other.file
         || stretch      != other.stretch
         || ara      != other.ara
         || timeDiffers(startPos,   other.startPos)
         || timeDiffers(duration,   other.duration)
         || timeDiffers(fileOffset, other.fileOffset)
         || timeDiffers(fadeIn,     other.fadeIn)
         || timeDiffers(fadeOut,    other.fadeOut)
         || gain         != other.gain
         || fadeInCurve  != other.fadeInCurve
         || fadeOutCurve != other.fadeOutCurve
         || customColour != other.customColour
         || (customColour && colour != other.colour)
         || name         != other.name) return true;
        if (gainPoints.size() != other.gainPoints.size()) return true;
        for (size_t i = 0; i < gainPoints.size(); ++i)
            if (timeDiffers(gainPoints[i].time, other.gainPoints[i].time)
             || gainPoints[i].dB   != other.gainPoints[i].dB) return true;
        return false;
    }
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
    ClipAddAction(Lane* l, ClipParams p,
                  juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                  std::function<void()> onChangeCb,
                  juce::int64 placeAfterUid = 0)   // 並びをこのクリップのすぐ後ろにする (0 = 最前面)
        : lane(l), params(std::move(p)),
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
            addedPtr = lane->addClip(params.file, params.startPos, params.duration,
                                      formatMgr, thumbCache);
            if (addedPtr)
            {
                addedUid = addedPtr->getUid();
                addedPtr->setFileOffset(params.fileOffset);
                addedPtr->setFadeInSecs(params.fadeIn);
                addedPtr->setFadeOutSecs(params.fadeOut);
                addedPtr->setGain(params.gain);
                if (params.name.isNotEmpty()) addedPtr->setName(params.name);
                // setColour は無条件で customColour 化するため、明示色の時だけ焼き付ける
                // (既定はトラック色追従のまま = 移動/コピーで色が変わらない)
                if (params.customColour) addedPtr->setColour(params.colour);
                addedPtr->setStretch(params.stretch);
                addedPtr->setAra(params.ara);
                addedPtr->setFadeInCurve(params.fadeInCurve);
                addedPtr->setFadeOutCurve(params.fadeOutCurve);
                addedPtr->getGainPointsRW() = params.gainPoints;
                placeLastAfter(*lane, afterUid);
            }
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
    ClipParams                  params;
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

// クリップ分割（Alt+Click = Mac は Option）
class ClipSplitAction : public juce::UndoableAction
{
public:
    ClipSplitAction(Lane* l, AudioClip* original, double splitPos,
                    juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                    std::function<void()> onChangeCb,
                    ClipSink deferClipsCb = {})
        : lane(l), splitSecs(splitPos),
          formatMgr(fmt), thumbCache(cache), onChange(std::move(onChangeCb)),
          deferClips(std::move(deferClipsCb))
    {
        if (original)
        {
            origState.capture(original);
            origFile          = original->getFile();
            origName          = original->getName();
            origColour        = original->getColour();
            origHasCustomCol  = original->hasCustomColour();
            origStretch       = original->getStretch();
            origAra       = original->getAra();
        }
    }

    bool perform() override
    {
        if (!lane || origState.uid == 0) return false;

        // 元クリップを lane から storedOriginal へ移動
        storedOriginal = takeClipByUid(*lane, origState.uid, &origIndex);
        if (!storedOriginal) return false;
        const size_t numBefore = lane->clips.size();
        origAra = storedOriginal->getAra();   // Redo では分割前のクリップの今の ARA を引き継ぐ

        const double cs = origState.startPos;
        const double ce = origState.startPos + origState.duration;
        const double splitTimeInClip = splitSecs - cs;
        const bool   hasEnv = !origState.gainPoints.empty();
        const float  dBAtSplit = hasEnv
                                 ? storedOriginal->getEnvelopeDBAt(splitTimeInClip)
                                 : 0.0f;

        // 左クリップ
        auto* leftPtr = lane->addClip(origFile, cs, splitSecs - cs, formatMgr, thumbCache);
        if (leftPtr)
        {
            leftPtr->adoptUid(leftUid);   // Redo では前回と同じ番号にする
            leftUid = leftPtr->getUid();
            leftPtr->setFileOffset(origState.fileOffset);
            leftPtr->setFadeInSecs(origState.fadeIn);
            leftPtr->setGain(origState.gain);
            leftPtr->setName(origName);
            // フェードカーブを継承 (継承しないと分割で Linear に戻ってしまう)
            leftPtr->setFadeInCurve(origState.fadeInCurve);
            leftPtr->setFadeOutCurve(origState.fadeOutCurve);
            // 元がカスタム色を持つ場合のみ引き継ぐ (トラック色追従を壊さないため)
            if (origHasCustomCol) leftPtr->setColour(origColour);
            leftPtr->setStretch(origStretch);
            leftPtr->setAra(origAra);

            // ゲインエンベロープを継承（境界に補間ポイントを追加）
            auto& leftPts = leftPtr->getGainPointsRW();
            for (auto& p : origState.gainPoints)
                if (p.time < splitTimeInClip) leftPts.push_back(p);
            if (hasEnv) leftPts.push_back({ splitTimeInClip, dBAtSplit });
        }
        // 右クリップ
        auto* rightPtr = lane->addClip(origFile, splitSecs, ce - splitSecs, formatMgr, thumbCache);
        if (rightPtr)
        {
            rightPtr->adoptUid(rightUid);
            rightUid = rightPtr->getUid();
            rightPtr->setFileOffset(origState.fileOffset + (splitSecs - cs));
            rightPtr->setFadeOutSecs(origState.fadeOut);
            rightPtr->setGain(origState.gain);
            rightPtr->setName(origName);
            // フェードカーブを継承 (継承しないと分割で Linear に戻ってしまう)
            rightPtr->setFadeInCurve(origState.fadeInCurve);
            rightPtr->setFadeOutCurve(origState.fadeOutCurve);
            if (origHasCustomCol) rightPtr->setColour(origColour);
            rightPtr->setStretch(origStretch);
            rightPtr->setAra(origAra);

            // 右クリップ: 境界のポイント（時刻 0）と分割時刻以降のポイントを時刻シフトしてコピー
            auto& rightPts = rightPtr->getGainPointsRW();
            if (hasEnv) rightPts.push_back({ 0.0, dBAtSplit });
            for (auto& p : origState.gainPoints)
                if (p.time > splitTimeInClip)
                    rightPts.push_back({ p.time - splitTimeInClip, p.dB });
        }

        placePiecesAt(*lane, numBefore, origIndex);
        if (onChange) onChange();
        return true;
    }

    bool undo() override
    {
        if (!lane) return false;

        // UAF防止: 分割クリップ(left/right)を即破棄すると再生中スナップショットの sourceClip が
        // ダングリングするため、deferClips で遅延破棄へ所有権を渡す (audio を止めずに済む)。
        // 元クリップへは分割後のクリップの今の ARA を戻す (ARA は Undo の対象外)
        ClipAra piecesAra = origAra;
        std::vector<std::unique_ptr<AudioClip>> removed;
        for (auto uid : { leftUid, rightUid })
            if (auto piece = takeClipByUid(*lane, uid))
            {
                if (removed.empty()) piecesAra = piece->getAra();
                removed.push_back(std::move(piece));
            }
        if (deferClips) deferClips(std::move(removed));

        // 元クリップを復活
        if (storedOriginal)
        {
            origState.clip = storedOriginal.get();
            origState.restore();
            storedOriginal->setAra(piecesAra);
            insertClipAt(*lane, std::move(storedOriginal), origIndex);
        }

        if (onChange) onChange();
        return true;
    }

private:
    Lane*                          lane;
    double                         splitSecs;
    juce::AudioFormatManager&      formatMgr;
    juce::AudioThumbnailCache&     thumbCache;
    std::function<void()>          onChange;

    ClipState                      origState;
    juce::File                     origFile;
    juce::String                   origName;
    juce::Colour                   origColour;
    bool                           origHasCustomCol { false };
    ClipStretch                    origStretch;   // 分割片も同じレンダー/元ファイル対応を保つ
    ClipAra                       origAra;

    std::unique_ptr<AudioClip>     storedOriginal;
    size_t                         origIndex { 0 };   // 並びの中の位置 (分割しても前後関係を変えない)
    juce::int64                    leftUid  { 0 };
    juce::int64                    rightUid { 0 };
    ClipSink                       deferClips;  // 取り除いたクリップを遅延破棄へ渡す (audio を止めない)
};

// 無音区間カット（Strip Silence）: 元クリップを「残すセグメント」群に分割
// keepSegments は元クリップ内秒数 [start, end]、startPosition は維持される
class StripSilenceAction : public juce::UndoableAction
{
public:
    struct Segment { double startInClip; double endInClip; };

    StripSilenceAction(Lane* l, AudioClip* original,
                       std::vector<Segment> segments, double fadeSecs,
                       juce::AudioFormatManager& fmt, juce::AudioThumbnailCache& cache,
                       std::function<void()> onChangeCb,
                       ClipSink deferClipsCb = {})
        : lane(l),
          keepSegments(std::move(segments)), fadeAtBoundarySecs(fadeSecs),
          formatMgr(fmt), thumbCache(cache),
          onChange(std::move(onChangeCb)),
          deferClips(std::move(deferClipsCb))
    {
        if (original)
        {
            origState.capture(original);
            origFile          = original->getFile();
            origName          = original->getName();
            origColour        = original->getColour();
            origHasCustomCol  = original->hasCustomColour();
            origStretch       = original->getStretch();
            origAra       = original->getAra();
        }
    }

    bool perform() override
    {
        if (!lane || origState.uid == 0) return false;

        // 元クリップを lane から storedOriginal へ移動
        storedOriginal = takeClipByUid(*lane, origState.uid, &origIndex);
        if (!storedOriginal) return false;
        const size_t numBefore = lane->clips.size();
        origAra = storedOriginal->getAra();   // Redo では元クリップの今の ARA を引き継ぐ

        createdUids.resize(keepSegments.size(), 0);
        const double cs        = origState.startPos;
        const double origFI    = origState.fadeIn;
        const double origFO    = origState.fadeOut;
        const double origDur   = origState.duration;
        const double boundary  = juce::jmax(0.0, fadeAtBoundarySecs);

        for (size_t i = 0; i < keepSegments.size(); ++i)
        {
            const auto& seg = keepSegments[i];
            const double segDur = seg.endInClip - seg.startInClip;
            if (segDur <= 0.001) continue;

            auto* nc = lane->addClip(origFile, cs + seg.startInClip, segDur,
                                      formatMgr, thumbCache);
            if (!nc) continue;
            nc->adoptUid(createdUids[i]);   // Redo では前回と同じ番号にする
            createdUids[i] = nc->getUid();
            nc->setFileOffset(origState.fileOffset + seg.startInClip);
            nc->setGain(origState.gain);
            nc->setName(origName);
            if (origHasCustomCol) nc->setColour(origColour);
            nc->setStretch(origStretch);
            nc->setAra(origAra);
            nc->setFadeInCurve(origState.fadeInCurve);
            nc->setFadeOutCurve(origState.fadeOutCurve);
            nc->getGainPointsRW() = AudioClip::trimmedEnvelope(origState.gainPoints, seg.startInClip);

            // フェード: 先頭/末尾セグメントは元のフェード値を継承、内側境界には短いフェードを当てる
            const bool isFirst = (i == 0);
            const bool isLast  = (i == keepSegments.size() - 1);
            const double fadeInSecs  = isFirst
                ? juce::jmin(origFI, segDur * 0.5)
                : juce::jmin(boundary, segDur * 0.5);
            const double fadeOutSecs = isLast
                ? juce::jmin(origFO, segDur * 0.5)
                : juce::jmin(boundary, segDur * 0.5);
            nc->setFadeInSecs(fadeInSecs);
            nc->setFadeOutSecs(fadeOutSecs);
        }

        placePiecesAt(*lane, numBefore, origIndex);
        if (onChange) onChange();
        juce::ignoreUnused(origDur);
        return true;
    }

    bool undo() override
    {
        if (!lane) return false;

        // UAF防止: 生成クリップを即破棄すると再生中スナップショットの sourceClip がダングリング
        // するため、deferClips で遅延破棄へ所有権を渡す (audio を止めずに済む)。
        // 元クリップへは生成クリップの今の ARA を戻す (ARA は Undo の対象外)
        ClipAra piecesAra = origAra;
        std::vector<std::unique_ptr<AudioClip>> removed;
        for (auto uid : createdUids)
            if (auto piece = takeClipByUid(*lane, uid))
            {
                if (removed.empty()) piecesAra = piece->getAra();
                removed.push_back(std::move(piece));
            }
        if (deferClips) deferClips(std::move(removed));

        // 元クリップを復活
        if (storedOriginal)
        {
            origState.clip = storedOriginal.get();
            origState.restore();
            storedOriginal->setAra(piecesAra);
            insertClipAt(*lane, std::move(storedOriginal), origIndex);
        }

        if (onChange) onChange();
        return true;
    }

private:
    Lane*                          lane;
    std::vector<Segment>           keepSegments;
    double                         fadeAtBoundarySecs;
    juce::AudioFormatManager&      formatMgr;
    juce::AudioThumbnailCache&     thumbCache;
    std::function<void()>          onChange;

    ClipState                      origState;
    juce::File                     origFile;
    juce::String                   origName;
    juce::Colour                   origColour;
    bool                           origHasCustomCol { false };
    ClipStretch                    origStretch;   // 分割片も同じレンダー/元ファイル対応を保つ
    ClipAra                       origAra;

    std::unique_ptr<AudioClip>     storedOriginal;
    size_t                         origIndex { 0 };   // 並びの中の位置 (分割しても前後関係を変えない)
    std::vector<juce::int64>       createdUids;   // keepSegments と同じ並び (0 = 未生成)
    ClipSink                       deferClips;  // 取り除いたクリップを遅延破棄へ渡す (audio を止めない)
};

// レーン全体のスナップショット (テイク差し込み等、複雑な操作の Undo に使用)
class LaneSnapshotAction : public juce::UndoableAction
{
public:
    struct ClipSnap
    {
        juce::int64  uid { 0 };   // 作り直しても同じクリップとして扱うための番号
        juce::File   file;
        double       startPos { 0.0 };
        double       duration { 0.0 };
        double       fileOffset { 0.0 };
        double       fadeIn { 0.0 };
        double       fadeOut { 0.0 };
        float        gain { 1.0f };
        juce::String name;
        juce::Colour colour { juce::Colour(0xff3a6ea5) };
        bool         hasCustomColour { false };
        FadeCurve    fadeInCurve  { FadeCurve::Linear };
        FadeCurve    fadeOutCurve { FadeCurve::Linear };
        std::vector<GainPoint> gainPoints;
        ClipStretch  stretch;
        ClipAra     ara;

        static ClipSnap capture(AudioClip* c)
        {
            ClipSnap s;
            s.uid             = c->getUid();
            s.file            = c->getFile();
            s.startPos        = c->getStartPosition();
            s.duration        = c->getDuration();
            s.fileOffset      = c->getFileOffset();
            s.fadeIn          = c->getFadeInSecs();
            s.fadeOut         = c->getFadeOutSecs();
            s.gain            = c->getGain();
            s.name            = c->getName();
            s.colour          = c->getColour();
            s.hasCustomColour = c->hasCustomColour();
            s.fadeInCurve     = c->getFadeInCurve();
            s.fadeOutCurve    = c->getFadeOutCurve();
            s.gainPoints      = c->getGainPoints();  // クリップゲインエンベロープも保存 (テイク採用で消えるのを防ぐ)
            s.stretch         = c->getStretch();
            s.ara         = c->getAra();
            return s;
        }
    };

    LaneSnapshotAction(Lane* l,
                       std::vector<ClipSnap> beforeState,
                       std::vector<ClipSnap> afterState,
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
    void applySnap(const std::vector<ClipSnap>& snap)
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
            auto* c = lane->addClip(s.file, s.startPos, s.duration, formatMgr, thumbCache);
            if (!c) continue;
            c->adoptUid(s.uid);
            c->setFileOffset(s.fileOffset);
            c->setGain(s.gain);
            if (s.name.isNotEmpty()) c->setName(s.name);
            if (s.hasCustomColour) c->setColour(s.colour);
            c->setFadeInCurve(s.fadeInCurve);
            c->setFadeOutCurve(s.fadeOutCurve);
            c->setFadeInSecs(s.fadeIn);
            c->setFadeOutSecs(s.fadeOut);
            c->getGainPointsRW() = s.gainPoints;  // ゲインエンベロープを復元
            c->setStretch(s.stretch);
            const auto it = currentAra.find(s.file.getFullPathName());
            c->setAra(it != currentAra.end() ? it->second : s.ara);
        }
        if (onChange) onChange();
    }

    Lane* lane;
    std::vector<ClipSnap> beforeSnap;
    std::vector<ClipSnap> afterSnap;
    juce::AudioFormatManager&  formatMgr;
    juce::AudioThumbnailCache& thumbCache;
    std::function<void()>      onChange;
    ClipSink                   deferClips;  // 取り除いたクリップを遅延破棄へ渡す (audio を止めない)
};

// ───────────────────────── MIDI クリップ ─────────────────────────
// MIDI クリップは AudioClip と違い、再生スナップショット (AudioEngine::preparePlayback) が
// MidiClip* ではなくイベント列を「値コピー」して保持するため、編集で MidiClip を破棄/作成しても
// audio thread の dangling は起きない (onChange = editChangeCb で再構築すれば良い)。よって
// 遅延破棄 (deferClips) は不要。開いているピアノロールだけ willRemove で閉じる。

// MIDI クリップの移動 / リサイズ (start / duration の変更。クリップ実体は作り直さないので
// 開いているピアノロールも保持される)
class MidiClipPropertyAction : public juce::UndoableAction
{
public:
    MidiClipPropertyAction(MidiClip* c,
                           double oldStart, double oldDur,
                           double newStart, double newDur,
                           std::function<void()> onChangeCb)
        : clip(c), oStart(oldStart), oDur(oldDur),
          nStart(newStart), nDur(newDur), onChange(std::move(onChangeCb)) {}

    bool perform() override { return apply(nStart, nDur); }
    bool undo()    override { return apply(oStart, oDur); }

private:
    bool apply(double s, double d)
    {
        if (clip == nullptr) return false;
        clip->setStartPosition(s);
        clip->setDuration(d);
        if (onChange) onChange();
        return true;
    }
    MidiClip* clip;
    double oStart, oDur, nStart, nDur;
    std::function<void()> onChange;
};

// MIDI クリップの差し替え (分割 / 削除 / 作成)。既存クリップ群 (toRemove) を取り除き、
// 新規クリップ群 (toAdd) を生成する。取り除いたクリップは同一インスタンスで undo 復活させ、
// 触らないクリップは識別子を保ったまま残す (= そのピアノロールは閉じない)。
class MidiClipReplaceAction : public juce::UndoableAction
{
public:
    struct NewMidiClip
    {
        double       startPos { 0.0 };
        double       duration { 0.0 };
        juce::String name;
        juce::Colour colour  { juce::Colour(0xff7a5aa5) };
        int          channel { 0 };
        juce::MidiMessageSequence sequence;
    };

    MidiClipReplaceAction(Track* tr,
                          std::vector<MidiClip*>   toRemove,
                          std::vector<NewMidiClip> toAdd,
                          std::function<void()>          onChangeCb,
                          std::function<void(MidiClip*)> willRemoveCb = {})
        : track(tr), removePtrs(std::move(toRemove)), addParams(std::move(toAdd)),
          onChange(std::move(onChangeCb)), willRemove(std::move(willRemoveCb)) {}

    bool perform() override
    {
        if (track == nullptr) return false;
        // 既存クリップを取り除く (ピアノロールを閉じてから所有権を退避)
        removedStored.clear();
        removedIndex.clear();
        for (auto* c : removePtrs)
        {
            if (willRemove) willRemove(c);
            const int idx = track->indexOfMidiClip(c);
            if (auto p = track->extractMidiClip(c))
            {
                removedStored.push_back(std::move(p));
                removedIndex.push_back(idx);
            }
        }
        // 追加クリップ: 初回はパラメータから生成、redo 以降は同一インスタンスを戻す。
        // インスタンスを作り直さないのは、移動/リサイズの MidiClipPropertyAction が
        // この追加クリップの生ポインタを掴んでいる場合に、undo/redo を跨いでも
        // ダングリングしないようにするため (= use-after-free 回避。AudioClip の
        // ClipAddAction が stored unique_ptr で同一インスタンスを保つのと同じ方針)。
        addedPtrs.clear();
        if (! created)
        {
            for (const auto& np : addParams)
            {
                auto* c = track->addMidiClip(np.startPos, np.duration);
                if (c == nullptr) continue;
                c->setName(np.name);
                c->setColour(np.colour);
                c->setChannel(np.channel);
                c->getSequence() = np.sequence;
                addedPtrs.push_back(c);
            }
            created = true;
        }
        else
        {
            for (auto& p : addedStored)
            {
                addedPtrs.push_back(p.get());
                track->insertMidiClip(std::move(p));
            }
            addedStored.clear();
        }
        if (onChange) onChange();
        return true;
    }

    bool undo() override
    {
        if (track == nullptr) return false;
        // 追加したクリップを退避 (破棄せず保持 = redo で同一インスタンスを戻す)
        addedStored.clear();
        for (auto* c : addedPtrs)
        {
            if (willRemove) willRemove(c);
            if (auto p = track->extractMidiClip(c))
                addedStored.push_back(std::move(p));
        }
        addedPtrs.clear();
        // 退避した元クリップを同一インスタンスで復活し、次回 redo 用にポインタを再特定
        // (取り出した時と逆の順に戻して、重なりの前後も元のままにする)
        removePtrs.clear();
        for (auto& p : removedStored) removePtrs.push_back(p.get());
        for (size_t i = removedStored.size(); i-- > 0;)
            track->insertMidiClip(std::move(removedStored[i]), removedIndex[i]);
        removedStored.clear();
        if (onChange) onChange();
        return true;
    }

private:
    Track*                   track;
    std::vector<MidiClip*>   removePtrs;   // 取り除く既存クリップ (undo で再特定される)
    std::vector<NewMidiClip> addParams;    // 追加するクリップの内容 (初回生成のみ)
    bool                     created { false };  // 追加クリップを一度生成済みか
    std::function<void()>          onChange;
    std::function<void(MidiClip*)> willRemove;

    std::vector<std::unique_ptr<MidiClip>> removedStored;  // 取り除いた元クリップ (undo 復活用)
    std::vector<int>                       removedIndex;   // 取り除いた時の並び順
    std::vector<std::unique_ptr<MidiClip>> addedStored;    // undo 中に退避した追加クリップ (redo 復活用)
    std::vector<MidiClip*>                 addedPtrs;      // 追加したクリップ (現在 track にある間)
};

// MIDI クリップのシーケンス内容だけを差し替える (タイムラインのクォンタイズ等)。
// クリップのインスタンスは保つので、開いているピアノロールは onApplied → reload で追従する。
// MidiClip* の生存は履歴中のインスタンス保存系アクション (MidiClipReplaceAction が
// extract/insert で同一インスタンスを保つ) が保証する — ピアノロールの MidiNotesAction が
// MidiClip& を保持するのと同じ前提。
class MidiSequenceAction : public juce::UndoableAction
{
public:
    MidiSequenceAction(MidiClip* c,
                       juce::MidiMessageSequence before,
                       juce::MidiMessageSequence after,
                       std::function<void(MidiClip*)> onAppliedCb)
        : clip(c), beforeSeq(std::move(before)), afterSeq(std::move(after)),
          onApplied(std::move(onAppliedCb)) {}

    bool perform() override { return apply(afterSeq); }
    bool undo()    override { return apply(beforeSeq); }

private:
    bool apply(const juce::MidiMessageSequence& src)
    {
        if (clip == nullptr) return false;
        auto& dst = clip->getSequence();
        dst.clear();
        dst.addSequence(src, 0.0);
        dst.updateMatchedPairs();
        if (onApplied) onApplied(clip);
        return true;
    }

    MidiClip* clip;
    juce::MidiMessageSequence beforeSeq, afterSeq;
    std::function<void(MidiClip*)> onApplied;
};

}  // namespace EditActions
