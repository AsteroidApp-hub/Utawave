// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// テイクの採用 (テイクの行から、選んだ範囲を一番上の行へ移す)。
// 流れは promoteRangeToLane0 の 4 段だけ: 場所を空ける → テイクを置く → 古いフェードを直す → つなぎ目を作る

#include "TimelineView.h"
#include "../Edit/ClipInsertGeometry.h"
#include <algorithm>
#include <set>

namespace
{
// 1 回の採用。[t1, t2] = 採用する範囲、xf = つなぎ目のクロスフェードの長さ
struct TakeInsert
{
    Track& track;
    Lane&  lane;     // 採用先 (一番上の行)
    double t1, t2, xf;
    // 置き換えられて消えるクリップ。再生中の音声処理がまだ読んでいるので、ここでは破棄しない
    std::vector<std::unique_ptr<AudioClip>> removed {};
    std::set<AudioClip*> added {};

    // ── 1. 場所を空ける。つなぎ目で重ねる分 (xf) は残して切る ──
    void makeRoom()
    {
        const auto   crossfades = CrossfadeKeeper::find(lane);
        const double from = t1 + xf, to = t2 - xf;
        auto& clips = lane.clips;
        for (size_t i = 0; i < clips.size();)
        {
            auto& c = *clips[i];
            const double start = c.getStartPosition(), end = c.getEndPosition();
            const bool   leftStays  = start < from - 0.001, rightStays = end > to + 0.001;
            const bool   untouched  = end <= from + 0.001 || start >= to - 0.001;

            if (replacedBefore(start, end) || (! untouched && ! leftStays && ! rightStays))
            {
                removed.push_back(std::move(clips[i]));
                clips.erase(clips.begin() + (std::ptrdiff_t) i);
                continue;
            }
            if (! untouched)
            {
                if (leftStays && rightStays)   // 元のクリップのすぐ後ろに入れる (重なった所の前後関係を変えない)
                {
                    clips.insert(clips.begin() + (std::ptrdiff_t) i + 1, rightPart(c, to));
                    ++i;
                }
                if (leftStays) cutEnd(c, from);
                else           cutStart(c, to);
            }
            ++i;
        }
        CrossfadeKeeper::shorten(lane, crossfades, [](AudioClip*) {}, [](AudioClip*) { return false; });
    }

    // ── 2. テイクを置く ──
    void place(const std::vector<AudioClip*>& takes)
    {
        for (auto* take : takes)
        {
            const double start = take->getStartPosition();
            const double from  = juce::jmax(t1, start), to = juce::jmin(t2, take->getEndPosition());
            if (to <= from + 0.001) continue;
            auto* c = lane.addClip(take->getFile(), from, to - from, track.getFormatManager(), track.getThumbnailCache());
            if (c == nullptr) continue;
            c->setFileOffset(take->getFileOffset() + (from - start));
            copyLook(*take, *c);
            c->getGainPointsRW() = AudioClip::trimmedEnvelope(take->getGainPoints(), from - start);
            // クリック防止だけ。隣と重なる端は joinEdges がクロスフェードにする
            c->setFadeInSecs(0.005);
            c->setFadeOutSecs(0.005);
            added.insert(c);
        }
    }

    // ── 3. 切ったことで重なりより長くなったフェードを、重なりの長さまで縮める ──
    // 隣と重なっていない端 (意図して付けたフェード) と、範囲に掛からないクリップは触らない
    void shortenOldFades()
    {
        for (auto& a : lane.clips)
        {
            const double start = a->getStartPosition(), end = a->getEndPosition();
            if (end <= t1 + 0.001 || start >= t2 - 0.001) continue;
            double left = 0.0, right = 0.0;
            for (auto& b : lane.clips)
            {
                const double bStart = b->getStartPosition(), bEnd = b->getEndPosition();
                if (bStart < start && bEnd > start) left  = juce::jmax(left,  bEnd - start);
                if (bStart < end   && bEnd > end)   right = juce::jmax(right, end - bStart);
            }
            if (left  > 0.001 && a->getFadeInSecs()  > left  + 0.001) a->setFadeInSecs(left);
            if (right > 0.001 && a->getFadeOutSecs() > right + 0.001) a->setFadeOutSecs(right);
        }
    }

