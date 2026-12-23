// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールのマウス操作。押した場所 (Zone) で何を始めるかが決まり (press…)、始めたこと (DragMode) ごとに
// 動かしている間の処理 (drag…) があり、離した所で確定する。掴むものを増やす時は、この 3 つに 1 つずつ足す。

#include "PianoRollEditor.h"
#include "../CallLater.h"
#include "../AppColours.h"

// ── どこの何か ──────────────────────────────────────────────────────────
PianoRollEditor::Zone PianoRollEditor::zoneAt(juce::Point<int> p) const
{
    if (p.y < toolbarH)                              return Zone::Toolbar;
    if (p.y < topH() && p.x >= keyboardW)            return Zone::Ruler;
    if (std::abs(p.y - laneTop()) <= kVelResizeHitPx) return Zone::LaneEdge;
    if (p.y > laneTop())                             return p.x < keyboardW ? Zone::LaneHeader : Zone::Lane;
    if (p.x < keyboardW)                             return p.y >= topH() ? Zone::Keyboard : Zone::Corner;
    return Zone::Grid;
}

bool PianoRollEditor::inGrid(juce::Point<int> p) const
{
    return zoneAt(p) == Zone::Grid;
}

PianoRollEditor::HitResult PianoRollEditor::hitTestNote(juce::Point<int> p) const
{
    if (p.y > laneTop()) return {};
    for (int i = (int) notes.size() - 1; i >= 0; --i)
    {
        const auto& n = notes[(size_t) i];
        const int x1 = timeToX(n.startSec);
        const int x2 = timeToX(n.startSec + n.durationSec);
        const int y  = pitchToY(n.pitch);
        if (p.x < x1 || p.x > x2 || p.y < y || p.y > y + pitchHeight) continue;
        const int edge = juce::jmin(6, (x2 - x1) / 3);
        return { i, p.x < x1 + edge ? HitKind::NoteLeftEdge
                  : p.x > x2 - edge ? HitKind::NoteRightEdge : HitKind::NoteBody };
    }
    return {};
}

// ── 押す ────────────────────────────────────────────────────────────────
void PianoRollEditor::mouseDown(const juce::MouseEvent& e)
{
    if (isShowing() || isOnDesktop())   // 画面に載せずに動かすテストでは呼ばない (jassert になる)
        grabKeyboardFocus();
    // ドラッグの間は Undo の確定を保留する。確定は次のメッセージで行われるため、保留しないと
    // 1 回のドラッグが細かく分かれて積まれ、Undo 1 回で全体が戻らない。mouseUp でまとめて確定する
    gestureActive = true;
    dragStart     = e.getPosition();
    dragMoved     = false;
    velocityIdx   = -1;

    const auto zone = zoneAt(dragStart);
    // 右クリックはノートの面 (下の欄との境目の手前まで) だけ。編集メニューを出す
    if (e.mods.isPopupMenu() && e.x >= keyboardW && e.y >= topH() && e.y <= laneTop())
    {
        openMenuAt(dragStart);
        return;
    }
    switch (zone)
    {
        case Zone::Toolbar:    break;   // ボタンの間のすき間
        case Zone::Ruler:      pressRuler(e.x); break;
        case Zone::LaneEdge:   dragMode = DragMode::ResizeVelocityArea; velResizeStartH = velocityH; break;
        case Zone::Keyboard:   pressKeyboard(e.y); break;
        case Zone::LaneHeader: break;
        case Zone::Lane:       pressLane(e); break;
        case Zone::Corner:     break;   // 鍵盤の上の角。裏に隠れたノートを掴まない
        case Zone::Grid:       pressGrid(e); break;
    }
}

// 選んでいないノートの上なら、そのノートだけを選び直してからメニューを出す (タイムラインと同じ)
void PianoRollEditor::openMenuAt(juce::Point<int> pos)
{
    const int idx = hitTestNote(pos).noteIdx;
    if (idx >= 0 && selected.count(idx) == 0)
    {
        selected = { idx };
        repaint();
    }
    if (! selected.empty()) showNoteContextMenu();
}

