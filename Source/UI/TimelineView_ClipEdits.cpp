// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// クリップを変える操作の共通部品。どの操作 (削除・貼り付け・ドラッグ・右クリックなど) も、
//   editClips   … いくつかのクリップを変えて、変わった分だけを 1 回の Undo に積む
//   clearSpace  … ある範囲を空ける (またがるクリップは切る / 分ける)
//   placeClips  … 場所を空けてから置き、隣と短いクロスフェードでつなぐ
// の 3 つを通す。

#include "TimelineView.h"
#include "../Edit/ClipInsertGeometry.h"
#include <algorithm>

// ── クリップの所在 ──
// クリップは元に戻す・録音などで作り直される。覚えていたものは、使う前にここで今の場所を探し直す
// (番地を比べるだけなので、消えたクリップを渡しても安全)
ClipRef TimelineView::locate(const AudioClip* clip) const
{
    ClipRef ref;
    if (clip == nullptr) return ref;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        for (int li = 0; li < track->getLaneCount(); ++li)
            for (auto& c : track->getLane(li)->clips)
                if (c.get() == clip)
                {
                    ref.track = track; ref.lane = track->getLane(li); ref.clip = c.get();
                    ref.trackIdx = ti; ref.laneIdx = li;
                    return ref;
                }
    }
    return ref;
}

AudioClip* TimelineView::findClipByUid(juce::int64 uid) const
{
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        for (int li = 0; li < trackManager.getTrack(ti)->getLaneCount(); ++li)
            if (auto* c = EditActions::findClipByUid(*trackManager.getTrack(ti)->getLane(li), uid)) return c;
    return nullptr;
}

// ── 変えて、記録する ──
int TimelineView::recordClipEdits(const std::vector<ClipState>& touched, const juce::String& name, UndoStep step)
{
    std::vector<ClipState> before, after;
    bool fileChanged = false;
    for (auto& old : touched)
    {
        const auto now = ClipState::of(old.clip);
        if (! now.differsFrom(old, ClipState::kRounding))
        {
            if (now.differsFrom(old)) old.restore();   // 計算の端数だけの差は残さない
            continue;
        }
        fileChanged = fileChanged || now.file != old.file;
        before.push_back(old);
        after.push_back(now);
    }
    const int changed = (int) after.size();
    if (changed > 0)
    {
        if (step == UndoStep::New) undoManager->beginNewTransaction(name);
        undoManager->perform(new EditActions::ClipsPropertyAction(std::move(before), std::move(after), editChangeCb, clipResolver()));
        if (fileChanged && onWaveformRefreshNeeded) onWaveformRefreshNeeded();
    }
    repaint();
    return changed;
}

int TimelineView::editClips(const std::vector<AudioClip*>& clips, const std::function<void(AudioClip&)>& change,
                            const juce::String& name, UndoStep step)
{
    std::vector<ClipState> before;
    for (auto* c : clips) before.push_back(ClipState::of(c));
    for (auto* c : clips) change(*c);
    return recordClipEdits(before, name, step);
}

void TimelineView::deleteClip(Lane& lane, AudioClip* clip)
{
    undoManager->perform(new EditActions::ClipDeleteAction(&lane, clip, editChangeCb));
}

