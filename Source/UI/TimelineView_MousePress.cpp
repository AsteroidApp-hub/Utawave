// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形の上でマウスを押した時の処理。何を掴んだかを決め、動かす前の状態を控える

#include "TimelineView.h"
#include "../Localisation.h"

// クリップのこの場所を押すと何を掴むか (カーソルの形もこれで決まる)
TimelineView::DragMode TimelineView::getDragMode(const ClipRef& ref, int mouseX, int mouseY) const
{
    if (!ref.valid()) return DragMode::None;

    const double bps = bpm / 60.0;
    const int cx = clipLeftX(*ref.clip);
    const int cw = clipWidthPx(*ref.clip);

    // クリップ上端の Y を計算してチップ領域を検出
    const auto row       = laneRow(ref.trackIdx, ref.laneIdx);
    const int  clipTopY  = row.top + 1;

    // クリップ上部 12px がフェードチップヒットエリア
    if (mouseY >= clipTopY && mouseY < clipTopY + 12)
    {
        int fiPx    = (int)(ref.clip->getFadeInSecs()  * bps * pixelsPerBeat);
        int foPx    = (int)(ref.clip->getFadeOutSecs() * bps * pixelsPerBeat);
        int fiChipX = cx + fiPx;
        int foChipX = cx + cw - foPx;

        if (std::abs(mouseX - fiChipX) <= kHandleHitPx) return DragMode::FadeIn;
        if (std::abs(mouseX - foChipX) <= kHandleHitPx) return DragMode::FadeOut;
    }

    // クロスフェード境界ハンドル（XFADE ON 時、全高さで有効）
    if (appSettings.autoCrossfade)
    {
        auto* lane = ref.track->getLane(ref.laneIdx);
        if (lane)
        {
            // 左隣クリップ（異ファイル）が接触 → このクリップの FadeIn 境界
            for (auto& cPtr : lane->clips)
            {
                auto* nb = cPtr.get();
                if (nb == ref.clip || AudioClip::isSameContinuousAudio(*nb, *ref.clip)) continue;
                if (std::abs(nb->getEndPosition() - ref.clip->getStartPosition()) > 0.002) continue;

                int boundary = (int)((ref.clip->getStartPosition() + ref.clip->getFadeInSecs())
                                     * bps * pixelsPerBeat - scrollX);
                if (std::abs(mouseX - boundary) <= kHandleHitPx) return DragMode::FadeIn;
            }
            // 右隣クリップ（異ファイル）が接触 → このクリップの FadeOut 境界
            for (auto& cPtr : lane->clips)
            {
                auto* nb = cPtr.get();
                if (nb == ref.clip || AudioClip::isSameContinuousAudio(*nb, *ref.clip)) continue;
                if (std::abs(nb->getStartPosition() - ref.clip->getEndPosition()) > 0.002) continue;

                int boundary = (int)((ref.clip->getEndPosition() - ref.clip->getFadeOutSecs())
                                     * bps * pixelsPerBeat - scrollX);
                if (std::abs(mouseX - boundary) <= kHandleHitPx) return DragMode::FadeOut;
            }
        }
    }

    // 下側の角 = タイムストレッチ (左右端のリサイズ域の下部・上部はフェード三角と対になる)
    {
        const int bottomY = row.bottom() - 2;
        // ARA 適用中はファイルを差し替える伸縮を出さない (キー変更と同じ。差し替えると ARA の修正が外れる)
        if (timeStretchEnabled && ! ref.clip->getAra().isActive() && cw >= 24 && bottomY - clipTopY >= 24
            && mouseY >= bottomY - kStretchHitPx && mouseY <= bottomY + 1)
        {
            if (mouseX <= cx + 10)      return DragMode::StretchLeft;
            if (mouseX >= cx + cw - 10) return DragMode::StretchRight;
        }
    }

    // 左右端 8px がリサイズエリア（クリップ幅が 20px 以上のとき有効）
    if (cw >= 20)
    {
        if (mouseX <= cx + 8)      return DragMode::ResizeLeft;
        if (mouseX >= cx + cw - 8) return DragMode::ResizeRight;
    }

    // 左下ゲインウィジェット（常時）
    const int clipBottomY = row.bottom() - 2;
    if (cw >= 70 && (clipBottomY - clipTopY) >= 30)
    {
        juce::Rectangle<int> gWidget { cx + 4, clipBottomY - 13, 56, 12 };
        if (gWidget.contains(mouseX, mouseY))
            return DragMode::Gain;
    }

    // GAIN ON 時: ブレークポイント or ゲインラインのヒット検出
    if (appSettings.showClipGain)
    {
        int clipMidY = (clipTopY + clipBottomY) / 2;
        int halfH    = (clipBottomY - clipTopY) / 2;

        // 既存ブレークポイント上か
        const auto& pts = ref.clip->getGainPoints();
        const float baseDB = juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f);
        for (size_t i = 0; i < pts.size(); ++i)
        {
            int px = cx + (int)(pts[i].time * bps * pixelsPerBeat);
            int py = clipMidY - (int)(gainLineNorm(baseDB + pts[i].dB) * halfH);
            if (std::abs(mouseX - px) <= kHandleHitPx && std::abs(mouseY - py) <= kHandleHitPx)
                return DragMode::GainPoint;
        }

        // ライン上（ポイント追加可能エリア）
        if (mouseY >= clipTopY + 14 && mouseY <= clipBottomY - 14
            && mouseX > cx + 8 && mouseX < cx + cw - 8)
            return DragMode::GainPoint;  // クリックで新規ポイント追加
    }

    // ── ツールモードに応じた挙動 ──
    switch (appSettings.toolMode)
    {
        case ToolMode::Click:
            return DragMode::Move;
        case ToolMode::Selection:
            return DragMode::Selection;
        case ToolMode::Both:
        {
            int smartMidY = (clipTopY + clipBottomY) / 2;
            if ((clipBottomY - clipTopY) >= 30 && mouseY < smartMidY)
                return DragMode::Selection;
            return DragMode::Move;
        }
    }
    return DragMode::Move;
}

