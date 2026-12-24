// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールのマウスとキー。押した場所と修飾キーから、始める操作 (PianoRollGesture) か命令 (NoteEditor) を決める

#include "PianoRollEditor.h"
#include "../Localisation.h"
#include "ActionMenu.h"
#include "GridKeys.h"
#include <cmath>
#include <utility>

using Part = PianoRollScene::Part;

void PianoRollEditor::mouseDown(const juce::MouseEvent& e)
{
    if (isShowing() || isOnDesktop())   // 画面に載せずに動かすテストでは呼ばない (jassert になる)
        grabKeyboardFocus();
    scene.edit.setHolding(true);        // 離すまでを 1 回分にまとめる
    gesture = press(e);
    repaint();
}

PianoRollGestures::Ptr PianoRollEditor::press(const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    // 右クリックはノートの面 (下の欄との境目の手前まで) だけ
    if (e.mods.isPopupMenu() && layout.noteArea().withBottom(layout.laneTop() + 1).contains(pos)) { openNoteMenu(pos); return {}; }
    switch (layout.zoneAt(pos))
    {
        case Zone::Ruler:    return PianoRollGestures::dragRuler(scene, pos);
        case Zone::Keyboard: return PianoRollGestures::playKeyboard(scene, pos);
        case Zone::LaneEdge: return PianoRollGestures::resizeLane(scene, pos);
        case Zone::Lane:     return pressLane(e);
        case Zone::Grid:     return pressNotes(e);
        case Zone::Toolbar:
        case Zone::LaneHeader:
        case Zone::Corner:   break;
    }
    return {};
}

PianoRollGestures::Ptr PianoRollEditor::pressLane(const juce::MouseEvent& e)
{
    using namespace PianoRollGestures;
    const auto pos = e.getPosition();
    if (scene.lane == ControlKind::Velocity)
    {
        const int bar = scene.velocityBarAt(pos);
        return bar >= 0 ? changeVelocity(scene, pos, bar) : rampVelocity(scene, pos);
    }
    // Cmd = 描く / Option = 消す / 両方 = グリッドに合わせずに描く。ペンツール中は Cmd が無くても描く
    // (範囲選択は Shift+ドラッグ)。どれも押していない時は、触っただけで値が書き換わらないようにする
    const bool cmd = e.mods.isCommandDown(), alt = e.mods.isAltDown();
    if (cmd || alt || (isPenOn() && ! e.mods.isShiftDown()))
        return drawControl(scene, pos, ! alt ? Pen::Draw : cmd ? Pen::DrawFreely : Pen::Erase);
    if (const int point = scene.controlPointAt(pos); point >= 0) return moveControlPoint(scene, pos, point);
    return selectLaneRange(scene, pos);
}

PianoRollGestures::Ptr PianoRollEditor::pressNotes(const juce::MouseEvent& e)
{
    // ノートの側を触ったら、下の欄の範囲選択は外す (残すと、ノートを選んで Delete した時に値の方が消える)
    scene.laneRange.active = false;

    auto& edit = scene.edit;
    const auto pos = e.getPosition();
    const bool cmd = e.mods.isCommandDown(), alt = e.mods.isAltDown(), shift = e.mods.isShiftDown();
    if (const auto hit = scene.noteAt(pos))
    {
        if (cmd && shift) return PianoRollGestures::changeVelocity(scene, pos, hit.note);
        if (cmd || ! alt) return pressNote(hit, e);
        edit.split(hit.note, layout.timeAt(pos.x));
        return {};
    }
    // ペン (Cmd を押している間は一時的にペン) = その場に音を作り、そのまま長さを決める。Shift 付きは範囲選択
    if ((isPenOn() || cmd) && ! shift)
    {
        const int created = edit.create(layout.timeAt(pos.x), layout.pitchAt(pos.y));
        if (created < 0) return {};
        const auto& n = edit.notes[(size_t) created];
        scene.preview.sound(n.pitch, n.velocity, n.length);
        return PianoRollGestures::drawNote(scene, pos, created);
    }
    // ステップ入力中は、入力する位置もここへ移す (範囲選択になっても害はない)
    if (scene.step.isOn() && ! shift && ! cmd) scene.step.moveTo(edit.grid.snap(juce::jmax(0.0, layout.timeAt(pos.x))));
    if (! shift && ! cmd) edit.selected.clear();
    return PianoRollGestures::rubberBand(scene, pos);
}