    // ── 4. 置いたテイクの両端をクロスフェードでつなぐ ──
    // 隣り合う 2 つの間 (左の終わりと右の始まり) しか動かさないので、隣のつなぎ目には影響しない
    void joinEdges()
    {
        std::vector<AudioClip*> sorted;
        for (auto& c : lane.clips) sorted.push_back(c.get());
        std::sort(sorted.begin(), sorted.end(),
                  [](AudioClip* a, AudioClip* b) { return a->getStartPosition() < b->getStartPosition(); });
        for (size_t i = 0; i + 1 < sorted.size(); ++i)
        {
            auto *left = sorted[i], *right = sorted[i + 1];
            if (added.count(left) + added.count(right) == 0) continue;
            if (right->getEndPosition() <= left->getEndPosition()) continue;                 // 中に収まる所は境目ではない
            if (left->getEndPosition() - right->getStartPosition() < -0.005) continue;       // わざと空けた間
            join(*left, *right);
        }
    }

private:
    // 前に採用したテイクは、つなぎ目の分だけ範囲からはみ出している。切ると両端に小さな切れ端が残り、
    // 新しいテイクが本来の隣ではなく切れ端とつながってしまうので、丸ごと置き換える
    bool replacedBefore(double start, double end) const
    {
        return end > t1 + 0.001 && start < t2 - 0.001
            && start >= t1 - xf - 0.001 && end <= t2 + xf + 0.001;
    }
    double shortFade(const AudioClip& c) const { return juce::jmin(xf, c.getDuration() * 0.5); }

    void cutEnd(AudioClip& c, double end) const
    {
        c.setDuration(end - c.getStartPosition());
        c.setFadeOutSecs(shortFade(c));
    }
    void cutStart(AudioClip& c, double start) const
    {
        const double by = start - c.getStartPosition(), end = c.getEndPosition();
        c.setStartPosition(start);
        c.setDuration(end - start);
        c.setFileOffset(c.getFileOffset() + by);
        c.getGainPointsRW() = AudioClip::trimmedEnvelope(c.getGainPoints(), by);
        c.setFadeInSecs(shortFade(c));
    }
    std::unique_ptr<AudioClip> rightPart(const AudioClip& c, double start) const
    {
        const double by = start - c.getStartPosition();
        auto part = std::make_unique<AudioClip>(c.getFile(), start, c.getEndPosition() - start,
                                                track.getFormatManager(), track.getThumbnailCache());
        part->setFileOffset(c.getFileOffset() + by);
        copyLook(c, *part);
        part->setFadeInSecs(shortFade(*part));
        part->setFadeOutCurve(c.getFadeOutCurve());
        part->setFadeOutSecs(c.getFadeOutSecs());
        part->getGainPointsRW() = AudioClip::trimmedEnvelope(c.getGainPoints(), by);
        return part;
    }
    // 位置とフェード以外で引き継ぐもの。色は、自分で付けた時だけ (付けていなければトラックの色に従う)
    static void copyLook(const AudioClip& from, AudioClip& to)
    {
        to.setGain(from.getGain());
        to.setName(from.getName());
        if (from.hasCustomColour()) to.setColour(from.getColour());
        to.setStretch(from.getStretch());
        to.setAra(from.getAra());
    }

