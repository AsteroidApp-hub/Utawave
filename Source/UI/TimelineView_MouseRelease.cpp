// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形のドラッグを終えて離した時の処理。動かした結果 (移動・重なりの整理・フェードの調整) を、
// 影響した全クリップぶんまとめて 1 回の Undo に積む

#include "TimelineView.h"
#include "../Edit/ClipInsertGeometry.h"
#include <map>
#include <set>

// 別の行へ移すクリップ 1 つ
struct TimelineView::GroupMove
{
    ClipRef ref;
    Track*  track { nullptr };          // 移動先
    Lane*   lane  { nullptr };
    EditActions::ClipParams params;
    AudioClip* moved { nullptr };       // 移動先に作ったクリップ
};

// 置いたクリップをまたぐクリップを左右に分けた時の「右側の残り」。左を切った後にまとめて追加する
struct TimelineView::SplitTail
{
    EditActions::ClipParams params;
    FadeCurve               fadeOutCurve { FadeCurve::Linear };
    bool                    hasCustomColour { false };
    std::vector<GainPoint>  srcGainPoints;   // 元クリップの全ポイント (makeSplitTail でシフト)
    double                  splitLocal { 0.0 };
    float                   dbAtSplit { 0.0f };
    const AudioClip*        source { nullptr };
};

// 同じ行の中で動かした結果をまとめる間の記録
struct TimelineView::DropEdit
{
    std::map<AudioClip*, std::pair<double, double>> preDragBounds;   // 掴んだクリップの、動かす前の始まり/終わり
    std::map<AudioClip*, EditActions::ClipState>    beforeByClip;    // 影響する全クリップの、動かす前の状態
    std::vector<Lane*>                              lanes;           // 影響するレーン
    std::vector<CrossfadeKeeper::Snapshot>          crossfades;      // lanes と同じ並び
    std::vector<std::vector<juce::int64>>           orders;          // 同上 (クリップの前後)
    std::vector<std::pair<Lane*, AudioClip*>>       covered;         // 丸ごと覆われて消えるクリップ
    std::vector<std::pair<Lane*, SplitTail>>        tails;

    bool isCovered(const AudioClip* c) const
    {
        for (auto& d : covered) if (d.second == c) return true;
        return false;
    }
};

// 移動するクリップのパラメータを取得する共通ヘルパ。端のフェードがソースレーンでの
// クロスフェード由来 (= その端に別クリップが重なっていた) なら、移動先には相手が
// いない/別の相手なので「元の巨大フェード」を持ち込まず小さな既定値に戻す
// (コピー/複製と同じ作法)。別トラック移動と新規トラック移動の双方で使う。
EditActions::ClipParams TimelineView::movedClipParams(AudioClip* clip, Lane* srcLane)
{
    EditActions::ClipParams p;
    p.file       = clip->getFile();
    p.startPos   = clip->getStartPosition();
    p.duration   = clip->getDuration();
    p.fileOffset = clip->getFileOffset();
    const double minEdgeFade = juce::jmin(0.010, clip->getDuration() * 0.5);
    p.fadeIn  = clipEdgeOverlapsNeighbor(srcLane, clip, clip->getStartPosition())
                    ? minEdgeFade : clip->getFadeInSecs();
    p.fadeOut = clipEdgeOverlapsNeighbor(srcLane, clip, clip->getEndPosition())
                    ? minEdgeFade : clip->getFadeOutSecs();
    p.gain    = clip->getGain();
    p.name    = clip->getName();
    p.colour  = clip->getColour();
    p.customColour = clip->hasCustomColour();   // トラック色追従なら追従のまま移す
    p.stretch = clip->getStretch();
    p.ara = clip->getAra();
    p.copyCurvesFrom(*clip);
    return p;
}