// クリック = シーク (離した時に確定) / 縦ドラッグ = 横の拡大縮小。
// すぐにシークすると、拡大しようとしただけで再生バーが飛ぶ
void PianoRollEditor::pressRuler(int x)
{
    dragMode            = DragMode::RulerDrag;
    rulerSeekArmed      = true;
    rulerZooming        = false;
    rulerZoomStartPps   = pixelsPerSec;
    rulerZoomAnchorTime = juce::jmax(0.0, xToTime(x));
    rulerZoomAnchorX    = x;
}

void PianoRollEditor::pressKeyboard(int y)
{
    dragMode      = DragMode::AuditionKey;
    auditionPitch = yToPitch(y);
    if (onPreviewNote) onPreviewNote(auditionPitch, 0.8f, true);
    repaintKeyboard();
}

void PianoRollEditor::pressLane(const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    if (ctrlLane == CtrlLane::Velocity)
    {
        if (const int bar = hitTestVelocityBar(pos); bar >= 0) beginVelocityDrag(bar, false, pos);
        else                                                   beginVelocityRamp(pos);
        return;
    }
    // Cmd = 描く / Option = 消す / 両方 = グリッドに合わせずに描く。ペンツール中は Cmd が無くても描く
    // (範囲選択は Shift+ドラッグ)。どれも押していない時は、触っただけで値が書き換わらないようにする
    const bool cmd = e.mods.isCommandDown(), alt = e.mods.isAltDown();
    if (cmd || alt || (penMode && ! e.mods.isShiftDown()))
    {
        snapshotForUndo();
        dragMode      = DragMode::DrawCtrl;
        ctrlErasing   = alt && ! cmd;
        ctrlFreeDraw  = alt && cmd;
        ctrlDragLastT = -1.0;
        applyCtrlDragPoint(pos, ctrlErasing);
    }
    else if (ctrlPointIdx = hitTestCtrlPoint(pos); ctrlPointIdx >= 0)
    {
        snapshotForUndo();
        dragMode = DragMode::MoveCtrlPoint;
        setReadout(laneValueText(ctrlLane, laneMessageValue(ctrlMsgs[(size_t) ctrlPointIdx], ctrlLane)), pos);
    }
    else
    {
        // 時間の範囲を選ぶ (Delete でまとめて消す)。動かさずに離せば選択なしに戻る
        dragMode       = DragMode::SelectCtrlRange;
        ctrlSelAnchorT = juce::jlimit(0.0, clipEndSec(), xToTime(e.x));
        ctrlSelT1      = ctrlSelT2 = ctrlSelAnchorT;
        ctrlSelActive  = true;
    }
    repaint();
}

// 掴んだ音が複数選択に入っていれば、選んだ音すべてに同じ増減をかける (元の強さを控えておく)。
// fromGrid = ノートの面で掴んだ時 (和音は下の欄の棒が重なって掴めないため)
void PianoRollEditor::beginVelocityDrag(int noteIdx, bool fromGrid, juce::Point<int> pos)
{
    snapshotForUndo();
    dragMode        = DragMode::AdjustVelocity;
    velocityIdx     = noteIdx;
    velDragFromGrid = fromGrid;
    velDragOrig.clear();
    const auto group = selected.count(noteIdx) > 0 ? selected : std::set<int> { noteIdx };
    for (int idx : group)
        if (idx >= 0 && idx < (int) notes.size()) velDragOrig.emplace_back(idx, notes[(size_t) idx].velocity);
    setReadout(velocityText(notes[(size_t) noteIdx].velocity), pos);
}

// 棒の無い所からのドラッグ = 引いた線の高さを、範囲の中の音に当てる
void PianoRollEditor::beginVelocityRamp(juce::Point<int> pos)
{
    snapshotForUndo();
    dragMode = DragMode::VelocityRamp;
    velDragOrig.clear();
    for (int i = 0; i < (int) notes.size(); ++i) velDragOrig.emplace_back(i, notes[(size_t) i].velocity);
    rampT0 = rampT1 = juce::jmax(0.0, xToTime(pos.x));
    rampV0 = rampV1 = velocityFromY(pos.y);
}

