// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形のドラッグを終えて離した時の処理。動かした結果 (移動・重なりの整理・フェードの調整) を、
// 影響した全クリップぶんまとめて 1 回の Undo に積む

#include "TimelineView.h"
#include <algorithm>
#include <utility>

// 別の行へ移すクリップ 1 つ
struct TimelineView::GroupMove
{
    ClipRef from;
    Track*  track { nullptr };          // 移動先
    Lane*   lane  { nullptr };
};

// 離した所が元と別の行なら、そこへ移す。同じ行の中なら false (finishClipDrag が受け持つ)
bool TimelineView::dropOnOtherRow(int mouseY)
{
    // フォルダ/アプリケーション/MIDI/CLICK トラック行へは波形クリップを置けない (音が鳴らない)
    int trackIdx = -1, laneIdx = 0;
    if (! rowUnder(mouseY, trackIdx, laneIdx) || ! canHoldAudioClips(trackManager.getTrack(trackIdx)))
        return dropBelowAllTracks(mouseY);

    auto moves = planMoveToRow(trackIdx, laneIdx);
    if (moves.empty()) return false;
    moveClipsToRows(moves);
    return true;
}

// 全トラックより下の空き領域へドロップ → 新規トラックを作ってそこへ移す
// (単一クリップのみ対象。複数選択ドラッグは従来どおり元の位置へ戻す)。
// トラック生成 + Undo 配線は MainComponent が担う (onMoveClipToNewTrack)
bool TimelineView::dropBelowAllTracks(int mouseY)
{
    if (! extraSelections.empty() || ! onMoveClipToNewTrack) return false;
    if (mouseY < getContentArea().getY() + trackManager.getTotalHeight() - scrollY) return false;

    // 新トラックへはドロップ位置に置き、元クリップはドラッグ前の位置へ巻き戻してから渡す。これで
    //  (1) 端のフェードを既定へ戻すかを、通りすがりの重なりでなく元の隣接関係で決められる
    //  (2) undo が元クリップを元の位置へ正しく戻す (ドラッグ後の位置に戻して既存波形へ重ねない)
    auto* clip = selectedClip.clip;
    const double droppedStart = clip->getStartPosition();
    for (auto& s : preDragStates) s.restore();
    auto p = withoutCrossfades(*clip, *selectedClip.lane);
    p.startPos = droppedStart;
    onMoveClipToNewTrack(p, selectedClip.track->isStereo(), selectedClip.lane, clip);
    dragMode = DragMode::None;
    preDragStates.clear();
    return true;
}

// 別レーン/トラックへ移動。複数選択は、主クリップと同じだけ上下へずらした行へ全員を移す
// (旧実装は主クリップだけを移し、残りは横にだけ動いて元に戻す履歴にも入らなかった)。
// 移せない行 (MIDI やフォルダ、範囲外) に当たるクリップが 1 つでもあれば上下には動かさない
std::vector<TimelineView::GroupMove> TimelineView::planMoveToRow(int destTrackIdx, int destLaneIdx)
{
    auto* destTrack = trackManager.getTrack(destTrackIdx);
    auto* destLane  = destTrack->getLane(destLaneIdx);
    std::vector<GroupMove> moves;
    if (destLane == nullptr || destLane == selectedClip.lane) return moves;

    const int srcTrackIdx = trackManager.indexOf(selectedClip.track);
    auto resolve = [&](const ClipRef& r) -> GroupMove
    {
        GroupMove g; g.from = r;
        if (r.lane == selectedClip.lane) { g.track = destTrack; g.lane = destLane; return g; }
        const int from = trackManager.indexOf(r.track);
        const int ti   = from + (destTrackIdx - srcTrackIdx);
        const int li   = destTrackIdx == srcTrackIdx ? r.laneIdx + (destLaneIdx - selectedClip.laneIdx)
                                                     : r.laneIdx;
        if (from < 0 || ti < 0 || ti >= trackManager.getTrackCount()) return g;
        auto* t = trackManager.getTrack(ti);
        if (! canHoldAudioClips(t) || li < 0 || li >= t->getLaneCount()) return g;
        g.track = t; g.lane = t->getLane(li);
        return g;
    };
    moves.push_back(resolve(selectedClip));
    for (auto& r : extraSelections)
        if (r.valid() && r.clip != selectedClip.clip) moves.push_back(resolve(r));
    for (auto& g : moves)
        if (g.lane == nullptr) { moves.clear(); break; }
    return moves;
}

