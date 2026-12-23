// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// タイムラインのマウス操作の入口。何が起きたかを見分けて、受け持つ関数へ渡す
//   押した時     → TimelineView_MousePress.cpp
//   動かしている間 → TimelineView_MouseDrag.cpp
//   離した時     → TimelineView_MouseRelease.cpp
//   MIDI の上    → TimelineView_MouseMidi.cpp
// ホイールとスワイプ・コンピングはこのファイル

#include "TimelineView.h"
#include "../Localisation.h"
#include "../AppColours.h"

void TimelineView::mouseMove(const juce::MouseEvent& e)
{
    // フェードハンドルのホバー強調用: 現在マウスが乗っている AudioClip と、
    // カーソルが当たっているフェードハンドル (FadeIn / FadeOut) を記録。
    // 変化したときだけ repaint (クリップ境界 / ハンドル境界を跨いだ瞬間のみ)。
    {
        auto hr = getClipAt(e.x, e.y);
        AudioClip* nowHover  = hr.valid() ? hr.clip : nullptr;
        DragMode   nowHandle = DragMode::None;
        // Alt (カット / ペンシル) 中は別モードなのでハンドル判定しない
        if (hr.valid() && !e.mods.isAltDown())
        {
            auto dm = getDragMode(hr, e.x, e.y);
            if (dm == DragMode::FadeIn || dm == DragMode::FadeOut
                || dm == DragMode::StretchLeft || dm == DragMode::StretchRight)
                nowHandle = dm;
        }
        if (nowHover != hoveredClip || nowHandle != hoveredHandle)
        {
            hoveredClip   = nowHover;
            hoveredHandle = nowHandle;
            repaint();
        }
    }

    // MIDI クリップ上のカーソル (端=リサイズ / タイトル=ハンド)。
    // Alt (カット/ペンシル) 中はここで早期 return せず、下の Alt ブロックで
    // 十字カーソル (カット可) を出す。
    if (auto mh = getMidiClipAt(e.x, e.y); mh.clip != nullptr && !e.mods.isAltDown())
    {
        if (mh.leftEdge || mh.rightEdge)
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        else if (mh.isHeader)
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        else
            setMouseCursor(juce::MouseCursor::NormalCursor);
        showCutLine = false;
        return;
    }

    // MIDI トラックの空きエリア + Option → ペンシル (十字カーソル)
    if (e.mods.isAltDown())
    {
        int mti = -1;
        if (midiTrackAtY(e.y, mti) != nullptr)
        {
            setMouseCursor(juce::MouseCursor::CrosshairCursor);
            showCutLine = false;
            return;
        }
    }

    auto ref = getClipAt(e.x, e.y);

    // Alt (Mac は Option) ホールド = ハサミ（カット）モード
    if (e.mods.isAltDown())
    {
        showCutLine = ref.valid();
        cutLineX    = e.x;
        setMouseCursor(ref.valid() ? juce::MouseCursor::CrosshairCursor
                                   : juce::MouseCursor::NormalCursor);
        return;
    }

    showCutLine = false;

    if (!ref.valid())
    {
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    // クロスフェードハンドルのカーソル検出 (双方向: ref が左でも右でも検出)
    {
        const double bps_ = bpm / 60.0;
        auto* lane = ref.track->getLane(ref.laneIdx);
        if (lane)
        {
            for (auto& cPtr : lane->clips)
            {
                auto* nb = cPtr.get();
                if (nb == ref.clip) continue;
                const double rS = ref.clip->getStartPosition();
                const double rE = ref.clip->getEndPosition();
                const double nS = nb->getStartPosition();
                const double nE = nb->getEndPosition();
                const double overlap = juce::jmin(rE, nE) - juce::jmax(rS, nS);
                if (overlap <= kOverlapEpsilonSecs) continue;

                AudioClip* clipA = (rS <= nS) ? ref.clip : nb;
                AudioClip* clipB = (rS <= nS) ? nb       : ref.clip;
                // 同一連続音声 (Alt+Click 分割) のクロスフェードも、描画 (drawCrossfadeOverlay)
                // と同じく扱う (#I2 撤去)。既定 Linear は gainA+gainB=1 で完全再構成されコームが
                // 出ないため、選択/移動カーソルも許可する (描画が X を出すのに掴めない不整合を防ぐ)。
                // 描画と同じ条件でのみクロスフェードとして扱う (#L3)。X が見えない
                // (autoCrossfade OFF かつ両フェードが小の単なる重なり) ときはカーソルを変えない。
                if (!isCrossfadeInteractive(clipA, clipB)) continue;
                const int xL = (int)(clipB->getStartPosition() * bps_ * pixelsPerBeat - scrollX);
                const int xR = (int)(clipA->getEndPosition()   * bps_ * pixelsPerBeat - scrollX);

                if (std::abs(e.x - xL) <= kXfadeHandleHitPx || std::abs(e.x - xR) <= kXfadeHandleHitPx)
                {
                    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
                    return;
                }
                if (e.x > xL + kXfadeHandleHitPx && e.x < xR - kXfadeHandleHitPx)
                {
                    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
                    return;
                }
            }
        }
    }

    switch (getDragMode(ref, e.x, e.y))
    {
        case DragMode::FadeIn:
        case DragMode::FadeOut:
        case DragMode::ResizeLeft:
        case DragMode::ResizeRight:
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); break;
        case DragMode::StretchLeft:
            setMouseCursor(juce::MouseCursor::BottomLeftCornerResizeCursor); break;
        case DragMode::StretchRight:
            setMouseCursor(juce::MouseCursor::BottomRightCornerResizeCursor); break;
        case DragMode::Gain:
            setMouseCursor(juce::MouseCursor::UpDownResizeCursor); break;
        case DragMode::Selection:
            setMouseCursor(juce::MouseCursor::IBeamCursor); break;
        default:
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);   break;
    }
}