void PianoRollEditor::pressGrid(const juce::MouseEvent& e)
{
    // ノートの側を触ったら、下の欄の範囲選択は外す (残すと、ノートを選んで Delete した時に値の方が消える)
    ctrlSelActive = false;

    const auto pos = e.getPosition();
    const bool cmd = e.mods.isCommandDown(), alt = e.mods.isAltDown(), shift = e.mods.isShiftDown();
    if (const auto hit = hitTestNote(pos); hit.noteIdx >= 0)
    {
        if (alt && ! cmd)      splitNoteAt(hit.noteIdx, xToTime(e.x));
        else if (cmd && shift) beginVelocityDrag(hit.noteIdx, true, pos);
        else                   pressNote(hit, e.mods);
        return;
    }
    // ペン (Cmd を押している間は一時的にペン) = その場に音を作り、そのまま長さを決める。Shift 付きは範囲選択
    if ((penMode || cmd) && ! shift && e.x >= keyboardW && e.y >= topH())
    {
        createdNoteIdx = createNoteAt(pos);
        if (createdNoteIdx < 0) return;
        const auto& n   = notes[(size_t) createdNoteIdx];
        createdStartSec = n.startSec;
        dragMode        = DragMode::CreateNote;
        firePreview(n.pitch, n.velocity, n.durationSec);
        repaint();
        return;
    }
    // ステップ入力中は、入力する位置もここへ移す (範囲選択になっても害はない)
    if (stepMode && e.x >= keyboardW && e.y >= topH() && e.y < laneTop() && ! shift && ! cmd)
        moveStepCursor(snapTimeSecs(juce::jmax(0.0, xToTime(e.x))));

    if (! shift && ! cmd) selected.clear();
    rubberBaseSelection = selected;
    rubberBand = { e.x, e.y, 0, 0 };
    dragMode   = DragMode::RubberBand;
    repaint();
}

void PianoRollEditor::pressNote(HitResult hit, const juce::ModifierKeys& mods)
{
    const int idx = hit.noteIdx;
    if (mods.isCommandDown())
    {
        if (selected.erase(idx) == 0) selected.insert(idx);
    }
    else
    {
        if (! mods.isShiftDown() && selected.count(idx) == 0) selected.clear();
        selected.insert(idx);
    }
    snapshotForUndo();
    dragOrigNotes.clear();
    for (int i : selected) dragOrigNotes.push_back(notes[(size_t) i]);
    dragMode = hit.kind == HitKind::NoteLeftEdge  ? DragMode::ResizeLeft
             : hit.kind == HitKind::NoteRightEdge ? DragMode::ResizeRight : DragMode::MoveNotes;
    if (hit.kind == HitKind::NoteBody)
    {
        const auto& n = notes[(size_t) idx];
        firePreview(n.pitch, n.velocity, n.durationSec);
    }
    repaint();
}

// ── 動かす ──────────────────────────────────────────────────────────────
void PianoRollEditor::mouseDrag(const juce::MouseEvent& e)
{
    if (dragMode == DragMode::None) return;
    if (dragLostItsNotes()) { dragMode = DragMode::None; return; }

    const auto pos = e.getPosition();
    const int  dx = pos.x - dragStart.x, dy = pos.y - dragStart.y;
    if (std::abs(dx) >= kNoteDragStartPx || std::abs(dy) >= kNoteDragStartPx) dragMoved = true;

    switch (dragMode)
    {
        case DragMode::None:               return;
        case DragMode::MoveNotes:          dragNotes(dx, dy); break;
        case DragMode::ResizeLeft:
        case DragMode::ResizeRight:        dragNoteEdges(dx); break;
        case DragMode::CreateNote:         dragNewNote(pos); break;
        case DragMode::RubberBand:         dragRubberBand(pos); break;
        // 棒や点をクリックしただけの手ぶれでは、値も時刻も変えない (ポインタの高さへ飛んでしまう)
        case DragMode::AdjustVelocity:     if (! dragMoved) return; dragVelocity(pos, dy); break;
        case DragMode::VelocityRamp:       if (! dragMoved) return; dragVelocityRamp(pos); break;
        case DragMode::MoveCtrlPoint:      if (! dragMoved) return; dragCtrlPoint(pos, e.mods); break;
        case DragMode::DrawCtrl:           applyCtrlDragPoint(pos, ctrlErasing); break;
        case DragMode::SelectCtrlRange:
        {
            const double t = juce::jlimit(0.0, clipEndSec(), xToTime(pos.x));
            ctrlSelT1 = juce::jmin(ctrlSelAnchorT, t);
            ctrlSelT2 = juce::jmax(ctrlSelAnchorT, t);
            break;
        }
        case DragMode::AuditionKey:        dragAudition(pos.y); return;
        case DragMode::RulerDrag:          dragRuler(dx, dy); return;
        case DragMode::ResizeVelocityArea: setVelocityAreaHeight(velResizeStartH - dy); wantedVelocityH = velocityH; return;
    }
    repaint();
}