// 波形クリップの右クリックメニュー。クリップの上でなければ false
bool TimelineView::openAudioClipMenu(const juce::MouseEvent& e)
{
    auto rcRef = getClipAt(e.x, e.y);
    if (rcRef.valid())
    {
        // メニュー表示は callAsync で 1 フレーム遅延させる。macOS では mouseDown 内で
        // 同期表示すると、直後の rightMouseUp や別ウィンドウから戻った直後のアクティベート
        // クリックが開いたばかりのモーダルを即閉じし、「右クリックメニューが出たり出なかったり」
        // になる。イベント対を drain してから開くことで安定する (MIDI/ルーラーも同様)
        juce::MouseEvent me = e;
        juce::MessageManager::callAsync(
            [safe = juce::Component::SafePointer<TimelineView>(this), rcRef, me]
            {
                if (auto* tv = safe.getComponent())
                    if (tv->clipStillExists(rcRef.clip))
                        tv->showAudioClipContextMenu(rcRef, me);
            });
        return true;
    }
    return false;
}

// 空白部クリック (Alt = 分割モードなので空白では何もしない)。
// Cmd は「グリッドスナップの一時解除」修飾として通す (Cmd+ドラッグで自由位置の範囲選択)
void TimelineView::pressOnEmptyArea(const juce::MouseEvent& e)
{
    // 範囲ツール (Selection or Both) なら時間範囲選択を開始
    if (appSettings.toolMode == ToolMode::Selection
        || appSettings.toolMode == ToolMode::Both)
    {
        // クリップ未選択でも DragMode::Selection を発動
        clearAllSelections();
        dragMode = DragMode::Selection;
        // 空エリアの場合はフォーカスレーンを y 位置から推定
        int trackIdx = -1, laneIdx = 0;
        rowUnder(e.y, trackIdx, laneIdx);
        selectionFocusTrackIdx    = trackIdx;
        selectionFocusLaneIdx     = laneIdx;
        selectionFocusTrackEndIdx = -1;   // 新しいドラッグはスパンを畳んで開始
        selectionFocusLaneEndIdx  = -1;
        // 既存範囲はクリア（mouseDrag で新規設定される）
        if (loopEndTV > loopStartTV + 0.001 && onSetSelectionRange)
            onSetSelectionRange(0.0, 0.0);
        // 再生バー追従 (Cmd 押下中はスナップを一時解除)
        if (appSettings.playheadFollowsSelection && onSeek)
            onSeek(e.mods.isCommandDown() ? dragStartSecs : snapTime(dragStartSecs));
        repaint();
        return;
    }

    // それ以外 → ラバーバンド（クリップ複数選択）
    clearAllSelections();
    rubberBandActive = true;
    rubberBandStart = { e.x, e.y };
    rubberBandEnd   = { e.x, e.y };
    repaint();
}

