// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// マウスを押した所を見分け、選択を変えて、操作 (TimelineGesture) を始める。動かしている間と離した時は、
// その操作に任せる

#include "TimelineView.h"
#include "../Edit/MidiClipCommands.h"
#include "../Tracks/MidiClip.h"

//==============================================================================
// マウスを載せただけの時
void TimelineView::mouseMove(const juce::MouseEvent& e)
{
    const auto ref = layout.clipAt(e.x, e.y);
    const bool alt = e.mods.isAltDown();   // Option = 切る / 描く。端や角は掴まない
    const auto grip = alt ? ClipGrip::None : ClipGrips::at(scene, ref, e.x, e.y);
    const bool isCorner = grip == ClipGrip::FadeIn || grip == ClipGrip::FadeOut || grip == ClipGrip::StretchLeft || grip == ClipGrip::StretchRight;
    setHovered(ref.clip, isCorner ? grip : ClipGrip::None);
    setCutLine(alt && ref.valid(), e.x);
    setMouseCursor(cursorAt(e, ref));
}

void TimelineView::mouseExit(const juce::MouseEvent&)
{
    setHovered(nullptr, ClipGrip::None);
    setCutLine(false, 0);
}

void TimelineView::setHovered(AudioClip* clip, ClipGrip grip)
{
    if (clip == scene.hoveredClip && grip == scene.hoveredGrip) return;
    scene.hoveredClip = clip;
    scene.hoveredGrip = grip;
    repaint();
}

// Option を押している間、切る位置に線を出す
void TimelineView::setCutLine(bool shown, int x)
{
    const auto next = shown ? std::optional<int>(x) : std::nullopt;
    if (next == cutLineX) return;
    for (const auto& line : { std::exchange(cutLineX, next), next })
        if (line) repaint(*line - 5, 0, 10, getHeight());
}

// ここを押すと何ができるか
juce::MouseCursor TimelineView::cursorAt(const juce::MouseEvent& e, const ClipRef& ref) const
{
    using Cursor = juce::MouseCursor;
    if (e.mods.isAltDown())
        return ref.valid() || layout.midiTrackAt(e.y) != nullptr ? Cursor::CrosshairCursor : Cursor::NormalCursor;
    if (const auto midi = layout.midiAt(e.x, e.y); midi.clip != nullptr)
        return midi.onEdge()                                       ? Cursor::LeftRightResizeCursor
             : midi.part == TimelineLayout::MidiHit::Part::title   ? Cursor::DraggingHandCursor
                                                                   : Cursor::NormalCursor;
    if (! ref.valid()) return Cursor::NormalCursor;

    auto grip = ClipGrips::crossfadeAt(scene, ref, e.x).grip;
    if (grip == ClipGrip::None) grip = ClipGrips::at(scene, ref, e.x, e.y);
    switch (grip)
    {
        case ClipGrip::FadeIn:
        case ClipGrip::FadeOut:
        case ClipGrip::ResizeLeft:
        case ClipGrip::ResizeRight:
        case ClipGrip::CrossfadeLeft:
        case ClipGrip::CrossfadeRight: return Cursor::LeftRightResizeCursor;
        case ClipGrip::StretchLeft:    return Cursor::BottomLeftCornerResizeCursor;
        case ClipGrip::StretchRight:   return Cursor::BottomRightCornerResizeCursor;
        case ClipGrip::Gain:           return Cursor::UpDownResizeCursor;
        case ClipGrip::Range:          return Cursor::IBeamCursor;
        default:                       return Cursor::DraggingHandCursor;
    }
}

//==============================================================================
void TimelineView::hold(TimelineGestures::Ptr next)
{
    gesture = std::move(next);
    scene.heldGrip = gesture != nullptr ? gesture->grip() : ClipGrip::None;
    repaint();
}

// 動かしている途中で操作が捨てられても (abortMouseDragForExternalEdit)、呼んでいる間は残るように写しを持つ
void TimelineView::mouseDrag(const juce::MouseEvent& e) { if (const auto now = gesture) now->drag(e); }

void TimelineView::mouseUp(const juce::MouseEvent& e)
{
    const auto done = gesture;
    hold(nullptr);
    cutLineX.reset();
    if (done != nullptr) done->release(e);
}