// 動かしている間に選択やノートが変わった (ステップ入力でノートが増えた等)。控えた元の値と対応が取れない
bool PianoRollEditor::dragLostItsNotes() const
{
    const int count = (int) notes.size();
    switch (dragMode)
    {
        case DragMode::MoveNotes:
        case DragMode::ResizeLeft:
        case DragMode::ResizeRight:
            return selected.size() != dragOrigNotes.size() || (! selected.empty() && *selected.rbegin() >= count);
        case DragMode::AdjustVelocity: return velocityIdx < 0 || velocityIdx >= count;
        case DragMode::CreateNote:     return createdNoteIdx < 0 || createdNoteIdx >= count;
        case DragMode::MoveCtrlPoint:  return ctrlPointIdx < 0 || ctrlPointIdx >= (int) ctrlMsgs.size();
        default:                       return false;
    }
}

void PianoRollEditor::dragNotes(int dx, int dy)
{
    if (dragOrigNotes.empty()) return;
    // 最初のノートをグリッドに合わせ、同じだけ全員を動かす。横にほとんど動かしていない時は時刻を変えない
    // (グリッドから外して弾いた音が、クリックや上下のドラッグだけで吸着してしまう)
    const double first = dragOrigNotes.front().startSec;
    double dt     = std::abs(dx) < kNoteDragStartPx ? 0.0 : snapTimeSecs(first + pixelsToSecs(dx)) - first;
    int    dPitch = -dy / pitchHeight;
    clampGroupMove(dragOrigNotes, dt, dPitch);
    size_t k = 0;
    for (int idx : selected)
    {
        const auto& orig = dragOrigNotes[k++];
        auto& n    = notes[(size_t) idx];
        n.startSec = orig.startSec + dt;
        n.pitch    = orig.pitch + dPitch;
    }
}

void PianoRollEditor::dragNoteEdges(int dx)
{
    const bool still = std::abs(dx) < kNoteDragStartPx;   // クリックの手ぶれ
    size_t k = 0;
    for (int idx : selected)
    {
        const auto& orig = dragOrigNotes[k++];
        auto& n = notes[(size_t) idx];
        n = orig;
        if (still) continue;
        const double end = orig.startSec + orig.durationSec;
        if (dragMode == DragMode::ResizeLeft)
        {
            n.startSec    = juce::jmin(snapTimeSecs(juce::jmax(0.0, orig.startSec + pixelsToSecs(dx))), end - kMinNoteSec);
            n.durationSec = juce::jmax(kMinNoteSec, end - n.startSec);
        }
        else
            n.durationSec = juce::jmax(kMinNoteSec, juce::jmin(snapTimeSecs(end + pixelsToSecs(dx)), clipEndSec()) - orig.startSec);
    }
}

void PianoRollEditor::dragNewNote(juce::Point<int> pos)
{
    auto& n = notes[(size_t) createdNoteIdx];
    const double shortest = gridOn() ? moveByBeats(createdStartSec, stepBeats(snapMode, createdStartSec)) : createdStartSec + kMinNoteSec;
    const double end      = juce::jmin(juce::jmax(snapTimeSecs(xToTime(pos.x)), shortest), clipEndSec());
    n.durationSec = juce::jmax(kMinNoteSec, end - createdStartSec);
    if (const int pitch = yToPitch(pos.y); pitch != n.pitch)
    {
        n.pitch = pitch;
        firePreview(n.pitch, n.velocity, n.durationSec);
    }
}

// 囲みに触れたノートを選ぶ (Shift 付きで始めた時は、もとの選択に足す)
void PianoRollEditor::dragRubberBand(juce::Point<int> pos)
{
    rubberBand = juce::Rectangle<int>(dragStart, pos);
    selected.clear();
    for (int i = 0; i < (int) notes.size(); ++i)
    {
        const auto& n = notes[(size_t) i];
        const int y = pitchToY(n.pitch);
        const bool touched = timeToX(n.startSec + n.durationSec) >= rubberBand.getX() && timeToX(n.startSec) <= rubberBand.getRight()
                          && y + pitchHeight >= rubberBand.getY() && y <= rubberBand.getBottom();
        if (touched || rubberBaseSelection.count(i) > 0) selected.insert(i);
    }
}