// Shift+Click → 追加選択（プライマリ単一選択を維持しつつ、複数選択に追加）
void TimelineView::toggleClipSelection(const ClipRef& ref)
{
    if (!selectedClip.valid())
    {
        selectedClip = ref;
    }
    else if (selectedClip.clip == ref.clip)
    {
        // 既に primary → 何もしない
    }
    else
    {
        // 既に extra にあるなら除去（トグル）、なければ追加
        bool found = false;
        for (auto it = extraSelections.begin(); it != extraSelections.end(); ++it)
            if (it->clip == ref.clip) { extraSelections.erase(it); found = true; break; }
        if (!found) extraSelections.push_back(ref);
    }
    dragMode = DragMode::None;
    notifySelectionChanged();  // Shift+クリックで primary が変わる場合があるため
    repaint();
}

// 重なりの X を掴む。掴める X の上でなければ false
bool TimelineView::grabCrossfade(const juce::MouseEvent& e, const ClipRef& ref)
{
    const double bps_ = bpm / 60.0;
    auto* lane = ref.track->getLane(ref.laneIdx);
    if (lane == nullptr) return false;
    for (auto& cPtr : lane->clips)
    {
        auto* nb = cPtr.get();
        if (nb == ref.clip) continue;

        // ref と nb の overlap を計算 (双方向対応)
        const double rS = ref.clip->getStartPosition();
        const double rE = ref.clip->getEndPosition();
        const double nS = nb->getStartPosition();
        const double nE = nb->getEndPosition();
        const double overlap = juce::jmin(rE, nE) - juce::jmax(rS, nS);
        if (overlap <= kOverlapEpsilonSecs) continue;

        // 左右を確定 (smaller start = clipA = 左, larger start = clipB = 右)
        AudioClip* clipA = (rS <= nS) ? ref.clip : nb;
        AudioClip* clipB = (rS <= nS) ? nb       : ref.clip;
        const double overlapStart = clipB->getStartPosition();
        const double overlapEnd   = clipA->getEndPosition();

        // 同一連続音声 (Alt+Click 分割) のクロスフェードも、描画 (drawCrossfadeOverlay)
        // と同じく選択/移動を許可する (#I2 撤去)。これをしないと「X は描かれるのに掴むと
        // クリップが選ばれてしまう」不整合になる (分割片同士のクロスフェードで発生していた)。
        // 描画と同じ条件でのみクロスフェード選択を許可する (#L3)。X が見えない
        // 重なりを誤って「クロスフェード」として掴めてしまうのを防ぐ。
        if (!isCrossfadeInteractive(clipA, clipB)) continue;

        int xL = (int)(overlapStart * bps_ * pixelsPerBeat - scrollX);
        int xR = (int)(overlapEnd   * bps_ * pixelsPerBeat - scrollX);

        // 右端 = clipA の終わり / 左端 = clipB の始まり / 間 = 重なりごと動かす
        DragMode mode = DragMode::None;
        if      (std::abs(e.x - xR) <= kXfadeHandleHitPx)                                 mode = DragMode::CrossfadeRight;
        else if (std::abs(e.x - xL) <= kXfadeHandleHitPx)                                 mode = DragMode::CrossfadeLeft;
        else if (e.x > xL + kXfadeHandleHitPx && e.x < xR - kXfadeHandleHitPx)            mode = DragMode::CrossfadeCenter;
        if (mode == DragMode::None) continue;

        selectedCrossfade.clipA = clipA;
        selectedCrossfade.clipB = clipB;
        selectedClip.clear();
        crossfadeNeighbor = clipA;
        clipOrigStart     = clipB->getStartPosition();
        clipOrigEnd       = clipA->getEndPosition();
        clipBOrigEnd      = clipB->getEndPosition();
        origFileOffset    = clipB->getFileOffset();
        dragMode          = mode;
        // どの掴み方でも両方のフェードが変わるので、両方を控える (片方だけだと Undo で左右非対称になる)
        preDragStates.clear();
        for (auto* c : { clipA, clipB })
        {
            EditActions::ClipState s; s.capture(c);
            preDragStates.push_back(s);
        }
        repaint();
        return true;
    }
    return false;
}