    static double secondsAfterEnd(AudioClip& c)   // 終わりより後ろに、ファイルの音がどれだけ残っているか
    {
        auto* r = c.getOrCreateReader();
        const double length = r != nullptr && r->sampleRate > 0.0 ? (double) r->lengthInSamples / r->sampleRate
                                                                  : c.getThumbnail().getTotalLength();
        return juce::jmax(0.0, length - (c.getFileOffset() + c.getDuration()));
    }
    // 重なりが xf に足りなければ、左右から半分ずつ伸ばす。片方のファイルに余りが無ければ、もう片方で補う
    void widenOverlap(AudioClip& left, AudioClip& right) const
    {
        const double overlap = left.getEndPosition() - right.getStartPosition();
        if (overlap >= xf - 0.001) return;
        const double need = xf - overlap, spareLeft = secondsAfterEnd(left), spareRight = juce::jmax(0.0, right.getFileOffset());
        double byLeft = juce::jmin(spareLeft, need * 0.5), byRight = juce::jmin(spareRight, need * 0.5);
        if (byLeft  < need * 0.5) byRight = juce::jmin(spareRight, need - byLeft);
        if (byRight < need * 0.5) byLeft  = juce::jmin(spareLeft,  need - byRight);
        if (byLeft > 0.0) left.setDuration(left.getDuration() + byLeft);
        if (byRight > 0.0)
        {
            right.setStartPosition(right.getStartPosition() - byRight);
            right.setFileOffset(right.getFileOffset() - byRight);
            right.getGainPointsRW() = AudioClip::trimmedEnvelope(right.getGainPoints(), -byRight);
            right.setDuration(right.getDuration() + byRight);
        }
    }
    void join(AudioClip& left, AudioClip& right) const
    {
        // 同じ録音の続きなら、直線のクロスフェードは元の音と完全に同じになる (同じ音を足して 1 倍)
        const bool sameAudio = AudioClip::isSameContinuousAudio(left, right);
        widenOverlap(left, right);
        const double overlap = left.getEndPosition() - right.getStartPosition();
        double fade = sameAudio ? 0.0 : 0.005;   // 重ねられない時: 同じ録音の続きはそのまま、違う音は短いフェード
        if (overlap > 0.001)
        {
            fade = juce::jmin(overlap, left.getDuration() * 0.5, right.getDuration() * 0.5);
            if (sameAudio) { left.setFadeOutCurve(FadeCurve::Linear); right.setFadeInCurve(FadeCurve::Linear); }
        }
        left.setFadeOutSecs(fade);   // 必ず両側に同じ長さ
        right.setFadeInSecs(fade);
    }
};
}

bool TimelineView::copySelectionRangeToRecLane()
{
    pruneStaleClipSelections();   // 選択クリップの track/lane を今の位置で引き直す
    Track* track = nullptr;
    Lane*  srcLane = nullptr;
    double t1 = 0.0, t2 = 0.0;

    // ① 範囲選択 + フォーカスレーンがあればそれを使用
    if (hasSelectionRange()
        && selectionFocusTrackIdx >= 0
        && selectionFocusLaneIdx > 0
        && selectionFocusTrackIdx < trackManager.getTrackCount())
    {
        track = trackManager.getTrack(selectionFocusTrackIdx);
        if (track) srcLane = track->getLane(selectionFocusLaneIdx);
        t1 = loopStartTV;
        t2 = loopEndTV;
    }
    // ② 範囲が無い場合: 選択中クリップ（テイクレーン上）の全範囲を使用
    else if (selectedClip.valid()
             && selectedClip.laneIdx > 0
             && selectedClip.track != nullptr
             && clipStillExists(selectedClip.clip))   // deref 前に生存確認 (UAF 防止)
    {
        track   = selectedClip.track;
        srcLane = selectedClip.lane;
        t1      = selectedClip.clip->getStartPosition();
        t2      = selectedClip.clip->getEndPosition();
    }
    else
    {
        return false;
    }

    return promoteRangeToLane0(track, srcLane, t1, t2);
}