void TimelineView::mouseExit(const juce::MouseEvent&)
{
    showCutLine = false;
    if (hoveredClip != nullptr || hoveredHandle != DragMode::None)
    {
        hoveredClip   = nullptr;
        hoveredHandle = DragMode::None;
        repaint();
    }
}

void TimelineView::mouseDown(const juce::MouseEvent& e)
{
    mouseDownContentX = e.x + scrollX;
    preDragOrder.clear();

    // クリップ名編集中なら、別箇所のクリックで確定して閉じる
    if (nameEditor != nullptr && !nameEditor->getBounds().contains(e.x, e.y))
        finishNameEditing(true);

    if (pressOnMidi(e)) return;
    if (e.mods.isRightButtonDown() && openAudioClipMenu(e)) return;

    if (isShowing() || isOnDesktop()) grabKeyboardFocus();   // 画面に載せないテストでは呼ばない
    selectedCrossfade.clear();

    auto ref = getClipAt(e.x, e.y);
    const double bps = bpm / 60.0;
    dragStartSecs = (e.x + scrollX) / (bps * pixelsPerBeat);

    if (swipeCompEnabled && beginSwipeComp(e, ref))
        return;

    const bool shift = e.mods.isShiftDown(), cmd = e.mods.isCommandDown(), alt = e.mods.isAltDown();
    if (! ref.valid() && ! shift && ! alt)       { pressOnEmptyArea(e);     return; }
    if (ref.valid() && shift && ! cmd && ! alt)  { toggleClipSelection(ref); return; }
    if (ref.valid() && ! cmd && ! alt && grabCrossfade(e, ref)) return;

    selectPressedClip(ref);
    if (!ref.valid()) { repaint(); return; }

    crossfadeNeighbor = nullptr;
    draggedGainPointIdx = -1;
    dragMode          = getDragMode(ref, e.x, e.y);

    if (dragMode == DragMode::StretchLeft || dragMode == DragMode::StretchRight)
    {
        beginClipStretch(ref, dragMode == DragMode::StretchLeft);
        dragMode = DragMode::None;
        return;
    }

    seekOnPress(e, ref);
    clipOrigStart     = ref.clip->getStartPosition();
    clipOrigEnd       = ref.clip->getEndPosition();
    origFadeIn        = ref.clip->getFadeInSecs();
    origFadeOut       = ref.clip->getFadeOutSecs();
    origFileOffset    = ref.clip->getFileOffset();
    origClipGain      = ref.clip->getGain();

    if (dragMode == DragMode::Move || dragMode == DragMode::ResizeLeft || dragMode == DragMode::ResizeRight)
        raisePressedClips(ref);
    if (dragMode == DragMode::GainPoint && pressOnGainLine(e, ref)) return;
    rememberBeforeDrag(ref);
    if (alt) splitPressedClip(ref);
    repaint();
}