// 押したクリップを選ぶ (何も無い所なら選択を外す)
void TimelineView::selectPressedClip(const ClipRef& ref)
{
    // ── Phase 2: 通常のクリップ選択 ──
    // 既に複数選択中のクリップをドラッグした場合は selection を維持
    bool clickedClipInSelection = ref.valid() && isClipInSelection(ref.clip);
    if (!clickedClipInSelection)
    {
        // 別のクリップ（または空白）をクリック → selection をリセット
        extraSelections.clear();
        selectedClip = ref;
    }
    else if (selectedClip.clip != ref.clip)
    {
        // つかんだクリップを主選択にする (ドラッグは主選択を基準に動かすので、入れ替えないと
        // つかんでいないクリップが、つかんだクリップの位置へ飛んでしまう)
        for (auto& r : extraSelections)
            if (r.clip == ref.clip) { std::swap(r, selectedClip); break; }
    }

    // クリップのクリックで選択範囲（loop range）もクリア。
    // clickedClipInSelection (= 範囲が乗っている選択中クリップの別位置を再クリック) の場合も
    // 解除する。これをしないと「同じ波形の他の場所をクリックしても範囲が消えない」不具合になる。
    // 上半分の Selection ドラッグなら直後の mouseDrag で新しい範囲が即座に再設定される。
    if (ref.valid() && (loopEndTV > loopStartTV + 0.001))
    {
        if (onSetSelectionRange) onSetSelectionRange(0.0, 0.0);
        selectionFocusTrackIdx    = -1;
        selectionFocusLaneIdx     = -1;
        selectionFocusTrackEndIdx = -1;
        selectionFocusLaneEndIdx  = -1;
    }
    notifySelectionChanged();  // 選択クリップ確定 → ヘッダの採用ボタン活性を更新
}

// 範囲選択の始まりの行を決め、設定が ON なら再生バーを動かす
void TimelineView::seekOnPress(const juce::MouseEvent& e, const ClipRef& ref)
{
    // 範囲選択ドラッグはクリックしたクリップの (track, lane) をフォーカス対象に
    if (dragMode == DragMode::Selection)
    {
        selectionFocusTrackIdx    = ref.trackIdx;
        selectionFocusLaneIdx     = ref.laneIdx;
        selectionFocusTrackEndIdx = -1;   // 新しいドラッグはスパンを畳んで開始
        selectionFocusLaneEndIdx  = -1;
        // 再生バー追従: ドラッグ開始位置にシーク (Cmd 押下中はスナップを一時解除)
        if (appSettings.playheadFollowsSelection && onSeek)
            onSeek(e.mods.isCommandDown() ? dragStartSecs : snapTime(dragStartSecs));
    }
    // クリップを単純にクリック（Move/Selection以外の通常選択）した場合も、
    // 設定が ON なら再生バーをクリップ先頭に移動
    else if (appSettings.playheadFollowsSelection && onSeek
             && ref.valid() && dragMode == DragMode::Move)
    {
        onSeek(ref.clip->getStartPosition());
    }
}

// レーンの並びの最後 (= いちばん手前) へ移す
void TimelineView::bringToFront(Lane* lane, AudioClip* clip)
{
    if (lane == nullptr || clip == nullptr) return;
    auto& clips = lane->clips;
    for (auto it = clips.begin(); it != clips.end(); ++it)
    {
        if (it->get() == clip)
        {
            auto ptr = std::move(*it);
            clips.erase(it);
            clips.push_back(std::move(ptr));
            return;
        }
    }
}