void PianoRollEditor::dragVelocity(juce::Point<int> pos, int dy)
{
    float delta = (float) -dy / 150.0f;   // ノートの面で掴んだ時: 150px で端から端まで
    if (! velDragFromGrid)
    {
        const float v = velocityFromY(pos.y);
        const auto grabbed = std::find_if(velDragOrig.begin(), velDragOrig.end(), [this](auto& o) { return o.first == velocityIdx; });
        delta = grabbed != velDragOrig.end() ? v - grabbed->second : 0.0f;
    }
    for (const auto& [idx, orig] : velDragOrig)
        if (idx >= 0 && idx < (int) notes.size())
            notes[(size_t) idx].velocity = juce::jlimit(kMinVelocity, 1.0f, orig + delta);
    setReadout(velocityText(notes[(size_t) velocityIdx].velocity), pos);
}

void PianoRollEditor::dragVelocityRamp(juce::Point<int> pos)
{
    rampT1 = juce::jmax(0.0, xToTime(pos.x));
    rampV1 = velocityFromY(pos.y);
    // 線を戻して範囲から外れた音は、元の強さに戻す
    for (const auto& [idx, orig] : velDragOrig)
        if (idx < (int) notes.size()) notes[(size_t) idx].velocity = orig;
    const bool   forward = rampT0 <= rampT1;
    const double t0 = juce::jmin(rampT0, rampT1), t1 = juce::jmax(rampT0, rampT1);
    const float  v0 = forward ? rampV0 : rampV1,  v1 = forward ? rampV1 : rampV0;
    if (t1 - t0 > 1e-6)
        for (auto& n : notes)
            if (n.startSec >= t0 - 1e-9 && n.startSec <= t1 + 1e-9)
                n.velocity = juce::jlimit(kMinVelocity, 1.0f, v0 + (float) ((n.startSec - t0) / (t1 - t0)) * (v1 - v0));
    setReadout(velocityText(rampV1), pos);
}

// 縦 = 値 / 横 = 時刻。Cmd+Option を押している間はグリッドに合わせない (描く時と同じ)
void PianoRollEditor::dragCtrlPoint(juce::Point<int> pos, const juce::ModifierKeys& mods)
{
    double t = juce::jlimit(0.0, lastLaneSec(), xToTime(pos.x));
    if (! (mods.isCommandDown() && mods.isAltDown())) t = juce::jlimit(0.0, lastLaneSec(), snapTimeSecs(t));
    const int v = laneValueFromY(pos.y, ctrlLane);
    ctrlMsgs.erase(ctrlMsgs.begin() + ctrlPointIdx);   // ctrlMsgs は時刻順なので、外してから入れ直す
    ctrlPointIdx = insertLaneEvent(makeLaneMessage(ctrlLane, v, t));
    setReadout(laneValueText(ctrlLane, v), pos);
}

void PianoRollEditor::dragAudition(int y)
{
    const int p = yToPitch(y);
    if (p == auditionPitch || ! onPreviewNote) return;
    onPreviewNote(auditionPitch, 0.0f, false);
    onPreviewNote(p, 0.8f, true);
    auditionPitch = p;
    repaintKeyboard();
}

void PianoRollEditor::dragRuler(int dx, int dy)
{
    // 縦の動きがはっきりしたら拡大縮小 (しきい値はメイン画面の TimelineRuler と同じ)
    if (std::abs(dy) > 6 && std::abs(dy) > std::abs(dx) * 1.5) rulerZooming = true;
    if (! rulerZooming) return;
    rulerSeekArmed = false;
    if (zoomTime(rulerZoomStartPps * std::pow(1.012, (double) dy), rulerZoomAnchorTime, rulerZoomAnchorX))
    {
        updateScrollBarRange();
        repaint();
    }
}

