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
    const auto ref = getClipAt(e.x, e.y);
    const bool alt = e.mods.isAltDown();   // Option = 切る / 描く。端や角は掴まない

    // マウスの載っているクリップと、掴める角 (フェード / 伸縮) を強調する。変わった時だけ描き直す
    auto handle = alt ? DragMode::None : getDragMode(ref, e.x, e.y);
    if (handle != DragMode::FadeIn && handle != DragMode::FadeOut
        && handle != DragMode::StretchLeft && handle != DragMode::StretchRight)
        handle = DragMode::None;
    if (ref.clip != hoveredClip || handle != hoveredHandle)
    {
        hoveredClip   = ref.clip;
        hoveredHandle = handle;
        repaint();
    }
    setCutLine(alt && ref.valid(), e.x);
    setMouseCursor(cursorAt(e, ref));
}

// Option を押している間、切る位置に線を出す
void TimelineView::setCutLine(bool shown, int x)
{
    if (shown == showCutLine && (! shown || x == cutLineX)) return;
    const auto strip = [this] { repaint(cutLineX - 5, 0, 10, getHeight()); };
    if (showCutLine) strip();   // 前の線を消す
    showCutLine = shown;
    cutLineX    = x;
    if (showCutLine) strip();
}

// ここを押すと何ができるかを示すカーソル
juce::MouseCursor TimelineView::cursorAt(const juce::MouseEvent& e, const ClipRef& ref) const
{
    using Cursor = juce::MouseCursor;
    if (e.mods.isAltDown())
    {
        int index = -1;
        return ref.valid() || midiTrackAtY(e.y, index) != nullptr ? Cursor::CrosshairCursor : Cursor::NormalCursor;
    }
    if (const auto midi = getMidiClipAt(e.x, e.y); midi.clip != nullptr)
        return midi.leftEdge || midi.rightEdge ? Cursor::LeftRightResizeCursor
             : midi.isHeader                   ? Cursor::DraggingHandCursor
                                               : Cursor::NormalCursor;
    if (! ref.valid()) return Cursor::NormalCursor;

    auto mode = crossfadeAt(ref, e.x).mode;
    if (mode == DragMode::None) mode = getDragMode(ref, e.x, e.y);
    switch (mode)
    {
        case DragMode::FadeIn:
        case DragMode::FadeOut:
        case DragMode::ResizeLeft:
        case DragMode::ResizeRight:
        case DragMode::CrossfadeLeft:
        case DragMode::CrossfadeRight: return Cursor::LeftRightResizeCursor;
        case DragMode::StretchLeft:    return Cursor::BottomLeftCornerResizeCursor;
        case DragMode::StretchRight:   return Cursor::BottomRightCornerResizeCursor;
        case DragMode::Gain:           return Cursor::UpDownResizeCursor;
        case DragMode::Selection:      return Cursor::IBeamCursor;
        default:                       return Cursor::DraggingHandCursor;
    }
}

void TimelineView::mouseExit(const juce::MouseEvent&)
{
    setCutLine(false, 0);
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
    selection.crossfade = {};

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
        && !selection.primary.valid() && !selection.crossfade.valid() && !crossfadeNeighbor)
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
        case DragMode::FadeIn:          selection.primary.clip->setFadeInSecs (juce::jmax(0.0, origFadeIn  + (step.jitter ? 0.0 : step.delta))); break;
        case DragMode::FadeOut:         selection.primary.clip->setFadeOutSecs(juce::jmax(0.0, origFadeOut - (step.jitter ? 0.0 : step.delta))); break;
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

    if (dragMode == DragMode::Move && selection.primary.valid() && dropOnOtherRow(e.y)) return;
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

    selection.clear();
    if (range.exists() && onSetSelectionRange)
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
            selection.primary = swipeClickRef;
            selection.notify();
        }
        repaint();
        return;
    }

    double t1 = 0.0, t2 = 0.0;
    swipeRange(t1, t2);
    if (auto* lane = track->getLane(swipeLaneIdx); lane != nullptr && t2 > t1 + 0.01)
        afterTake(TakeCommands::promote(session, track, lane, t1, t2));
    repaint();
}