void TimelineView::mouseDown(const juce::MouseEvent& e)
{
    hold(nullptr);
    if (! clipName.contains(e.getPosition())) clipName.close(true);   // 入力欄の外を押したら決める

    if (pressOnMidi(e)) return;
    const auto ref = layout.clipAt(e.x, e.y);
    if (e.mods.isRightButtonDown() && ref.valid())
    {
        // 開くのは、押した時の処理が終わってから (macOS では、中で開くと直後のイベントで閉じてしまうことがある)
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<TimelineView>(this), clip = ref.clip]
        {
            if (safe == nullptr) return;
            if (const auto now = ClipLookup::locate(safe->scene.tracks, clip); now.valid()) safe->openClipMenu(now);
        });
        return;
    }

    takeFocus();
    selection.crossfade = {};
    const bool shift = e.mods.isShiftDown(), cmd = e.mods.isCommandDown(), alt = e.mods.isAltDown();
    if (scene.swipeComping && e.mods.isLeftButtonDown() && ! shift && ! alt)
        if (auto swipe = TimelineGestures::swipeTake(scene, e, ref)) return hold(std::move(swipe));

    if (! ref.valid() && ! shift && ! alt) return pressOnEmptyArea(e);
    if (ref.valid() && shift && ! cmd && ! alt)   // 選択に足す / 外す
    {
        selection.toggle(ref);
        selection.notify();
        return repaint();
    }
    if (ref.valid() && ! cmd && ! alt && pressOnCrossfade(e, ref)) return;
    pressOnClip(e, ref);
}

// 何も無い所: 範囲ツールなら時間の範囲を、そうでなければ囲んだクリップを選ぶ (Cmd = 吸着の一時解除)
void TimelineView::pressOnEmptyArea(const juce::MouseEvent& e)
{
    selection.clear();
    if (scene.settings.toolMode != ToolMode::Selection && scene.settings.toolMode != ToolMode::Both)
        return hold(TimelineGestures::rubberBand(scene, e));

    range.setRow(layout.rowAt(e.y).value_or(RangeSelection::Row { -1, 0 }));
    if (range.exists() && onSetSelectionRange) onSetSelectionRange(0.0, 0.0);
    if (scene.settings.playheadFollowsSelection && onSeek) onSeek(scene.snapUnlessFree(layout.timeAt(e.x), e));
    hold(TimelineGestures::selectRange(scene, e));
}

bool TimelineView::pressOnCrossfade(const juce::MouseEvent& e, const ClipRef& ref)
{
    const auto hit = ClipGrips::crossfadeAt(scene, ref, e.x);
    if (hit.grip == ClipGrip::None) return false;
    selection.primary   = {};
    selection.crossfade = { hit.left, hit.right };
    hold(TimelineGestures::dragCrossfade(scene, e, hit));
    return true;
}

void TimelineView::pressOnClip(const juce::MouseEvent& e, const ClipRef& ref)
{
    selectPressedClip(ref);
    if (! ref.valid()) return repaint();

    const auto grip = ClipGrips::at(scene, ref, e.x, e.y);
    if (grip == ClipGrip::StretchLeft || grip == ClipGrip::StretchRight)
        return hold(TimelineGestures::stretchClip(scene, e, ref, grip == ClipGrip::StretchLeft));

    seekOnPress(e, ref, grip);
    if (grip == ClipGrip::GainPoint && editGainPoint(e, ref)) return;
    // Option は切るだけ。切れない所 (端の近く) でも、続けて動かした時に端や位置を変えない
    if (e.mods.isAltDown()) splitClip(ref, layout.timeAt(e.x));
    else                    hold(TimelineGestures::dragClip(scene, e, ref, grip));
    repaint();
}

// 押したクリップを選ぶ (何も無い所なら選択を外す)。選んでいる中の 1 つなら、ほかの選択も保つ
void TimelineView::selectPressedClip(const ClipRef& ref)
{
    if (! ref.valid() || ! selection.contains(ref.clip))
    {
        selection.others.clear();
        selection.primary = ref;
    }
    else   // 掴んだものを主にする。動かす時の基準なので、そのままだと別のクリップが掴んだ所へ飛ぶ
        for (auto& other : selection.others)
            if (other.clip == ref.clip) { std::swap(other, selection.primary); break; }

    // 選択範囲は解除する。同じ波形の別の所を押した時も
    if (ref.valid() && range.exists())
    {
        if (onSetSelectionRange) onSetSelectionRange(0.0, 0.0);
        range.setRow({});
    }
    selection.notify();
}

// 範囲選択の始まりの行を決め、設定が ON なら再生バーを動かす
void TimelineView::seekOnPress(const juce::MouseEvent& e, const ClipRef& ref, ClipGrip grip)
{
    if (grip == ClipGrip::Range) range.setRow({ ref.trackIdx, ref.laneIdx });
    if (! scene.settings.playheadFollowsSelection || ! onSeek) return;
    if (grip == ClipGrip::Range)     onSeek(scene.snapUnlessFree(layout.timeAt(e.x), e));
    else if (grip == ClipGrip::Move) onSeek(ref.clip->getStartPosition());
}