// クリップの端に別クリップが重なっているか = その端のフェードがクロスフェード由来か。コピー / 複製 /
// 別の行への移動では重なる相手がいなくなるため、大きなフェードをそのまま持っていくと「相手のいない
// 巨大フェード」になり描画が崩れる。重なり端のフェードを小さな既定値へ戻す判定に使う
bool TimelineView::clipEdgeOverlapsNeighbor(Lane* lane, AudioClip* self, double edgeTime)
{
    if (!lane) return false;
    for (auto& cp : lane->clips)
    {
        auto* o = cp.get();
        if (o == self) continue;
        if (o->getStartPosition() < edgeTime - 0.001
            && o->getEndPosition() > edgeTime + 0.001)
            return true;
    }
    return false;
}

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
    for (auto& s : preDragStates)
        if (s.clip == clip) { s.restore(); break; }
    auto p = movedClipParams(clip, selectedClip.lane);
    p.startPos = droppedStart;
    const bool stereo = selectedClip.track != nullptr && selectedClip.track->isStereo();
    onMoveClipToNewTrack(p, stereo, selectedClip.lane, clip);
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
        GroupMove g; g.ref = r;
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

void TimelineView::moveClipsToRows(std::vector<GroupMove>& moves)
{
    // 元から削除して移動先に新規作成（Undo は元に戻す ClipDeleteAction + ClipAddAction の組み合わせ）
    if (undoManager) undoManager->beginNewTransaction("Move to Track");

    // 元のレーンでの前後 (重なりでどちらが聞こえるか) を保つため、レーンの並び順で追加する
    auto stackIndex = [](const GroupMove& g)
    {
        for (size_t n = 0; n < g.ref.lane->clips.size(); ++n)
            if (g.ref.lane->clips[n].get() == g.ref.clip) return (int) n;
        return 0;
    };
    std::stable_sort(moves.begin(), moves.end(),
                     [&](const GroupMove& x, const GroupMove& y) { return stackIndex(x) < stackIndex(y); });

    // 先に全員をドラッグ前の位置へ戻してからパラメータを作る (端のフェードを既定へ戻すかは
    // 元の隣接関係で決める)。これで undo も元クリップを元の位置へ正しく戻す
    std::vector<double> dropped;
    for (auto& g : moves) dropped.push_back(g.ref.clip->getStartPosition());
    for (auto& s : preDragStates) s.restore();
    for (size_t n = 0; n < moves.size(); ++n)
    {
        auto& g = moves[n];
        g.params = movedClipParams(g.ref.clip, g.ref.lane);
        // 重なっている相手も一緒に同じ行へ動くなら、クロスフェードはそのまま持っていく
        const double cs = g.ref.clip->getStartPosition(), ce = g.ref.clip->getEndPosition();
        for (auto& o : moves)
        {
            if (o.ref.clip == g.ref.clip || o.ref.lane != g.ref.lane) continue;
            const double os = o.ref.clip->getStartPosition(), oe = o.ref.clip->getEndPosition();
            if (os < cs - 0.001 && oe > cs + 0.001) g.params.fadeIn  = g.ref.clip->getFadeInSecs();
            if (os < ce - 0.001 && oe > ce + 0.001) g.params.fadeOut = g.ref.clip->getFadeOutSecs();
        }
        g.params.startPos = dropped[n];
    }

    if (undoManager)
    {
        for (auto& g : moves)
            undoManager->perform(new EditActions::ClipDeleteAction(g.ref.lane, g.ref.clip, editChangeCb));
        std::vector<AudioClip*> moved;
        for (auto& g : moves)
        {
            auto* addAction = new EditActions::ClipAddAction(
                g.lane, g.params, g.track->getFormatManager(), g.track->getThumbnailCache(), editChangeCb);
            undoManager->perform(addAction);
            g.moved = addAction->getAddedClip();
            if (g.moved != nullptr) moved.push_back(g.moved);
        }
        for (auto& g : moves)
            if (g.moved != nullptr) makeRoomFor(g, moved);
    }
    preDragStates.clear();
    extraOrigStarts.clear();
    selectedClip.clear();
    extraSelections.clear();
    dragMode = DragMode::None;
    repaint();
}