// 元の行から消して、移動先に置く
void TimelineView::moveClipsToRows(std::vector<GroupMove>& moves)
{
    // 元の行での前後 (重なりでどちらが聞こえるか) を保つため、レーンの並び順で置く
    auto order = [](const GroupMove& g)
    {
        auto& clips = g.from.lane->clips;
        return std::find_if(clips.begin(), clips.end(), [&g](auto& c) { return c.get() == g.from.clip; }) - clips.begin();
    };
    std::stable_sort(moves.begin(), moves.end(), [&](auto& x, auto& y) { return order(x) < order(y); });

    // 全員をドラッグ前の位置へ戻してから内容を控える (クロスフェードの端かどうかは元の並びで決まり、
    // 元に戻した時も元の位置へ戻る)
    std::vector<double> dropped;
    for (auto& g : moves) dropped.push_back(g.from.clip->getStartPosition());
    for (auto& s : preDragStates) s.restore();

    std::vector<Placement> list;
    for (size_t n = 0; n < moves.size(); ++n)
    {
        auto& from = moves[n].from;
        auto clip = withoutCrossfades(*from.clip, *from.lane);
        // 重なっている相手も一緒に動くなら、クロスフェードはそのまま持っていく
        for (auto& o : moves)
        {
            if (o.from.clip == from.clip || o.from.lane != from.lane) continue;
            const double a = o.from.clip->getStartPosition(), b = o.from.clip->getEndPosition();
            if (a < clip.startPos - 0.001 && b > clip.startPos + 0.001) clip.fadeIn  = from.clip->getFadeInSecs();
            if (a < clip.end() - 0.001    && b > clip.end() + 0.001)    clip.fadeOut = from.clip->getFadeOutSecs();
        }
        clip.startPos = dropped[n];
        list.push_back({ moves[n].track, moves[n].lane, clip });
    }

    undoManager->beginNewTransaction("Move to Track");
    for (auto& g : moves) deleteClip(*g.from.lane, g.from.clip);
    placeClips(list);

    preDragStates.clear();
    extraOrigStarts.clear();
    selectedClip.clear();
    extraSelections.clear();
    dragMode = DragMode::None;
    repaint();
}

// ── 同じ行の中で動かした・伸び縮みさせた時 ──
// ドラッグ中は掴んだクリップだけを直接動かしている。ここで隣とのフェードをそろえ、下になったクリップを
// 切り、変わった全部を 1 回の Undo に積む
void TimelineView::finishClipDrag()
{
    BeforeDrag before;
    for (auto& s : std::exchange(preDragStates, {})) { before.dragged.push_back(s.clip); before.clips[s.clip] = s; }

    const bool changed = std::any_of(before.dragged.begin(), before.dragged.end(), [&](AudioClip* c)
    { return ClipState::of(c).differsFrom(before.clips[c], ClipState::kRounding); });
    if (! changed)
    {
        for (auto* c : before.dragged)
            if (ClipState::of(c).differsFrom(before.clips[c])) before.clips[c].restore();   // 計算の端数だけの差は残さない
        return;
    }

    std::vector<ClipRef> dragged;
    std::vector<Lane*>   lanes;
    for (auto* c : before.dragged)
        if (const auto ref = locate(c); ref.valid())
        {
            dragged.push_back(ref);
            if (std::find(lanes.begin(), lanes.end(), ref.lane) == lanes.end()) lanes.push_back(ref.lane);
        }
    std::vector<ClipState> touched;
    std::vector<CrossfadeKeeper::Snapshot> crossfades;   // lanes と同じ並び
    for (auto* lane : lanes) crossfades.push_back(CrossfadeKeeper::find(*lane));
    for (auto* lane : lanes)
        for (auto& c : lane->clips)
            touched.push_back(before.clips.try_emplace(c.get(), ClipState::of(c.get())).first->second);

    if (dragMode == DragMode::Move || dragMode == DragMode::CrossfadeCenter)
        for (auto* lane : lanes) syncMovedCrossfades(*lane, before);
    const bool resized = dragMode == DragMode::ResizeLeft || dragMode == DragMode::ResizeRight;
    if (resized) for (auto& ref : dragged) releaseResizedCrossfade(ref);

    undoManager->beginNewTransaction();
    recordClipEdits(touched, {}, UndoStep::Same);
    if (dragMode == DragMode::Move || resized)
    {
        for (auto& ref : dragged) cutClipsUnder(ref, before);
        for (size_t n = 0; n < lanes.size(); ++n) keepCrossfades(*lanes[n], crossfades[n], before.dragged);
        for (auto* lane : lanes)
        {
            const auto order = EditActions::LaneOrderAction::orderOf(*lane);
            for (auto& ref : dragged) if (ref.lane == lane) bringToFront(lane, ref.clip);
            if (const auto now = EditActions::LaneOrderAction::orderOf(*lane); now != order)
                undoManager->perform(new EditActions::LaneOrderAction(lane, order, now, editChangeCb));
        }
    }

    // 下になって消えたクリップを選んでいたら外す
    const auto selected = selectedClips().size();
    pruneStaleClipSelections();
    if (selectedClips().size() != selected) notifySelectionChanged();
}