// ── 離す ────────────────────────────────────────────────────────────────
void PianoRollEditor::mouseUp(const juce::MouseEvent&)
{
    switch (dragMode)
    {
        case DragMode::MoveCtrlPoint:
            dropCtrlPoint();
            writeNotesToClip();
            break;
        case DragMode::MoveNotes:
        case DragMode::ResizeLeft:
        case DragMode::ResizeRight:
        case DragMode::AdjustVelocity:
        case DragMode::VelocityRamp:
        case DragMode::CreateNote:
        case DragMode::DrawCtrl:
            writeNotesToClip();
            break;
        case DragMode::AuditionKey:
            if (onPreviewNote && auditionPitch >= 0) onPreviewNote(auditionPitch, 0.0f, false);
            auditionPitch = -1;
            break;
        case DragMode::ResizeVelocityArea:
            if (onVelocityAreaResized) onVelocityAreaResized(velocityH);
            break;
        case DragMode::RulerDrag:
            if (rulerSeekArmed)   // 拡大縮小にならなかったクリック
            {
                setPlayheadPosition(rulerZoomAnchorTime);
                if (onSeek) onSeek(rulerZoomAnchorTime);
                if (stepMode) moveStepCursor(snapTimeSecs(rulerZoomAnchorTime));
            }
            break;
        case DragMode::SelectCtrlRange:
            if (ctrlSelT2 - ctrlSelT1 < 1.0e-4) ctrlSelActive = false;   // クリックしただけ
            break;
        case DragMode::RubberBand:
        case DragMode::None:
            break;
    }
    dragMode        = DragMode::None;
    velDragFromGrid = false;
    velDragOrig.clear();
    rulerSeekArmed  = rulerZooming = false;
    rubberBand      = {};
    ctrlDragLastT   = -1.0;
    velocityIdx = createdNoteIdx = ctrlPointIdx = -1;
    clearReadout();
    gestureActive = false;
    if (pendingCommit) commitPendingUndoAction();
    repaint();
}

// 離した位置にもとからあった点を消す (同じ時刻に 2 つ置かない)。通り過ぎただけの点は消さない
void PianoRollEditor::dropCtrlPoint()
{
    if (ctrlPointIdx < 0 || ctrlPointIdx >= (int) ctrlMsgs.size()) return;
    const double t = ctrlMsgs[(size_t) ctrlPointIdx].getTimeStamp();
    for (int i = (int) ctrlMsgs.size(); --i >= 0;)
    {
        const auto& m = ctrlMsgs[(size_t) i];
        if (i == ctrlPointIdx || ! msgMatchesLane(m, ctrlLane) || std::abs(m.getTimeStamp() - t) >= 1e-4) continue;
        ctrlMsgs.erase(ctrlMsgs.begin() + i);
        if (i < ctrlPointIdx) --ctrlPointIdx;
    }
}

void PianoRollEditor::mouseDoubleClick(const juce::MouseEvent& e)
{
    const auto pos  = e.getPosition();
    const auto zone = zoneAt(pos);
    // 描く・消す・分ける・右クリックを続けて 2 回押した時は何もしない (1 回目で済んでいる)
    if (penMode || e.mods.isCommandDown() || e.mods.isAltDown()) return;
    if (zone == Zone::Lane && ctrlLane != CtrlLane::Velocity) { beginCtrlValueEdit(pos); return; }
    if (e.mods.isPopupMenu() || zone != Zone::Grid) return;

    if (const auto hit = hitTestNote(pos); hit.noteIdx >= 0)
    {
        snapshotForUndo();
        notes.erase(notes.begin() + hit.noteIdx);
        selected.clear();
    }
    else if (createNoteAt(pos) < 0) return;
    writeNotesToClip();
    repaint();
}

// ── 触れているだけ ──────────────────────────────────────────────────────
void PianoRollEditor::mouseMove(const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    updateHoverCursor(pos, e.mods);
    if (zoneAt(pos) != Zone::Lane) { clearReadout(); return; }
    if (ctrlLane != CtrlLane::Velocity)
        setReadout(laneValueText(ctrlLane, laneEffectiveValueAt(juce::jmax(0.0, xToTime(e.x)), ctrlLane)), pos);
    else if (const int bar = hitTestVelocityBar(pos); bar >= 0)
        setReadout(velocityText(notes[(size_t) bar].velocity), pos);
    else
        clearReadout();
}

void PianoRollEditor::mouseExit(const juce::MouseEvent&) { clearReadout(); }