// 移動先で既存クリップと重なった場合の整理 (within-lane ドラッグと同じ作法):
//   ・完全に覆われたクリップは削除 (ClipDeleteAction = インスタンス退避で Undo 可)
//   ・部分的に重なるクリップはトリムして隣接させる
//   ・接合部のクロスフェードは最小サイズ kMinCrossfadeSecs に留める (巨大 X を防ぐ)
//   ・幾何は ClipInsertGeometry::planInsertOverlap、末尾分割は makeSplitTail に一本化
// すべて同じ "Move to Track" トランザクションに積むので Cmd+Z 1 回で戻る。
void TimelineView::makeRoomFor(const GroupMove& g, const std::vector<AudioClip*>& allMoved)
{
    auto* moved = g.moved;
    const double dS = moved->getStartPosition();
    const double dE = moved->getEndPosition();
    std::vector<EditActions::ClipState> trimBefore, trimAfter;
    std::vector<AudioClip*> covered;
    std::vector<SplitTail> rightParts;
    const auto beforeCut = CrossfadeKeeper::find(*g.lane);
    EditActions::ClipState movedBefore; movedBefore.capture(moved);

    // 幾何 (どう切る / 何 ms 重ねる) は ClipInsertGeometry に一本化。録音は in-place
    // 変更 + バッチ ClipsPropertyAction (この経路の従来作法) のまま。
    for (auto& cp : g.lane->clips)
    {
        auto* c = cp.get();
        if (std::find(allMoved.begin(), allMoved.end(), c) != allMoved.end()) continue;   // 一緒に動かしたクリップ同士は切らない
        using K = ClipInsertGeometry::OverlapKind;
        const ClipInsertGeometry::Plan plan = ClipInsertGeometry::planInsertOverlap(
            c->getStartPosition(), c->getEndPosition(), dS, dE,
            moved->getDuration(), kMinCrossfadeSecs, 0.001);
        if (plan.kind == K::None) continue;
        if (plan.kind == K::Covered) { covered.push_back(c); continue; }

        EditActions::ClipState before; before.capture(c);
        const bool isSplit = (plan.kind == K::Split);

        if (plan.kind == K::LeftCut || isSplit)
        {
            // 内包なら右側末尾を c のトリム前に控える
            if (isSplit)
            {
                SplitTail rp;
                rp.source            = c;
                rp.params.file       = c->getFile();
                rp.params.stretch    = c->getStretch();
                rp.params.ara        = c->getAra();
                rp.params.startPos   = plan.rightStart;
                rp.params.duration   = plan.rightDuration;
                rp.params.fileOffset = before.fileOffset + plan.rightFileOffsetDelta;
                rp.params.fadeIn     = (plan.rightFadeIn > 0.001) ? plan.rightFadeIn
                                       : juce::jmin(0.010, plan.rightDuration * 0.5);
                rp.params.fadeOut    = before.fadeOut;   // 元の末尾フェードを維持
                rp.params.gain       = before.gain;
                rp.params.name       = before.name;
                rp.params.colour     = c->getColour();
                rp.fadeOutCurve      = before.fadeOutCurve;
                rp.hasCustomColour   = c->hasCustomColour();
                rp.srcGainPoints     = before.gainPoints;
                rp.splitLocal        = plan.rightFileOffsetDelta;
                rp.dbAtSplit         = ! before.gainPoints.empty()
                                       ? c->getEnvelopeDBAt(rp.splitLocal) : 0.0f;
                rightParts.push_back(std::move(rp));
                if (plan.insFadeOut > 0.001) moved->setFadeOutSecs(plan.insFadeOut);
            }
            c->setDuration(plan.leftDuration);
            if (plan.leftFadeOut > 0.001)
            {
                c->setFadeOutSecs(plan.leftFadeOut);
                moved->setFadeInSecs(plan.insFadeIn);
            }
        }
        else  // RightCut: 既存の頭を詰めて右部分にする
        {
            c->setStartPosition(plan.rightStart);
            c->setFileOffset(c->getFileOffset() + plan.rightFileOffsetDelta);
            c->getGainPointsRW() = AudioClip::trimmedEnvelope(before.gainPoints, plan.rightFileOffsetDelta);
            c->setDuration(plan.rightDuration);
            if (plan.rightFadeIn > 0.001)
            {
                c->setFadeInSecs(plan.rightFadeIn);
                moved->setFadeOutSecs(plan.insFadeOut);
            }
        }
        trimBefore.push_back(before);
        EditActions::ClipState after; after.capture(c);
        trimAfter.push_back(after);
    }

    EditActions::ClipState movedAfter; movedAfter.capture(moved);
    if (movedBefore.differsFrom(movedAfter))
    {
        trimBefore.push_back(movedBefore);
        trimAfter.push_back(movedAfter);
    }
    if (!trimBefore.empty())
        undoManager->perform(new EditActions::ClipsPropertyAction(
            std::move(trimBefore), std::move(trimAfter), editChangeCb,
            clipResolver()));
    for (auto* c : covered)
        undoManager->perform(new EditActions::ClipDeleteAction(
            g.lane, c, editChangeCb));
    // 内包クリップを分割した右側末尾を追加 (色/カーブ/エンベロープ引き継ぎは makeSplitTail)
    for (auto& rp : rightParts)
        addSplitTail(g.lane, rp, *g.track);
    keepCrossfades(g.lane, beforeCut, allMoved);
}