PianoRollGestures::Ptr PianoRollEditor::pressNote(PianoRollScene::NoteHit hit, const juce::MouseEvent& e)
{
    auto& edit     = scene.edit;
    auto& selected = edit.selected;
    if (e.mods.isCommandDown())
    {
        if (selected.erase(hit.note) == 0) selected.insert(hit.note);
    }
    else
    {
        if (! e.mods.isShiftDown() && selected.count(hit.note) == 0) selected.clear();
        selected.insert(hit.note);
    }
    edit.begin();
    if (hit.part != Part::Body) return PianoRollGestures::resizeNotes(scene, e.getPosition(), hit.part == Part::LeftEdge);
    const auto& n = edit.notes[(size_t) hit.note];
    scene.preview.sound(n.pitch, n.velocity, n.length);
    return PianoRollGestures::moveNotes(scene, e.getPosition());
}

void PianoRollEditor::mouseDrag(const juce::MouseEvent& e)
{
    if (gesture == nullptr) return;
    if (gesture->lostItsNotes()) gesture.reset();
    else                         gesture->moveTo(e.getPosition(), e.mods);
    repaint();
}

void PianoRollEditor::mouseUp(const juce::MouseEvent&)
{
    if (const auto done = std::exchange(gesture, nullptr)) done->release();
    scene.hideReadout();
    scene.edit.setHolding(false);
    repaint();
}

void PianoRollEditor::mouseDoubleClick(const juce::MouseEvent& e)
{
    // 描く・消す・分ける・右クリックを続けて 2 回押した時は何もしない (1 回目で済んでいる)
    if (isPenOn() || e.mods.isCommandDown() || e.mods.isAltDown()) return;
    const auto pos  = e.getPosition();
    const auto zone = layout.zoneAt(pos);
    if (zone == Zone::Lane && scene.lane != ControlKind::Velocity) { openValueEntry(pos); return; }
    if (e.mods.isPopupMenu() || zone != Zone::Grid) return;

    auto& edit = scene.edit;
    if (const auto hit = scene.noteAt(pos)) { edit.remove(hit.note); return; }
    if (edit.create(layout.timeAt(pos.x), layout.pitchAt(pos.y)) < 0) return;
    edit.store();
    repaint();
}

//==============================================================================
void PianoRollEditor::mouseMove(const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    updateCursor(pos, e.mods);
    const bool inLane = layout.zoneAt(pos) == Zone::Lane;
    if (inLane && scene.lane != ControlKind::Velocity)
        scene.showReadout(Control::text(scene.lane, scene.edit.controls.valueAt(juce::jmax(0.0, layout.timeAt(pos.x)), scene.lane)), pos);
    else if (const int bar = inLane ? scene.velocityBarAt(pos) : -1; bar >= 0)
        scene.showReadout(PianoRollScene::velocityText(scene.edit.notes[(size_t) bar].velocity), pos);
    else
        scene.hideReadout();
}

// 押したら何が起きるかをカーソルの形で示す
void PianoRollEditor::updateCursor(juce::Point<int> pos, const juce::ModifierKeys& mods)
{
    using Cursor = juce::MouseCursor;
    const bool cmd = mods.isCommandDown(), alt = mods.isAltDown();
    auto cursor = Cursor::NormalCursor;
    switch (layout.zoneAt(pos))
    {
        case Zone::LaneEdge: cursor = Cursor::UpDownResizeCursor; break;
        case Zone::Lane:
            if (scene.lane == ControlKind::Velocity)    break;
            if (isPenOn() || cmd || alt)                cursor = Cursor::CrosshairCursor;
            else if (scene.controlPointAt(pos) >= 0)    cursor = Cursor::PointingHandCursor;
            break;
        case Zone::Grid:
            if (const auto hit = scene.noteAt(pos))
                cursor = cmd && mods.isShiftDown() ? Cursor::UpDownResizeCursor      // 強さ
                       : alt && ! cmd              ? Cursor::IBeamCursor             // 分ける
                       : hit.part != Part::Body    ? Cursor::LeftRightResizeCursor   // 長さ
                                                   : Cursor::DraggingHandCursor;
            else if (isPenOn() || cmd) cursor = Cursor::CrosshairCursor;
            break;
        default: break;
    }
    setMouseCursor(cursor);
}