// クロスフェードを、動かした後の重なりに合わせる。動かしたクリップが関わる重なりだけを見る。
// 前から重なっていたものは重なり全体、新しくできた重なりは短いクロスフェードにする
void TimelineView::syncMovedCrossfades(Lane& lane, const BeforeDrag& before)
{
    for (size_t i = 0; i < lane.clips.size(); ++i)
        for (size_t j = i + 1; j < lane.clips.size(); ++j)
        {
            auto* left  = lane.clips[i].get();
            auto* right = lane.clips[j].get();
            if (! before.isDragged(left) && ! before.isDragged(right)) continue;
            if (left->getStartPosition() > right->getStartPosition()) std::swap(left, right);
            if (right->getEndPosition() <= left->getEndPosition() + 0.001) continue;   // 片方の中に収まる重なりはクロスフェードではない
            const double overlap = left->getEndPosition() - right->getStartPosition();
            if (overlap <= 0.001 || (left->getFadeOutSecs() <= 0.0 && right->getFadeInSecs() <= 0.0)) continue;

            // 重なりの両端とも動いていない、または 2 つ一緒に動いた = 重なりは前のまま。
            // 前からクロスフェードでなかったのなら、そのままにする
            const auto &oldLeft = before.clips.at(left), &oldRight = before.clips.at(right);
            const double oldOverlap = oldLeft.end() - oldRight.startPos;
            auto same = [](double a, double b) { return std::abs(a - b) < 1.0e-9; };
            const bool stayed   = same(left->getEndPosition(), oldLeft.end()) && same(right->getStartPosition(), oldRight.startPos);
            const bool together = same(overlap, oldOverlap) && oldLeft.duration == left->getDuration() && oldRight.duration == right->getDuration();
            if ((stayed || together) && (oldLeft.fadeOut < overlap - 0.005 || oldRight.fadeIn < overlap - 0.005)) continue;

            const bool existed = juce::jmin(oldLeft.end(), oldRight.end()) - juce::jmax(oldLeft.startPos, oldRight.startPos) > 0.001;
            // 両方に同じ長さを入れる (別々に抑えられると左右の長さが違い、つなぎ目で音量が下がる)
            const double fade = juce::jmin(existed ? overlap : juce::jmin(overlap, kMinCrossfadeSecs),
                                           left->getDuration() * 0.5, right->getDuration() * 0.5);
            left ->setFadeOutSecs(fade);
            right->setFadeInSecs(fade);
        }
}

// 端を動かした側のクロスフェードを解く
void TimelineView::releaseResizedCrossfade(const ClipRef& ref)
{
    const double start = ref.clip->getStartPosition(), end = ref.clip->getEndPosition();
    for (auto& c : ref.lane->clips)
    {
        if (c.get() == ref.clip || juce::jmin(end, c->getEndPosition()) - juce::jmax(start, c->getStartPosition()) <= -0.001) continue;
        const bool onLeft = c->getStartPosition() < start;
        if (onLeft && dragMode == DragMode::ResizeLeft)          { c->setFadeOutSecs(0.0); ref.clip->setFadeInSecs(0.0); }
        else if (! onLeft && dragMode == DragMode::ResizeRight)  { c->setFadeInSecs(0.0);  ref.clip->setFadeOutSecs(0.0); }
    }
}

// 下になったクリップを切る。一緒に動かしたものと、前から重なっていたもの (クロスフェード) は切らない
void TimelineView::cutClipsUnder(const ClipRef& ref, const BeforeDrag& before)
{
    const auto& old = before.clips.at(ref.clip);
    std::vector<AudioClip*> keep = before.dragged;
    for (auto& c : ref.lane->clips)
        if (juce::jmin(old.end(), c->getEndPosition()) - juce::jmax(old.startPos, c->getStartPosition()) > 0.001) keep.push_back(c.get());
    clearSpace(*ref.track, *ref.lane, ref.clip->getStartPosition(), ref.clip->getEndPosition(), 0.0, keep);
}