void TimelineView::addSplitTail(Lane* lane, const SplitTail& t, Track& track)
{
    makeSplitTail(lane, t.params, t.fadeOutCurve, t.hasCustomColour, t.srcGainPoints, t.splitLocal, t.dbAtSplit,
                  track.getFormatManager(), track.getThumbnailCache(), t.source);
}

// === Move / Resize / CrossfadeCenter 完了: 全 mutation 後に 1 トランザクションで記録 ===
// ドラッグ中は dragged clip の位置だけを live 変更している。ここで
//   (1) クロスフェードのフェード長同期 (Move/CrossfadeCenter)
//   (2) リサイズ時のクロスフェード解除 (ResizeLeft/Right)
//   (3) 重なりクリップのカット/削除 (Move/Resize)
// をまとめて行い、影響を受けた全クリップ (dragged + 隣接 + 削除) を 1 つの Undo
// トランザクションに積む。これにより隣接のフェード同期/トリムや、覆われたクリップの
// 削除も undo→redo で対称に復元できる。旧実装は dragged clip のみ ClipsPropertyAction で
// 記録し、その後にフェード同期/カットを行っていたため (a) フェード同期が記録の後で非対称、
// (b) 覆われたクリップを clips.erase で即破棄 → Undo 不能 + 再生中 UAF、という不具合があった。
// 覆われたクリップは ClipDeleteAction (インスタンスを退避保持・破棄しない) で削除するので
// UAF は起きず、Undo でそのまま復活する。dragged clip は in-place 更新で identity を保つ
// (Move 後も選択が外れない)。
void TimelineView::finishClipDrag()
{
    DropEdit d;
    // dragged clip の before 状態 (mouseDown 時点) と preDrag 位置を控える
    for (auto& oldS : preDragStates)
    {
        d.preDragBounds[oldS.clip] = { oldS.startPos, oldS.startPos + oldS.duration };
        d.beforeByClip[oldS.clip]  = oldS;
    }
    preDragStates.clear();

    // dragged clip が実際に変化したか
    bool didMove = false;
    for (auto& kv : d.beforeByClip)
    {
        EditActions::ClipState now; now.capture(kv.first);
        if (kv.second.differsFrom(now, EditActions::ClipState::kRounding)) { didMove = true; break; }
    }

    if (! didMove)
        for (auto& kv : d.beforeByClip)
        {
            EditActions::ClipState now; now.capture(kv.first);
            if (kv.second.differsFrom(now)) kv.second.restore();   // 計算の端数だけの差は残さない
        }
    if (! didMove) return;

    const bool isMoveDrag      = (dragMode == DragMode::Move
                                  || dragMode == DragMode::CrossfadeCenter);
    const bool isResizeDrag    = (dragMode == DragMode::ResizeLeft
                                  || dragMode == DragMode::ResizeRight);
    const bool isReshapingDrag = (dragMode == DragMode::Move || isResizeDrag);

    collectAffectedClips(d);
    if (isMoveDrag)
        for (auto* lane : d.lanes) syncMovedCrossfades(d, *lane);     // (1)
    if (isResizeDrag && selectedClip.valid() && selectedClip.lane)
        releaseResizedCrossfade();                                    // (2)
    for (auto* lane : d.lanes) d.orders.push_back(EditActions::LaneOrderAction::orderOf(*lane));
    if (isReshapingDrag)                                              // (3)
    {
        if (selectedClip.valid())
        {
            cutClipsUnder(d, selectedClip.lane, selectedClip.clip);
            bringToFront(selectedClip.lane, selectedClip.clip);
        }
        for (auto& r : extraSelections)
        {
            cutClipsUnder(d, r.lane, r.clip);
            bringToFront(r.lane, r.clip);
        }
    }
    recordDrop(d);
    deselectCoveredClips(d);
}