// Move / Resize ドラッグ開始時、対象クリップを lane の末尾へ移動して描画順を上に。
// (ドラッグ中も他クリップの上に表示される)
void TimelineView::raisePressedClips(const ClipRef& ref)
{
    // 離した時に restorePreDragOrder で戻す
    preDragOrder.clear();
    auto rememberOrder = [this](Lane* lane)
    {
        if (lane == nullptr) return;
        for (auto& po : preDragOrder) if (po.first == lane) return;
        std::vector<AudioClip*> order;
        for (auto& cp : lane->clips) order.push_back(cp.get());
        preDragOrder.push_back({ lane, std::move(order) });
    };
    rememberOrder(ref.lane);
    for (auto& r : extraSelections) rememberOrder(r.lane);
    bringToFront(ref.lane, ref.clip);
    for (auto& r : extraSelections) bringToFront(r.lane, r.clip);
}

// GainPoint モード: 既存ポイントクリック or ライン上の新規追加。
// ここで完結したら true / 点を掴んだ (続けてドラッグする) なら false
bool TimelineView::pressOnGainLine(const juce::MouseEvent& e, const ClipRef& ref)
{
    const double bps_ = bpm / 60.0;
    auto& pts = ref.clip->getGainPointsRW();

    // クリップ座標
    const auto row2 = laneRow(ref.trackIdx, ref.laneIdx);
    int clipTopY2  = row2.top + 1;
    int clipBotY2  = row2.bottom() - 2;
    int clipMidY2  = (clipTopY2 + clipBotY2) / 2;
    int halfH2     = (clipBotY2 - clipTopY2) / 2;
    int cx2        = clipLeftX(*ref.clip);

    // 既存ポイントヒット
    const float baseDB = juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f);
    int hitIndex = -1;
    for (size_t i = 0; i < pts.size(); ++i)
    {
        int px = cx2 + (int)(pts[i].time * bps_ * pixelsPerBeat);
        int py = clipMidY2 - (int)(gainLineNorm(baseDB + pts[i].dB) * halfH2);
        if (std::abs(e.x - px) <= kHandleHitPx && std::abs(e.y - py) <= kHandleHitPx) { hitIndex = (int)i; break; }
    }

    // Option+クリック = 削除
    if (hitIndex >= 0 && e.mods.isAltDown())
    {
        // Undo 用に状態保存
        preDragStates.clear();
        EditActions::ClipState s; s.capture(ref.clip);
        preDragStates.push_back(s);
        pts.erase(pts.begin() + hitIndex);
        // すぐに Undo アクション作成
        commitClipEdit(ref.clip);
        dragMode = DragMode::None;
        repaint();
        return true;
    }

    if (hitIndex >= 0)
    {
        // 既存ポイントをドラッグ
        draggedGainPointIdx = hitIndex;
    }
    else
    {
        // ライン上クリック → 新規ポイント追加（既存エンベロープのdBを維持）
        // Undo 用に追加前の状態を記録 (削除と同じ作法。これが無いと追加だけ Undo できない)
        preDragStates.clear();
        EditActions::ClipState s; s.capture(ref.clip);
        preDragStates.push_back(s);

        double timeInClip = juce::jlimit(0.0, ref.clip->getDuration(),
                                          dragStartSecs - ref.clip->getStartPosition());
        // 現在のラインの上に置く（クリックYは無視）。ポイントの値はクリップゲインに掛かる
        // 増減なので、最初の 1 点は 0 dB = 足しただけでは音量が変わらない
        const float dB = ref.clip->getEnvelopeDBAt(timeInClip);
        size_t insertAt = 0;
        while (insertAt < pts.size() && pts[insertAt].time < timeInClip) ++insertAt;
        pts.insert(pts.begin() + insertAt, GainPoint { timeInClip, dB });
        commitClipEdit(ref.clip);
        // ドラッグせず、追加だけ。再クリックで掴んで調整する流れ
        draggedGainPointIdx = -1;
        dragMode            = DragMode::None;
        // GAIN 編集中のポイント追加はここで完結させる。後段の分割 (Alt+クリック) へ
        // 抜けると「ポイント追加と同時にクリップ分割」が起きてしまうため return する。
        repaint();
        return true;
    }
    return false;
}