void PianoRollEditor::modifierKeysChanged(const juce::ModifierKeys& mods)
{
    if (gesture == nullptr && isMouseOver()) updateCursor(getMouseXYRelative(), mods);
}

void PianoRollEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    // トラックパッドでゆっくり動かすと 1 回の量は 1 ピクセルに満たない。端数は次の回へ足す
    const auto wholePixels = [](double& rest, double amount)
    {
        rest += amount;
        const int whole = (int) rest;
        rest -= whole;
        return whole;
    };
    int furthest = layout.scrollX;   // 拡大縮小でない時、もう端より先にいればその場に留まってよい
    if (e.mods.isCommandDown())
    {
        layout.zoomTime(layout.pixelsPerSec * std::pow(1.5, w.deltaY), layout.timeAt(e.x), e.x);
        furthest = 0;
    }
    else if (e.mods.isAltDown() || e.mods.isCtrlDown())   // Option+ホイールを Mac の設定に取られている環境では Ctrl で
    {
        layout.zoomTime(layout.pixelsPerSec * std::pow(1.3, w.deltaY), layout.timeAt(e.x), e.x);
        layout.zoomPitch(layout.pitchHeight + (w.deltaY > 0 ? 1 : w.deltaY < 0 ? -1 : 0), e.y);
        furthest = 0;
    }
    else if (e.mods.isShiftDown())   // 環境によって deltaX に入ることがあるので両方足す
        layout.scrollX -= wholePixels(wheelRest.x, (double) (w.deltaX + w.deltaY) * 400.0);
    else
    {
        layout.scrollY -= wholePixels(wheelRest.y, w.deltaY * 60.0);
        layout.scrollX -= wholePixels(wheelRest.x, w.deltaX * 200.0);
    }
    layout.scrollY = juce::jlimit(0, layout.maxScrollY(), layout.scrollY);
    layout.scrollX = juce::jlimit(0, juce::jmax(furthest, layout.maxScrollX(scene.contentSecs())), layout.scrollX);
    scrolledByHand();
    viewChanged();
}

//==============================================================================
// 選んでいないノートの上なら、そのノートだけを選び直してから出す (タイムラインと同じ)
void PianoRollEditor::openNoteMenu(juce::Point<int> pos)
{
    auto& edit = scene.edit;
    if (const auto hit = scene.noteAt(pos); hit && edit.selected.count(hit.note) == 0) edit.selectOnly(hit.note);
    if (edit.selected.empty()) return;

    ActionMenu menu;
    menu.add(tr(u8"クォンタイズ (開始位置)") + "  (Q)", [&edit] { edit.quantizeStarts(); }, edit.grid.on());
    menu.add(tr(u8"終端をグリッドへ"),                  [&edit] { edit.quantizeEnds(); }, edit.grid.on());
    menu.add(tr(u8"長さを揃える"),                      [&edit] { edit.equalizeLengths(); }, edit.selected.size() >= 2);
    menu.add(tr(u8"重なりを解消"),                      [&edit] { edit.resolveOverlaps(); });
    menu.separator();
    menu.add(tr(u8"レガート") + "  (L)",                [&edit] { edit.legato(); });
    menu.add(tr(u8"複製") + platformShortcutText("  (Cmd+D)"), [&edit] { edit.duplicate(); });
    menu.separator();
    menu.add(tr(u8"削除") + "  (Delete)",               [&edit] { edit.deleteSelected(); });
    menu.show(*this, juce::PopupMenu::Options());
}

void PianoRollEditor::openLaneMenu()
{
    ActionMenu menu;
    for (auto kind : { ControlKind::Velocity, ControlKind::PitchBend, ControlKind::Modulation, ControlKind::Expression, ControlKind::Pan, ControlKind::Sustain })
        menu.add(Control::name(kind), [this, kind] { showLane(kind); }, true, scene.lane == kind);
    menu.showUnder(*this, laneButton);
}

//==============================================================================
bool PianoRollEditor::keyPressed(const juce::KeyPress& k)
{
    // Space = 再生 / 停止。Mac は GlobalKeyMonitor が先に受け取る
    if (k == juce::KeyPress::spaceKey)
    {
        if (onTogglePlay) onTogglePlay();
        return true;
    }
    // ドラッグ中は編集のキーを受けない (選択やノートが変わると、ドラッグが控えた元の値と食い違う)
    if (gesture != nullptr) return true;

    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { deleteSelection(); return true; }
    const auto mods = k.getModifiers();
    if (mods.isCommandDown() && keyWithCommand(k)) return true;
    if (keyArrow(k)) return true;
    if (! mods.isAnyModifierKeyDown()) return keyAlone(k);
    if (mods.isShiftDown() && ! mods.isCommandDown() && ! mods.isAltDown() && ! mods.isCtrlDown())
        if (const int digit = GridKeys::digitOfShiftedKey(k.getKeyCode()); digit >= 0) { setSnapMode((SnapMode) digit); return true; }
    return false;
}