void TimelineView::collectAffectedClips(DropEdit& d)
{
    // 影響を受けるレーンを集約。dragged clip 群 (selectedClip / extraSelections) のレーンに
    // 加え、preDragStates 由来の全クリップ (beforeByClip) のレーンも含める。
    // クロスフェードのハンドルドラッグ (CrossfadeLeft/Right/Center) は mouseDown で
    // selectedClip をクリアし clipA/clipB を preDragStates に積むだけなので、これが無いと
    // lanes が空になり記録が漏れる (= ハンドルドラッグが Undo できない回帰を防ぐ)。
    auto addLane = [&d](Lane* l)
    {
        if (!l) return;
        for (auto* x : d.lanes) if (x == l) return;
        d.lanes.push_back(l);
    };
    if (selectedClip.valid()) addLane(selectedClip.lane);
    for (auto& r : extraSelections) addLane(r.lane);
    for (auto& kv : d.beforeByClip) addLane(laneOf(kv.first));

    // mutation 前に、影響レーンの全クリップの before を捕捉 (dragged は preDragStates 由来を
    // 優先。隣接は drag で未変更なので「今の値」がそのまま before になる)
    for (auto* lane : d.lanes)
        for (auto& cp : lane->clips)
            if (d.beforeByClip.find(cp.get()) == d.beforeByClip.end())
            {
                EditActions::ClipState s; s.capture(cp.get());
                d.beforeByClip[cp.get()] = s;
            }

    for (auto* lane : d.lanes) d.crossfades.push_back(CrossfadeKeeper::find(*lane));
}

Lane* TimelineView::laneOf(AudioClip* c) const
{
    if (!c) return nullptr;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        if (auto* tr = trackManager.getTrack(ti))
            for (int li = 0; li < tr->getLaneCount(); ++li)
                if (auto* ln = tr->getLane(li))
                    for (auto& cp : ln->clips)
                        if (cp.get() == c) return ln;
    return nullptr;
}

Track* TimelineView::trackOf(const Lane* ln) const
{
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        if (auto* tr = trackManager.getTrack(ti))
            for (int li = 0; li < tr->getLaneCount(); ++li)
                if (tr->getLane(li) == ln) return tr;
    return nullptr;
}