// 控えた状態 (preDragStates) → 今の状態 を 1 回の Undo として積む
void TimelineView::commitClipEdit(AudioClip* clip)
{
    if (undoManager)
    {
        std::vector<EditActions::ClipState> newStates;
        EditActions::ClipState ns; ns.capture(clip);
        newStates.push_back(ns);
        undoManager->beginNewTransaction();
        undoManager->perform(new EditActions::ClipsPropertyAction(
            std::move(preDragStates), std::move(newStates), editChangeCb, clipResolver()));
    }
    preDragStates.clear();
}

void TimelineView::rememberBeforeDrag(const ClipRef& ref)
{
    // Undo 用に編集対象クリップの状態を記録（Selection は記録不要）
    preDragStates.clear();
    extraOrigStarts.clear();
    if (dragMode != DragMode::None && dragMode != DragMode::CrossfadeRight
        && dragMode != DragMode::Selection)
    {
        EditActions::ClipState s;
        s.capture(ref.clip);
        preDragStates.push_back(s);

        // Move モードで複数選択がある場合、追加クリップの状態も記録
        if (dragMode == DragMode::Move)
        {
            for (auto& er : extraSelections)
            {
                EditActions::ClipState es; es.capture(er.clip);
                preDragStates.push_back(es);
                extraOrigStarts.push_back(er.clip->getStartPosition());
            }
        }
    }
}

// Alt+Click (Mac は Option) = クリップ分割
void TimelineView::splitPressedClip(const ClipRef& ref)
{
    double splitSecs = dragStartSecs;
    double cs = ref.clip->getStartPosition();
    double ce = ref.clip->getEndPosition();

    restorePreDragOrder();   // 掴むために手前へ出した分を戻してから切る
    if (splitSecs > cs + 0.01 && splitSecs < ce - 0.01)
    {
        const auto beforeCut = CrossfadeKeeper::find(*ref.lane);
        auto& fmt   = ref.track->getFormatManager();
        auto& cache = ref.track->getThumbnailCache();

        if (undoManager)
        {
            undoManager->beginNewTransaction();
            // editBeforeChangeCb (= audioEngine.clearPlayback) を渡す。これを渡さないと
            // 再生中に Alt+Click 分割を Undo した際、left/right 破棄と invalidatePlayback の
            // 間にオーディオスレッドが破棄済み AudioClip を読む UAF の窓が開く。
            undoManager->perform(new EditActions::ClipSplitAction(
                ref.lane, ref.clip, splitSecs, fmt, cache, editChangeCb, editBeforeChangeCb));
            keepCrossfades(ref.lane, beforeCut);
        }
        else
        {
            auto* left = ref.lane->addClip(ref.clip->getFile(), cs,
                                            splitSecs - cs, fmt, cache);
            if (left) { left->setFileOffset(ref.clip->getFileOffset()); left->setStretch(ref.clip->getStretch()); left->setAra(ref.clip->getAra()); }
            auto* right = ref.lane->addClip(ref.clip->getFile(), splitSecs,
                                             ce - splitSecs, fmt, cache);
            if (right) { right->setFileOffset(ref.clip->getFileOffset() + (splitSecs - cs)); right->setStretch(ref.clip->getStretch()); right->setAra(ref.clip->getAra()); }
            auto& clips = ref.lane->clips;
            clips.erase(std::remove_if(clips.begin(), clips.end(),
                [&](const auto& c){ return c.get() == ref.clip; }), clips.end());
        }

        selectedClip.clear();
    }
    // Alt はカット専用モード。分割できない位置 (クリップ端付近など) でも、getDragMode が
    // 返した Resize/Move が dragMode に残っていると後続の mouseDrag が誤ってリサイズ/移動して
    // しまうため、分割の成否に関わらず必ず dragMode を無効化してから抜ける。
    preDragStates.clear();
    dragMode = DragMode::None;
    repaint();
}