bool PianoRollEditor::keyWithCommand(const juce::KeyPress& k)
{
    auto& edit = scene.edit;
    const bool shift = k.getModifiers().isShiftDown();
    switch (k.getKeyCode())
    {
        case 'A': selectAll();                return true;
        case 'C': edit.copy();                return true;
        case 'X': edit.cut();                 return true;
        case 'V': edit.paste(scene.playhead); return true;
        case 'D': edit.duplicate();           return true;
        case 'Z': case 'z': undoOrRedo(shift); return true;
        case 'Y': case 'y': if (shift) return false; undoOrRedo(true); return true;
        default:  return false;
    }
}

// ←→ = 時間 / ↑↓ = 半音 (Shift でオクターブ)。ステップ入力中の ←→ は入力する位置を 1 つ動かす (→ = 休符)
bool PianoRollEditor::keyArrow(const juce::KeyPress& k)
{
    const auto mods   = k.getModifiers();
    const int  code   = k.getKeyCode();
    const bool octave = mods.isShiftDown() && ! mods.isCommandDown() && ! mods.isAltDown() && ! mods.isCtrlDown();
    if (code == juce::KeyPress::upKey)   { nudge(0.0, octave ?  12 :  1); return true; }
    if (code == juce::KeyPress::downKey) { nudge(0.0, octave ? -12 : -1); return true; }
    if (code != juce::KeyPress::leftKey && code != juce::KeyPress::rightKey) return false;
    const bool right = code == juce::KeyPress::rightKey;
    if (scene.step.isOn() && ! mods.isAnyModifierKeyDown()) scene.step.step(right);
    else                                                    nudge(right ? 0.01 : -0.01, 0);
    return true;
}

// Space・S・R・Q (録音中) は、Mac では GlobalKeyMonitor が先に受け取るので、ここへは届かないことがある
bool PianoRollEditor::keyAlone(const juce::KeyPress& k)
{
    const auto toggle = [](juce::Button& b) { b.setToggleState(! b.getToggleState(), juce::sendNotification); };   // 押したのと同じ
    switch (juce::CharacterFunctions::toUpperCase((juce::juce_wchar) k.getKeyCode()))
    {
        case 'F': toggle(toolbar.follow);      return true;
        case 'D': toggle(toolbar.pen);         return true;
        case 'I': if (! midiInputAvailable) return false; toggle(toolbar.step); return true;
        case 'L': scene.edit.legato();         return true;
        case 'Q': scene.edit.quantizeStarts(); return true;
        default:  return false;
    }
}

void PianoRollEditor::selectAll()
{
    scene.laneRange.active = false;   // 直後の Delete が下の欄に効かないように
    scene.edit.selectAll();
}

void PianoRollEditor::deleteSelection()   // 下の欄で範囲を選んでいれば、そちら
{
    auto& range = scene.laneRange;
    if (! range.active) { scene.edit.deleteSelected(); return; }
    scene.edit.begin();
    scene.edit.controls.remove(range.from - 1e-6, range.to + 1e-6, scene.lane);
    range.active = false;
    scene.edit.store();
    repaint();
}

void PianoRollEditor::nudge(double secs, int semitones)
{
    auto& edit = scene.edit;
    edit.nudge(secs, semitones);
    if (edit.selected.size() != 1 || semitones == 0) return;
    const auto& n = edit.notes[(size_t) *edit.selected.begin()];
    scene.preview.sound(n.pitch, n.velocity, juce::jmin(0.4, n.length));
}

// 履歴はメイン画面と共通
void PianoRollEditor::undoOrRedo(bool redo)
{
    auto* um = scene.edit.undoManager();
    if (um == nullptr) return;
    scene.edit.commit();
    if (undoAllowed && ! undoAllowed()) return;
    if ((redo ? um->redo() : um->undo()) && onUndoRedo) onUndoRedo();
}