// (1) クロスフェードのフェード長同期
// 差し込み (新しく作られた重なり) のクロスフェードは最小サイズ kMinCrossfadeSecs に
// する。重なり全体に伸ばすと、元のフェード長や大きな重なりぶんの巨大な X になり使いづらい。
// 動かしたクリップが関わる重なりだけを対象にする (同じ行の離れた所の重なりは変えない)
void TimelineView::syncMovedCrossfades(DropEdit& d, Lane& lane)
{
    // ドラッグ前のクリップ境界 (動かしたクリップは preDragBounds、未変更クリップは現在値)。
    // 「その重なりがドラッグで新しく作られたか」を判定するために使う。
    auto preBoundsOf = [&d](AudioClip* c) -> std::pair<double, double>
    {
        auto it = d.preDragBounds.find(c);
        if (it != d.preDragBounds.end()) return it->second;
        return { c->getStartPosition(), c->getEndPosition() };
    };

    for (size_t i = 0; i < lane.clips.size(); ++i)
    {
        for (size_t j = i + 1; j < lane.clips.size(); ++j)
        {
            auto* a = lane.clips[i].get();
            auto* b = lane.clips[j].get();
            if (d.preDragBounds.count(a) == 0 && d.preDragBounds.count(b) == 0) continue;
            AudioClip* cA = (a->getStartPosition() <= b->getStartPosition()) ? a : b;
            AudioClip* cB = (a->getStartPosition() <= b->getStartPosition()) ? b : a;
            // cB が cA に内包される (cB.end <= cA.end) のは正規のクロスフェード境界では
            // ない (cA のフェードアウトが cB の無い位置に来る)。同期しない。
            if (cB->getEndPosition() <= cA->getEndPosition() + 0.001) continue;
            const double rawOverlap = cA->getEndPosition() - cB->getStartPosition();
            // どちらかにフェードがあれば overlap に同期。ただし両クリップ長の半分で
            // クランプしてから両側に同値を入れる (#M1)。個別 setter の duration*0.5
            // クランプで左右非対称になり、描画 (対称な X) と実音がずれるのを防ぐ。
            if (rawOverlap > 0.001
                && (cA->getFadeOutSecs() > 0.0 || cB->getFadeInSecs() > 0.0))
            {
                // ドラッグ前から重なっていた = 既存クロスフェードの微調整 → 従来どおり
                // 重なり全体に同期。新たに作られた重なり (差し込み) → 最小サイズに留める。
                auto pa = preBoundsOf(cA);
                auto pb = preBoundsOf(cB);
                const double preOverlap = juce::jmin(pa.second, pb.second)
                                          - juce::jmax(pa.first, pb.first);
                const bool existed = preOverlap > 0.001;
                // 動かしたクリップの、動いていない側の端の重なり。もともとクロスフェードで
                // なければ、そのままにする (一緒に動かした 2 つの間の重なりも同じ)
                const auto &oldA = d.beforeByClip[cA], &oldB = d.beforeByClip[cB];
                const bool edgesStayed = std::abs(cA->getEndPosition() - pa.second) < 1.0e-9
                                      && std::abs(cB->getStartPosition() - pb.first) < 1.0e-9;
                const bool movedTogether = std::abs(rawOverlap - (pa.second - pb.first)) < 1.0e-9
                                      && oldA.duration == cA->getDuration() && oldB.duration == cB->getDuration();
                if ((edgesStayed || movedTogether)
                    && (oldA.fadeOut < rawOverlap - 0.005 || oldB.fadeIn < rawOverlap - 0.005)) continue;
                const double cap = existed ? rawOverlap
                                           : juce::jmin(rawOverlap, kMinCrossfadeSecs);
                const double xf = juce::jmin(cap,
                                             cA->getDuration() * 0.5,
                                             cB->getDuration() * 0.5);
                cA->setFadeOutSecs(xf);
                cB->setFadeInSecs(xf);
            }
        }
    }
}

// (2) リサイズで動かした側のクロスフェードのみ解除
void TimelineView::releaseResizedCrossfade()
{
    auto* d = selectedClip.clip;
    const double dS = d->getStartPosition();
    const double dE = d->getEndPosition();
    for (auto& cPtr : selectedClip.lane->clips)
    {
        auto* c = cPtr.get();
        if (c == d) continue;
        const double cS = c->getStartPosition();
        const double cE = c->getEndPosition();
        const double overlap = juce::jmin(dE, cE) - juce::jmax(dS, cS);
        if (overlap <= -0.001) continue;  // 完全に離れていればスキップ

        if (cS < dS && dragMode == DragMode::ResizeLeft)
        {
            c->setFadeOutSecs(0.0);
            d->setFadeInSecs(0.0);
        }
        else if (cS >= dS && dragMode == DragMode::ResizeRight)
        {
            c->setFadeInSecs(0.0);
            d->setFadeOutSecs(0.0);
        }
    }
}