// 押したら何が起きるかをカーソルの形で示す
void PianoRollEditor::updateHoverCursor(juce::Point<int> pos, const juce::ModifierKeys& mods)
{
    using Cursor = juce::MouseCursor;
    const bool cmd = mods.isCommandDown(), alt = mods.isAltDown();
    auto cursor = Cursor::NormalCursor;
    switch (zoneAt(pos))
    {
        case Zone::LaneEdge: cursor = Cursor::UpDownResizeCursor; break;
        case Zone::Lane:
            if (ctrlLane == CtrlLane::Velocity)  break;
            if (penMode || cmd || alt)           cursor = Cursor::CrosshairCursor;
            else if (hitTestCtrlPoint(pos) >= 0) cursor = Cursor::PointingHandCursor;
            break;
        case Zone::Grid:
            if (const auto hit = hitTestNote(pos); hit.noteIdx >= 0)
                cursor = cmd && mods.isShiftDown()    ? Cursor::UpDownResizeCursor      // 強さ
                       : alt && ! cmd                 ? Cursor::IBeamCursor             // 分ける
                       : hit.kind != HitKind::NoteBody ? Cursor::LeftRightResizeCursor   // 長さ
                                                      : Cursor::DraggingHandCursor;
            else if (penMode || cmd) cursor = Cursor::CrosshairCursor;
            break;
        default: break;
    }
    setMouseCursor(cursor);
}

void PianoRollEditor::modifierKeysChanged(const juce::ModifierKeys& mods)
{
    if (dragMode == DragMode::None && isMouseOver())
        updateHoverCursor(getMouseXYRelative(), mods);
}

// ── ホイール ────────────────────────────────────────────────────────────
// 1 秒の幅を変える。画面上の x にある時刻 keepTime は動かさない。変わらなければ false
bool PianoRollEditor::zoomTime(double newPixelsPerSec, double keepTime, int x)
{
    newPixelsPerSec = juce::jlimit(20.0, 4000.0, newPixelsPerSec);
    if (std::abs(newPixelsPerSec - pixelsPerSec) <= 1e-9) return false;
    pixelsPerSec = newPixelsPerSec;
    scrollX      = juce::jmax(0, (int) std::round(keepTime * newPixelsPerSec - (x - keyboardW)));
    return true;
}

void PianoRollEditor::zoomPitch(int newPitchHeight, int y)
{
    newPitchHeight = juce::jlimit(6, 40, newPitchHeight);
    if (newPitchHeight == pitchHeight) return;
    const int pitch = yToPitch(y);
    pitchHeight = newPitchHeight;
    scrollY     = juce::jmax(0, (maxPitch - pitch) * newPitchHeight - (y - topH()));
}

void PianoRollEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    // トラックパッドでゆっくり動かすと 1 回の量は 1 ピクセルに満たない。端数は次の回へ足す
    auto wholePixels = [](double& rest, double amount)
    {
        rest += amount;
        const int whole = (int) rest;
        rest -= whole;
        return whole;
    };
    int furthest = scrollX;   // 拡大縮小でない時、もう端より先にいればその場に留まってよい
    if (e.mods.isCommandDown())
    {
        zoomTime(pixelsPerSec * std::pow(1.5, w.deltaY), xToTime(e.x), e.x);
        furthest = 0;
    }
    else if (e.mods.isAltDown() || e.mods.isCtrlDown())   // Option+ホイールを Mac の設定に取られている環境では Ctrl で
    {
        zoomTime(pixelsPerSec * std::pow(1.3, w.deltaY), xToTime(e.x), e.x);
        zoomPitch(pitchHeight + (w.deltaY > 0 ? 1 : w.deltaY < 0 ? -1 : 0), e.y);
        furthest = 0;
    }
    else if (e.mods.isShiftDown())   // 環境によって deltaX に入ることがあるので両方足す
        scrollX -= wholePixels(wheelRest.x, (double) (w.deltaX + w.deltaY) * 400.0);
    else
    {
        scrollY -= wholePixels(wheelRest.y, w.deltaY * 60.0);
        scrollX -= wholePixels(wheelRest.x, w.deltaX * 200.0);
    }
    const int gridH = juce::jmax(0, laneTop() - topH());
    scrollY = juce::jlimit(0, juce::jmax(0, (maxPitch + 1) * pitchHeight - gridH), scrollY);
    scrollX = juce::jlimit(0, juce::jmax(furthest, maxScrollX()), scrollX);
    noteManualHScroll();
    updateScrollBarRange();
    repaint();
}