void TimelineView::mouseDrag(const juce::MouseEvent& e)
{
    if (stretchActive)
    {
        updateClipStretch(e);
        return;
    }

    if (swipeActive)
    {
        swipeCurX   = e.x;
        swipeNoSnap = e.mods.isCommandDown();
        const double raw = juce::jmax(0.0, xToPosition(e.x));
        swipeCurSecs = swipeNoSnap ? raw : snapTime(raw);
        repaint();
        return;
    }

    if (dragMidi(e)) return;
    if (rubberBandActive) { dragRubberBand(e); return; }

    if (dragMode == DragMode::None) return;
    // Selection ドラッグはクリップ未選択でも空エリアから行えるよう除外
    if (dragMode != DragMode::Selection
        && !selectedClip.valid() && !selectedCrossfade.valid() && !crossfadeNeighbor)
        return;

    DragStep step;
    step.curSec = (e.x + scrollX) / (bpm / 60.0 * pixelsPerBeat);
    step.delta  = step.curSec - dragStartSecs;
    step.noSnap = e.mods.isCommandDown();
    // クリックの手ぶれ (数 px 未満の横の動き) では時刻を動かさない。動かすと、グリッドから外れて
    // 録音されたクリップが、クリックで選んだだけでグリッドへ吸着して音がずれる
    step.jitter = isClickJitter(e);

    switch (dragMode)
    {
        case DragMode::Move:            dragMove(e, step);         break;
        case DragMode::FadeIn:          selectedClip.clip->setFadeInSecs (juce::jmax(0.0, origFadeIn  + (step.jitter ? 0.0 : step.delta))); break;
        case DragMode::FadeOut:         selectedClip.clip->setFadeOutSecs(juce::jmax(0.0, origFadeOut - (step.jitter ? 0.0 : step.delta))); break;
        case DragMode::ResizeLeft:      dragResizeLeft(step);      break;
        case DragMode::ResizeRight:     dragResizeRight(step);     break;
        case DragMode::CrossfadeLeft:   dragCrossfadeLeft(step);   break;
        case DragMode::CrossfadeRight:  dragCrossfadeRight(step);  break;
        case DragMode::CrossfadeCenter: dragCrossfadeCentre(step); break;
        case DragMode::Gain:            dragGain(e);               break;
        case DragMode::GainPoint:       dragGainPoint(e, step);    break;
        case DragMode::Selection:       dragSelection(e, step);    break;
        default: break;
    }
    repaint();
}

// 掴む前の並びへ戻す。並びは重なった部分でどちらの音が聞こえるかを決めるので、掴んでいる間だけ
// 手前に出し、離したら戻す (動かした時に手前へ移すのは、Undo に積む編集として行う)
void TimelineView::restorePreDragOrder()
{
    for (auto& [lane, order] : preDragOrder)
    {
        auto indexIn = [&order = order](const std::unique_ptr<AudioClip>& c)
        { return std::find(order.begin(), order.end(), c.get()) - order.begin(); };
        std::stable_sort(lane->clips.begin(), lane->clips.end(),
                         [&](const auto& x, const auto& y) { return indexIn(x) < indexIn(y); });
    }
    preDragOrder.clear();
}