// (3) 重なりクリップのカット (覆われたクリップは即破棄せず d.covered に集め、
//     後で ClipDeleteAction で削除する = Undo 可 + 破棄遅延で UAF 回避)
void TimelineView::cutClipsUnder(DropEdit& d, Lane* lane, AudioClip* dragged)
{
    if (lane == nullptr || dragged == nullptr) return;
    const double dS = dragged->getStartPosition();
    const double dE = dragged->getEndPosition();

    double preDS = dS, preDE = dE;
    auto it = d.preDragBounds.find(dragged);
    if (it != d.preDragBounds.end()) { preDS = it->second.first; preDE = it->second.second; }

    for (auto& cp : lane->clips)
    {
        auto* c = cp.get();
        if (c == dragged) continue;
        // 一緒に動かしているクリップ同士は位置関係が変わらないので、互いに切らない
        // (片方の「動かす前」ともう片方の「動かした後」を比べて、クロスフェードを切っていた)
        if (d.preDragBounds.count(c) > 0) continue;

        const double cS = c->getStartPosition();
        const double cE = c->getEndPosition();
        if (cE <= dS || cS >= dE) continue;

        // 既にドラッグ前から C と重なっていた → カットしない (既存クロスフェード保持)
        const double preOverlap = juce::jmin(preDE, cE) - juce::jmax(preDS, cS);
        if (preOverlap > 0.001) continue;

        if (cS >= dS && cE <= dE)
        {
            // C 全体が D に覆われる → 削除予約 (即 erase しない)
            d.covered.push_back({ lane, c });
        }
        else if (cS < dS && cE > dS && cE <= dE)
        {
            const double newDur = juce::jmax(0.01, dS - cS);
            c->setDuration(newDur);
            if (c->getFadeOutSecs() > newDur * 0.5)
                c->setFadeOutSecs(newDur * 0.5);
        }
        else if (cS >= dS && cS < dE && cE > dE)
        {
            const double shift = dE - cS;
            c->setStartPosition(dE);
            c->setFileOffset(c->getFileOffset() + shift);
            c->getGainPointsRW() = AudioClip::trimmedEnvelope(c->getGainPoints(), shift);
            const double newDur = juce::jmax(0.01, cE - dE);
            c->setDuration(newDur);
            if (c->getFadeInSecs() > newDur * 0.5)
                c->setFadeInSecs(newDur * 0.5);
        }
        else if (cS < dS && cE > dE)
        {
            // c が dragged を完全内包 → 左 [cS,dS] + 右 [dE,cE] へ分割し、末尾を
            // 新クリップとして残す (B 方針: 末尾を捨てない)。元の値は beforeByClip
            // (ドラッグ前) を優先参照。
            const EditActions::ClipState* orig = nullptr;
            auto bit = d.beforeByClip.find(c);
            if (bit != d.beforeByClip.end()) orig = &bit->second;
            const double origFO      = orig ? orig->fileOffset : c->getFileOffset();
            const double origFadeOut = orig ? orig->fadeOut    : c->getFadeOutSecs();
            const float  origGain    = orig ? orig->gain       : c->getGain();
            const FadeCurve origFOC  = orig ? orig->fadeOutCurve : c->getFadeOutCurve();
            const std::vector<GainPoint>& origPts =
                orig ? orig->gainPoints : c->getGainPoints();
            const double splitLocal  = dE - cS;   // c ローカル時刻 (右側の開始)
            const float  dbAtSplit   = !origPts.empty()
                                       ? c->getEnvelopeDBAt(splitLocal) : 0.0f;

            // 末尾は moved に隣接 (この経路は重ねず adjacency)。色/カーブ/エンベロープの
            // 引き継ぎは記録セクションの makeSplitTail に任せる (3 経路で共通)。
            SplitTail rc;
            rc.source            = c;
            rc.params.file       = c->getFile();
            rc.params.stretch    = c->getStretch();
            rc.params.ara        = c->getAra();
            rc.params.startPos   = dE;
            rc.params.duration   = juce::jmax(0.01, cE - dE);
            rc.params.fileOffset = origFO + splitLocal;
            rc.params.fadeIn     = juce::jmin(0.010, (cE - dE) * 0.5);  // カット端の小フェード
            rc.params.fadeOut    = origFadeOut;                          // 元の末尾フェード維持
            rc.params.gain       = origGain;
            rc.params.name       = c->getName();
            rc.params.colour     = c->getColour();
            rc.fadeOutCurve      = origFOC;
            rc.hasCustomColour   = c->hasCustomColour();
            rc.srcGainPoints     = origPts;
            rc.splitLocal        = splitLocal;
            rc.dbAtSplit         = dbAtSplit;
            d.tails.push_back({ lane, std::move(rc) });

            // 左部分にトリム (隣接)
            const double newDur = juce::jmax(0.01, dS - cS);
            c->setDuration(newDur);
            if (c->getFadeOutSecs() > newDur * 0.5)
                c->setFadeOutSecs(newDur * 0.5);
        }
    }
}