// ── 場所を空ける ──
// レーンの [from, to] を空ける。keep のクリップは触らない。
// crossfade > 0 なら、その長さだけ残して切り (後で置くクリップと重ねる分)、両端に使えた長さを返す
TimelineView::JoinFades TimelineView::clearSpace(Track& track, Lane& lane, double from, double to, double crossfade,
                                                 const std::vector<AudioClip*>& keep, CutEdge edge)
{
    using Kind = ClipInsertGeometry::OverlapKind;
    constexpr double kShortFade = 0.010;
    JoinFades joined;
    std::vector<AudioClip*> others;   // 途中でレーンの並びが変わるので、先に集める
    for (auto& c : lane.clips)
        if (std::find(keep.begin(), keep.end(), c.get()) == keep.end()) others.push_back(c.get());

    // 切り口のフェード。重ねる相手がいればクロスフェード、いなければ元のフェード (範囲の削除では短いフェード)
    auto fadeAt = [edge](double joint, double original, double length)
    { return juce::jmin(joint > 0.001 ? joint : edge == CutEdge::ShortFade ? kShortFade : original, length * 0.5); };

    const auto crossfades = CrossfadeKeeper::find(lane);
    for (auto* c : others)
    {
        const auto plan = ClipInsertGeometry::planInsertOverlap(c->getStartPosition(), c->getEndPosition(),
                                                                from, to, to - from, crossfade, kOverlapEpsilonSecs);
        if (plan.kind == Kind::None) continue;
        if (plan.kind == Kind::Covered) { deleteClip(lane, c); continue; }

        const auto whole = ClipState::of(c);
        auto right = whole;   // 範囲より後ろに残る分
        if (plan.kind != Kind::LeftCut)
        {
            right.trimStart(plan.rightFileOffsetDelta);
            right.startPos = plan.rightStart;
            right.duration = plan.rightDuration;
            right.fadeIn   = fadeAt(plan.rightFadeIn, whole.fadeIn, right.duration);
            joined.right   = juce::jmax(joined.right, plan.insFadeOut);
        }
        if (plan.kind == Kind::RightCut)
        {
            editClips({ c }, [&right](AudioClip& clip) { right.restoreTo(&clip); }, {}, UndoStep::Same);
            continue;
        }
        joined.left = juce::jmax(joined.left, plan.insFadeIn);
        editClips({ c }, [&](AudioClip& clip)
        {
            clip.setDuration(plan.leftDuration);
            clip.setFadeOutSecs(fadeAt(plan.leftFadeOut, whole.fadeOut, plan.leftDuration));
        }, {}, UndoStep::Same);
        if (plan.kind == Kind::Split)
        {
            right.fadeIn      = juce::jmin(plan.rightFadeIn > 0.001 ? plan.rightFadeIn : kShortFade, right.duration * 0.5);
            right.fadeInCurve = FadeCurve::Linear;
            undoManager->perform(new EditActions::ClipAddAction(&lane, right, track.getFormatManager(), track.getThumbnailCache(),
                                                                editChangeCb, whole.uid));   // 元のクリップと同じ前後関係に置く
        }
    }
    keepCrossfades(lane, crossfades, keep);
    return joined;
}

// ── 置く ──
std::vector<AudioClip*> TimelineView::placeClips(const std::vector<Placement>& list)
{
    std::vector<AudioClip*> placed;   // 一緒に置くもの同士は切らない (元の重なりのまま)
    for (auto& p : list)
    {
        auto clip = p.clip;
        const auto joined = clearSpace(*p.track, *p.lane, clip.startPos, clip.end(), kMinCrossfadeSecs, placed);
        if (joined.left  > 0.001) clip.fadeIn  = juce::jmin(joined.left,  clip.duration * 0.5);
        if (joined.right > 0.001) clip.fadeOut = juce::jmin(joined.right, clip.duration * 0.5);
        auto* add = new EditActions::ClipAddAction(p.lane, clip, p.track->getFormatManager(), p.track->getThumbnailCache(), editChangeCb);
        if (undoManager->perform(add)) placed.push_back(add->getAddedClip());
    }
    return placed;
}

// クロスフェードの途中や近くを切って残りが短くなった時、短いクロスフェードでつなぎ直す。
// beforeCut は切る前の重なり、added は今回置いたクリップ (見ない)
void TimelineView::keepCrossfades(Lane& lane, const CrossfadeKeeper::Snapshot& beforeCut, const std::vector<AudioClip*>& added)
{
    if (beforeCut.junctions.empty()) return;
    std::vector<ClipState> before;
    CrossfadeKeeper::shorten(lane, beforeCut,
        [&before](AudioClip* c)
        {
            if (std::none_of(before.begin(), before.end(), [c](const ClipState& b) { return b.clip == c; })) before.push_back(ClipState::of(c));
        },
        [&added](AudioClip* c) { return std::find(added.begin(), added.end(), c) != added.end(); });
    recordClipEdits(before, {}, UndoStep::Same);
}

// ── 別の所へ持っていく時の内容 ──
// 隣のクリップと重なっている端のフェードは、クロスフェードのためのもの。持っていった先に相手はいないので、
// 短いフェードに直す (そのまま持っていくと、無音から立ち上がる長いフェードになる)
ClipState TimelineView::withoutCrossfades(AudioClip& clip, const Lane& lane)
{
    auto overlapped = [&](double edge)
    {
        return std::any_of(lane.clips.begin(), lane.clips.end(), [&](const std::unique_ptr<AudioClip>& other)
        { return other.get() != &clip && other->getStartPosition() < edge - 0.001 && other->getEndPosition() > edge + 0.001; });
    };
    auto s = ClipState::of(&clip);
    const double shortFade = juce::jmin(0.010, s.duration * 0.5);
    if (overlapped(s.startPos)) s.fadeIn  = shortFade;
    if (overlapped(s.end()))    s.fadeOut = shortFade;
    return s;
}
