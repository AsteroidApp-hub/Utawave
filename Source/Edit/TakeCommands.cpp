// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 採用の流れは promote の 4 段だけ: 場所を空ける → テイクを置く → 古いフェードを直す → つなぎ目を作る

#include "TakeCommands.h"
#include "ClipInsertGeometry.h"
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
            auto part = ClipState::of(take);
            part.trimStart(from - start);
            part.duration    = to - from;
            part.fadeIn      = part.fadeOut      = 0.005;   // クリック防止だけ。隣と重なる端は joinEdges がクロスフェードにする
            part.fadeInCurve = part.fadeOutCurve = FadeCurve::Linear;
            added.insert(part.addTo(lane, track.getFormatManager(), track.getThumbnailCache()));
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
        c.trimStart(start - c.getStartPosition());
        c.setFadeInSecs(shortFade(c));
    }
    std::unique_ptr<AudioClip> rightPart(AudioClip& c, double start) const
    {
        auto part = ClipState::of(&c);
        part.trimStart(start - part.startPos);
        part.fadeIn      = juce::jmin(xf, part.duration * 0.5);
        part.fadeInCurve = FadeCurve::Linear;
        return part.make(track.getFormatManager(), track.getThumbnailCache());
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
        if (byRight > 0.0) right.trimStart(-byRight);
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

bool TakeCommands::promote(EditSession& s, Track* track, Lane* take, double from, double to)
{
    auto* lane = track != nullptr ? track->getLane(0) : nullptr;
    if (take == nullptr || lane == nullptr || to <= from + 0.001) return false;

    std::vector<AudioClip*> takes;
    std::vector<std::pair<double, double>> spans;
    for (auto& c : take->clips)
        if (c->getStartPosition() < to - 0.001 && c->getEndPosition() > from + 0.001)
        {
            takes.push_back(c.get());
            spans.push_back({ c->getStartPosition(), c->getEndPosition() });
        }
    if (takes.empty()) return false;
    // 範囲がテイクより広い時は、テイクのある所までに狭める。範囲のまま消すと、
    // テイクの無い部分の元の歌まで消えて無音になる
    ClipInsertGeometry::clampToSpans(from, to, spans);
    if (to <= from + 0.001) return false;

    auto before = ClipState::allOf(lane);
    TakeInsert insert { *track, *lane, from, to, ClipEditor::kMinCrossfadeSecs };
    insert.makeRoom();
    insert.place(takes);
    insert.shortenOldFades();
    insert.joinEdges();

    if (s.edit.discard && ! insert.removed.empty()) s.edit.discard(std::move(insert.removed));
    s.edit.begin("Use take");
    s.edit.recordLane(*track, *lane, std::move(before));
    return true;
}

bool TakeCommands::promoteFocused(EditSession& s)
{
    s.selection.refresh();
    const auto& row = s.range.row();
    if (auto* track = s.tracks.getTrack(row.track); track != nullptr && row.lane > 0 && s.range.exists())
        return promote(s, track, track->getLane(row.lane), s.range.start, s.range.end);
    if (const auto& r = s.selection.primary; r.valid() && r.laneIdx > 0)
        return promote(s, r.track, r.lane, r.clip->getStartPosition(), r.clip->getEndPosition());
    return false;
}

namespace
{
Lane* takeLane(const EditSession& s, int trackIdx, int laneIdx)   // 採用元にできる行 (一番上の行は採用先なので除く)
{
    auto* track = laneIdx > 0 ? s.tracks.getTrack(trackIdx) : nullptr;
    return track != nullptr ? track->getLane(laneIdx) : nullptr;
}

// 番地だけを比べるので、もう消えたクリップを選んだままでも安全
bool selectedOn(const EditSession& s, int trackIdx, int laneIdx)
{
    const auto& r = s.selection.primary;
    return r.valid() && r.track == s.tracks.getTrack(trackIdx) && r.laneIdx == laneIdx;
}
}

bool TakeCommands::canPromoteLane(const EditSession& s, int trackIdx, int laneIdx)
{
    const auto* lane = takeLane(s, trackIdx, laneIdx);
    if (lane == nullptr) return false;
    // 別のトラックの範囲選択には反応しない
    if (s.range.coversTrack(trackIdx)
        && std::any_of(lane->clips.begin(), lane->clips.end(), [&s](auto& c)
           { return c->getStartPosition() < s.range.end - 0.001 && c->getEndPosition() > s.range.start + 0.001; }))
        return true;
    return selectedOn(s, trackIdx, laneIdx);
}

bool TakeCommands::promoteLane(EditSession& s, int trackIdx, int laneIdx)
{
    auto* lane = takeLane(s, trackIdx, laneIdx);
    if (lane == nullptr) return false;
    auto* track = s.tracks.getTrack(trackIdx);
    if (s.range.coversTrack(trackIdx)) return promote(s, track, lane, s.range.start, s.range.end);
    if (! selectedOn(s, trackIdx, laneIdx)) return false;
    const auto now = ClipLookup::locate(s.tracks, s.selection.primary.clip);
    return now.valid() && promote(s, track, lane, now.clip->getStartPosition(), now.clip->getEndPosition());
}

bool TakeCommands::moveFocus(EditSession& s, int delta)
{
    if (s.range.exists()) return s.range.moveRow(delta);

    s.selection.refresh();
    const auto picked = s.selection.clips();
    if (picked.empty()) return false;
    const auto& first = picked.front();
    const int to = first.laneIdx + delta;
    if (to < 0 || to >= first.track->getVisibleLaneCount()) return false;   // テイクリストを閉じている時も、ここで終わる
    if (std::any_of(picked.begin(), picked.end(), [&](const ClipRef& r) { return r.lane != first.lane; })) return false;

    double start = first.clip->getStartPosition(), end = first.clip->getEndPosition();
    for (auto& r : picked)
    {
        start = juce::jmin(start, r.clip->getStartPosition());
        end   = juce::jmax(end,   r.clip->getEndPosition());
    }
    s.selection.clear();
    s.range.start  = start;
    s.range.end    = end;
    s.range.active = true;
    s.range.setRow({ first.trackIdx, to });
    return true;
}

bool TakeCommands::toggleSolo(EditSession& s)
{
    s.selection.refresh();
    Track* track = nullptr;
    Lane*  lane  = nullptr;
    if (auto* focused = s.tracks.getTrack(s.range.row().track); focused != nullptr && s.range.row().lane > 0)
    {
        track = focused;
        lane  = track->getLane(s.range.row().lane);   // 元に戻すで行が減っていれば nullptr
    }
    else if (const auto& r = s.selection.primary; r.valid() && r.laneIdx > 0)
    {
        track = r.track;
        lane  = r.lane;
    }
    if (lane == nullptr) return false;

    const bool on = ! lane->soloed;
    for (int li = 1; li < track->getLaneCount(); ++li) track->getLane(li)->soloed = false;   // 1 トラックに 1 つだけ
    lane->soloed = on;
    s.edit.edited();
    s.edit.redraw();
    return true;
}