// 記録: 生存し変化したクリップ → ClipsPropertyAction、覆われたクリップ → ClipDeleteAction。
// 全て同一トランザクションなので Cmd+Z 1 回で移動・フェード同期・カット・削除が丸ごと戻る。
void TimelineView::recordDrop(DropEdit& d)
{
    std::vector<AudioClip*> dragged;
    for (auto& kv : d.preDragBounds) dragged.push_back(kv.first);
    std::vector<std::vector<juce::int64>> orderAfter;
    for (auto* lane : d.lanes) orderAfter.push_back(EditActions::LaneOrderAction::orderOf(*lane));
    if (undoManager)
    {
        std::vector<EditActions::ClipState> befores, afters;
        for (auto* lane : d.lanes)
            for (auto& cp : lane->clips)
            {
                auto* c = cp.get();
                if (d.isCovered(c)) continue;
                auto bit = d.beforeByClip.find(c);
                if (bit == d.beforeByClip.end()) continue;
                EditActions::ClipState after; after.capture(c);
                if (! bit->second.differsFrom(after, EditActions::ClipState::kRounding))
                    bit->second.restore();
                else
                {
                    befores.push_back(bit->second);
                    afters.push_back(after);
                }
            }

        if (!befores.empty() || !d.covered.empty() || !d.tails.empty())
        {
            undoManager->beginNewTransaction();
            for (size_t n = 0; n < d.lanes.size(); ++n)
                if (d.orders[n] != orderAfter[n])
                    undoManager->perform(new EditActions::LaneOrderAction(d.lanes[n], d.orders[n], orderAfter[n], editChangeCb));
            if (!befores.empty())
                undoManager->perform(new EditActions::ClipsPropertyAction(
                    std::move(befores), std::move(afters), editChangeCb,
                    clipResolver()));
            // 覆われたクリップが (別の dragged clip により) ドラッグ前にトリムされていた場合、
            // ClipDeleteAction はその時点のインスタンスを退避するため、削除前に before 状態へ
            // 戻しておくと undo で元の形状のまま復活する (削除されるので最終状態には影響しない)。
            for (auto& hit : d.covered)
            {
                auto bit = d.beforeByClip.find(hit.second);
                if (bit != d.beforeByClip.end()) bit->second.restore();
            }
            for (auto& hit : d.covered)
                undoManager->perform(new EditActions::ClipDeleteAction(
                    hit.first, hit.second, editChangeCb));
            // 内包クリップを分割した右側末尾を追加 (色/カーブ/エンベロープ引き継ぎは makeSplitTail)
            for (auto& [lane, tail] : d.tails)
                if (auto* tr = trackOf(lane)) addSplitTail(lane, tail, *tr);
            for (size_t n = 0; n < d.lanes.size(); ++n) keepCrossfades(d.lanes[n], d.crossfades[n], dragged);
        }
    }
    else
    {
        // undoManager 無し (テスト等のフォールバック): 覆われたクリップを直接除去
        for (auto& hit : d.covered)
        {
            auto& clips = hit.first->clips;
            clips.erase(std::remove_if(clips.begin(), clips.end(),
                [&](const std::unique_ptr<AudioClip>& c){ return c.get() == hit.second; }),
                clips.end());
        }
        // 内包分割の右側末尾を直接追加 (makeSplitTail が undoManager 無しも処理)
        for (auto& [lane, tail] : d.tails)
            if (auto* tr = trackOf(lane)) addSplitTail(lane, tail, *tr);
        if (editChangeCb) editChangeCb();
    }
}

// 覆われて削除したクリップが選択集合に残っていると、レーンから外れたクリップを
// 指す不整合な選択になる (次の Cmd+Z までクリアされない)。ここで取り除く。
void TimelineView::deselectCoveredClips(const DropEdit& d)
{
    if (d.covered.empty()) return;
    bool selectionChanged = false;
    for (auto& hit : d.covered)
    {
        if (selectedClip.clip == hit.second) { selectedClip.clear(); selectionChanged = true; }
        const auto before = extraSelections.size();
        extraSelections.erase(
            std::remove_if(extraSelections.begin(), extraSelections.end(),
                [&](const ClipRef& r){ return r.clip == hit.second; }),
            extraSelections.end());
        if (extraSelections.size() != before) selectionChanged = true;
    }
    // 選択が変わったらヘッダのトラック選択ハイライト/採用ボタン活性も更新する
    if (selectionChanged) notifySelectionChanged();
}