// 音量の線: 線の上を押す = 点を足す / Option + 点 = 消す。点を押しただけなら false (続けて動かす)
bool TimelineView::editGainPoint(const juce::MouseEvent& e, const ClipRef& ref)
{
    const int index = ClipGrips::gainPointAt(scene, ref, e.x, e.y);
    if (index >= 0 && ! e.mods.isAltDown()) return false;
    if (index >= 0)
    {
        edit.change({ ref.clip }, [index](AudioClip& c) { c.getGainPointsRW().erase(c.getGainPointsRW().begin() + index); });
        return true;
    }
    // 今の線の上に置く (押した高さは見ない)。値はクリップのゲインへの増減なので、足しただけでは音量は変わらない
    const double time = juce::jlimit(0.0, ref.clip->getDuration(), layout.timeAt(e.x) - ref.clip->getStartPosition());
    edit.change({ ref.clip }, [time](AudioClip& c)
    {
        auto& points = c.getGainPointsRW();
        const float dB = c.getEnvelopeDBAt(time);
        points.insert(std::find_if(points.begin(), points.end(), [time](auto& p) { return p.time >= time; }), GainPoint { time, dB });
    });
    return true;
}

void TimelineView::splitClip(const ClipRef& ref, double at)
{
    if (at <= ref.clip->getStartPosition() + 0.01 || at >= ref.clip->getEndPosition() - 0.01) return;
    edit.begin();
    edit.split(ref, at);
    selection.primary = {};
}

//==============================================================================
// MIDI クリップの上と、MIDI トラックの空いている所。受け持ったら true
bool TimelineView::pressOnMidi(const juce::MouseEvent& e)
{
    const auto hit = layout.midiAt(e.x, e.y);
    const bool alt = e.mods.isAltDown(), adding = e.mods.isCommandDown() || e.mods.isShiftDown();
    const auto selectOnly = [this](const TimelineLayout::MidiHit& h)
    {
        selection.clear();
        selection.setMidi({ { h.clip, h.track } });
        repaint();
    };

    if (e.mods.isLeftButtonDown() && hit.clip == nullptr)   // Option + 空いている所 = 描く
    {
        auto* track = alt && ! adding ? layout.midiTrackAt(e.y) : nullptr;
        if (track != nullptr) hold(TimelineGestures::drawMidi(scene, e, *track));
        return track != nullptr;
    }
    if (e.mods.isLeftButtonDown())
    {
        if (alt) MidiClipCommands::split(session, *hit.track, *hit.clip, scene.snap(juce::jmax(0.0, layout.timeAt(e.x))));
        else if (adding)
        {
            if (selection.hasMidi()) selection.toggleMidi({ hit.clip, hit.track });
            else                     selectOnly(hit);   // 波形の選択とは混ぜない
            selection.notify();
            repaint();
        }
        else
        {
            selectOnly(hit);
            hold(TimelineGestures::dragMidi(scene, e, hit));
        }
        return true;
    }
    if (! e.mods.isRightButtonDown() || hit.clip == nullptr) return false;

    takeFocus();
    if (! selection.contains(hit.clip)) selectOnly(hit);   // 選んでいる中の 1 つなら、まとめて操作できるように保つ
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<TimelineView>(this), clip = MidiClipRef { hit.clip, hit.track }]
    {
        if (safe != nullptr) safe->openMidiMenu(clip);
    });
    return true;
}

//==============================================================================
void TimelineView::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (const auto midi = layout.midiAt(e.x, e.y); midi.clip != nullptr)
    {
        if (onMidiClipDoubleClicked) onMidiClipDoubleClicked(midi.clip, midi.track);
        return;
    }
    if (auto* track = layout.midiTrackAt(e.y)) return createMidiClipInBar(*track, juce::jmax(0.0, layout.timeAt(e.x)));

    const auto ref = layout.clipAt(e.x, e.y);
    if (! ref.valid()) return;
    const int top = layout.laneSpan(ref.trackIdx, ref.laneIdx).top;
    if (e.y >= top + 1 && e.y <= top + 16) editClipName(ref);          // 名前の所
    else                                   ara.openEditorFor(ref);     // ARA を使っているクリップなら、その編集画面
}

// 空いている所のダブルクリック: その小節に 1 つ作る。同じ小節に既にクリップがあれば、重ならない部分だけに
void TimelineView::createMidiClipInBar(Track& track, double at)
{
    const int bar = ruler.barAtTime(at);   // 途中で拍子やテンポが変わる曲でも、ルーラーの小節に合わせる
    double from = ruler.barStartSecs(bar), to = ruler.barStartSecs(bar + 1);
    for (int i = 0; i < track.getMidiClipCount(); ++i)
    {
        const auto& c = *track.getMidiClip(i);
        if (c.getEndPosition() <= at)        from = juce::jmax(from, c.getEndPosition());
        else if (c.getStartPosition() >= at) to   = juce::jmin(to, c.getStartPosition());
    }
    if (to - from < 0.01) return;
    ClipEditor::NewMidiClip made;
    made.startPos = from;
    made.duration = to - from;
    made.name     = track.getName();
    edit.replaceMidi(track, {}, { std::move(made) });
}