// テイクの行の [t1, t2] を一番上の行へ採用する。Shift+↑ / ↑ ボタン / 右クリック / スワイプで共通
bool TimelineView::promoteRangeToLane0(Track* track, Lane* srcLane, double t1, double t2)
{
    auto* dstLane = track != nullptr ? track->getLane(0) : nullptr;
    if (srcLane == nullptr || dstLane == nullptr || t2 <= t1 + 0.001) return false;

    std::vector<AudioClip*> takes;
    std::vector<std::pair<double, double>> spans;
    for (auto& c : srcLane->clips)
        if (c->getStartPosition() < t2 - 0.001 && c->getEndPosition() > t1 + 0.001)
        {
            takes.push_back(c.get());
            spans.push_back({ c->getStartPosition(), c->getEndPosition() });
        }
    if (takes.empty()) return false;
    // 範囲がテイクより広い時は、テイクのある所までに狭める。範囲のまま消すと、
    // テイクの無い部分の元の歌まで消えて無音になる
    ClipInsertGeometry::clampToSpans(t1, t2, spans);
    if (t2 <= t1 + 0.001) return false;

    using LaneSnapshot = EditActions::LaneSnapshotAction;
    auto snapshot = [dstLane]
    {
        std::vector<LaneSnapshot::ClipSnap> s;
        for (auto& c : dstLane->clips) s.push_back(LaneSnapshot::ClipSnap::capture(c.get()));
        return s;
    };
    auto before = snapshot();

    TakeInsert insert { *track, *dstLane, t1, t2, kMinCrossfadeSecs };
    insert.makeRoom();
    insert.place(takes);
    insert.shortenOldFades();
    insert.joinEdges();

    if (editBeforeChangeCb && ! insert.removed.empty()) editBeforeChangeCb(std::move(insert.removed));
    if (undoManager)
    {
        undoManager->beginNewTransaction("Use take");
        undoManager->perform(new LaneSnapshot(dstLane, std::move(before), snapshot(),
                                              track->getFormatManager(), track->getThumbnailCache(),
                                              editChangeCb, editBeforeChangeCb));
    }
    else if (editChangeCb) editChangeCb();
    refresh();
    repaint();
    return true;
}

bool TimelineView::canPromoteTakeLane(int trackIdx, int laneIdx) const
{
    if (laneIdx <= 0) return false;   // Lane 0 は採用先なので対象外
    if (trackIdx < 0 || trackIdx >= trackManager.getTrackCount()) return false;
    auto* track = trackManager.getTrack(trackIdx);
    if (!track) return false;
    auto* lane = track->getLane(laneIdx);
    if (!lane) return false;

    // ① 範囲選択あり: 範囲が「このトラック」を対象にしていて (別トラック上の範囲選択には
    //    反応しない)、そのレーンに範囲と重なるクリップがあれば採用可能
    if (selectionRangeCoversTrack(trackIdx))
    {
        for (auto& cp : lane->clips)
            if (cp->getStartPosition() < loopEndTV - 0.001
                && cp->getEndPosition()   > loopStartTV + 0.001)
                return true;
    }
    // ② クリップ選択中: 選択クリップがこのトラック・このテイクレーン上なら採用可能
    //    (生ポインタ比較のみ。deref しないので dangling でも安全)
    if (selectedClip.valid()
        && selectedClip.track   == track
        && selectedClip.laneIdx == laneIdx)
        return true;

    return false;
}

bool TimelineView::promoteTakeLane(int trackIdx, int laneIdx)
{
    if (laneIdx <= 0) return false;
    if (trackIdx < 0 || trackIdx >= trackManager.getTrackCount()) return false;
    auto* track = trackManager.getTrack(trackIdx);
    if (!track) return false;
    auto* srcLane = track->getLane(laneIdx);
    if (!srcLane) return false;

    double t1 = 0.0, t2 = 0.0;
    // 範囲選択が最優先 (ただしこのトラックを対象にしている時のみ。別トラック上の
    // 範囲選択は無視する = canPromoteTakeLane の活性条件と一致)。
    // 無ければ選択中クリップ全体を当てこむ。
    if (selectionRangeCoversTrack(trackIdx))
    {
        t1 = loopStartTV;
        t2 = loopEndTV;
    }
    else if (selectedClip.valid()
             && selectedClip.track   == track
             && selectedClip.laneIdx == laneIdx
             && clipStillExists(selectedClip.clip))   // UAF ガード (deref 前に生存確認)
    {
        t1 = selectedClip.clip->getStartPosition();
        t2 = selectedClip.clip->getEndPosition();
    }
    else
        return false;

    return promoteRangeToLane0(track, srcLane, t1, t2);
}