void TimelineView::mouseUp(const juce::MouseEvent& e)
{
    restorePreDragOrder();
    if (swipeActive)      { finishSwipeComp();   return; }
    if (stretchActive)    { finishClipStretch(); return; }
    if (finishMidiDrag()) return;
    if (rubberBandActive) { rubberBandActive = false; repaint(); return; }

    if (dragMode == DragMode::Move && selectedClip.valid() && dropOnOtherRow(e.y)) return;
    finishClipDrag();

    dragMode          = DragMode::None;
    showCutLine       = false;
    dragHoverTrackIdx = -1;
    dragHoverLaneIdx  = -1;
    repaint();
}

// ── スワイプ・コンピング ──
// テイクレーン上の素のドラッグ (Shift/Option なし。Cmd はスナップ一時解除) を掴む。
// フェード / リサイズ / ゲインのハンドル上は従来操作を優先する。
bool TimelineView::beginSwipeComp(const juce::MouseEvent& e, const ClipRef& ref)
{
    if (!e.mods.isLeftButtonDown() || e.mods.isShiftDown() || e.mods.isAltDown())
        return false;

    int t = -1, li = -1;
    if (! getContentArea().contains(e.x, e.y) || ! rowUnder(e.y, t, li) || li <= 0) return false;

    auto* track = trackManager.getTrack(t);
    if (track == nullptr || track->isMidiTrack() || track->isFolderTrack()
        || track->isClickTrack() || track->isAppCaptureTrack())
        return false;

    if (ref.valid() && ref.track == track && ref.laneIdx == li)
    {
        const auto dm = getDragMode(ref, e.x, e.y);
        if (dm != DragMode::None && dm != DragMode::Move && dm != DragMode::Selection)
            return false;
    }

    clearAllSelections();
    if (loopEndTV > loopStartTV + 0.001 && onSetSelectionRange)
        onSetSelectionRange(0.0, 0.0);

    swipeActive     = true;
    swipeTrack      = track;
    swipeLaneIdx    = li;
    swipeClickRef   = (ref.valid() && ref.track == track && ref.laneIdx == li) ? ref : ClipRef{};
    swipeNoSnap     = e.mods.isCommandDown();
    const double raw = juce::jmax(0.0, xToPosition(e.x));
    swipeAnchorSecs = swipeNoSnap ? raw : snapTime(raw);
    swipeCurSecs    = swipeAnchorSecs;
    swipeStartX     = swipeCurX = e.x;
    repaint();
    return true;
}

void TimelineView::swipeRange(double& t1, double& t2) const
{
    t1 = juce::jmin(swipeAnchorSecs, swipeCurSecs);
    t2 = juce::jmax(swipeAnchorSecs, swipeCurSecs);
}

void TimelineView::finishSwipeComp()
{
    swipeActive = false;
    auto* track = trackManager.indexOf(swipeTrack) >= 0 ? swipeTrack : nullptr;
    swipeTrack = nullptr;
    if (track == nullptr) { repaint(); return; }

    if (std::abs(swipeCurX - swipeStartX) < 4)
    {
        if (swipeClickRef.valid() && clipStillExists(swipeClickRef.clip))
        {
            selectedClip = swipeClickRef;
            notifySelectionChanged();
        }
        repaint();
        return;
    }

    double t1 = 0.0, t2 = 0.0;
    swipeRange(t1, t2);
    if (auto* lane = track->getLane(swipeLaneIdx); lane != nullptr && t2 > t1 + 0.01)
        promoteRangeToLane0(track, lane, t1, t2);
    repaint();
}
