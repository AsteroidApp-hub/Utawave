// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// タイムラインの上の目盛り: クリック・ドラッグ・メニュー

#include "TimelineRuler.h"
#include "../Localisation.h"
#include "ActionMenu.h"
#include "RulerRangeMath.h"

// ── 何の上にいるか ──────────────────────────────────────────────────

TimelineRuler::Flag TimelineRuler::flagAt(int x, int y) const
{
    // 旗の左端から width までが掴める範囲。重なっていたら、手前に描いている後ろの旗を選ぶ
    const auto find = [&](FlagKind kind, size_t count, int before, int width, auto&& secsOf) -> Flag
    {
        for (size_t i = count; i-- > 0;)
        {
            const auto left = (float) timeToX(secsOf(i));
            if ((float) x >= left - (float) before && (float) x <= left + (float) width) return { kind, (int) i };
        }
        return {};
    };
    if (rowSpan(Row::marker).has(y)) return find(FlagKind::marker, markers.size(),      1, 14, [&](size_t i) { return markers[i].time; });
    if (rowSpan(Row::tempo) .has(y)) return find(FlagKind::tempo,  bpmChanges.size(),   2, 50, [&](size_t i) { return bpmChanges[i].timeSec; });
    if (rowSpan(Row::meter) .has(y)) return find(FlagKind::meter,  meterChanges.size(), 2, 50, [&](size_t i) { return barStartSecs(meterChanges[i].barIndex + 1); });
    return {};
}

int TimelineRuler::loopHandleAt(int x, int y) const
{
    const auto row = rowSpan(Row::bars);
    return RulerRangeMath::loopHandleAt(timeToX(loopStart), timeToX(loopEnd), x, y, row.y, row.h, 6.0);
}

// ── 押す ────────────────────────────────────────────────────────────

void TimelineRuler::mouseDown(const juce::MouseEvent& e)
{
    drag = Drag::none;
    if (e.mods.isRightButtonDown())
    {
        // Mac は、この場で開くと直後に届く「離した」でメニューが閉じることがあるので、1 つ後で開く
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<TimelineRuler>(this), at = e.getPosition()]
        {
            if (safe != nullptr) safe->showMenuAt(at.x, at.y);
        });
        return;
    }

    pressedAt  = e.getPosition();
    pastJitter = false;
    const auto flag = flagAt(e.x, e.y);
    const bool adding     = e.mods.isCommandDown();
    const bool tempoOrBar = rowSpan(Row::tempo).has(e.y) || rowSpan(Row::meter).has(e.y);
    if (tempoOrBar && (flag.hit() || adding) && tempoLocked()) return;

    if (flag.hit() && (!adding || flag.kind == FlagKind::marker))
    {
        drag = Drag::flag;
        held = flag;
        beginMusicEdit();
    }
    else if (adding)                                       addAt(e);
    else if (const int end = loopHandleAt(e.x, e.y); end != 0) drag = end == 1 ? Drag::loopStart : Drag::loopEnd;
    else                                                   beginSeekDrag(e);
}

void TimelineRuler::addAt(const juce::MouseEvent& e)
{
    const double secs = xToSeconds(e.x);
    if (rowSpan(Row::tempo).has(e.y))
    {
        if (onEditBpm) onEditBpm(onSnapTimeForBpm ? onSnapTimeForBpm(secs, bpmChanges) : secs);
    }
    else if (rowSpan(Row::meter).has(e.y))
    {
        if (onEditMeter) onEditMeter(barAtTime(secs));
    }
    else if (onAddMarker) onAddMarker(secs);
}

void TimelineRuler::beginSeekDrag(const juce::MouseEvent& e)
{
    drag           = Drag::undecided;
    zoomCentreSecs = xToSeconds(e.x);
    pressedSecs    = snapped(zoomCentreSecs);
    zoomFromPpb    = pixelsPerBeat;
}

// ── 動かす ──────────────────────────────────────────────────────────

void TimelineRuler::mouseDrag(const juce::MouseEvent& e)
{
    const auto moved = e.getPosition() - pressedAt;
    if (std::abs(moved.x) > 3) pastJitter = true;

    if (drag == Drag::undecided)
    {
        if (std::abs(moved.y) > 6 && std::abs(moved.y) > std::abs(moved.x) * 1.5) drag = Drag::zoom;
        else if (std::abs(moved.x) > 5)                                          drag = Drag::loop;
    }
    const auto setLoop = [this](double from, double to) { if (onSetLoopRange) onSetLoopRange(from, to); };
    switch (drag)
    {
        case Drag::none:
        case Drag::undecided: break;
        case Drag::zoom:   // 下へ動かすと拡大。1px で 1.2% ずつ
            if (onZoomDragged)
                onZoomDragged(juce::jlimit(1.0, 200000.0, zoomFromPpb * std::pow(1.012, (double) moved.y)), zoomCentreSecs, pressedAt.x);
            break;
        case Drag::loop:
        {
            const double to = snapped(xToSeconds(e.x));
            setLoop(juce::jmin(pressedSecs, to), juce::jmax(pressedSecs, to));
            break;
        }
        // 旗と範囲の端は、クリックの手ぶれでは動かさない。拍子の旗は「マウスの下の小節」へ動くので、
        // 縮小表示ではクリックしただけで何小節も先へ移ってしまう
        case Drag::loopStart:
            if (pastJitter) setLoop(juce::jmax(0.0, juce::jmin(loopEnd - 0.01, snapped(xToSeconds(e.x)))), loopEnd);
            break;
        case Drag::loopEnd:
            if (pastJitter) setLoop(loopStart, juce::jmax(loopStart + 0.01, snapped(xToSeconds(e.x))));
            break;
        case Drag::flag:
            if (pastJitter) dragFlag(e.x);
            break;
    }
}

void TimelineRuler::dragFlag(int x)
{
    if (held.kind == FlagKind::tempo)  dragTempoFlag(x);
    if (held.kind == FlagKind::meter)  dragMeterFlag(x);
    if (held.kind == FlagKind::marker) dragMarker(x);
    repaint();
}

// 受け手は時刻順に並べ直した一覧を setBpmChanges / setMeterChanges で戻してくる。別の旗を追い越すと
// 番号がずれるので、動かしている旗を値で探し直す
void TimelineRuler::dragTempoFlag(int x)
{
    if (held.index >= (int) bpmChanges.size()) return;
    auto others = bpmChanges;
    others.erase(others.begin() + held.index);
    const double secs = xToSeconds(x);
    auto moved = bpmChanges[(size_t) held.index];
    moved.timeSec = juce::jmax(0.001, onSnapTimeForBpm ? onSnapTimeForBpm(secs, others) : secs);   // 曲の頭は最初のテンポのもの
    bpmChanges[(size_t) held.index] = moved;
    if (onBpmChangesUpdated) onBpmChangesUpdated(bpmChanges);
    for (size_t i = 0; i < bpmChanges.size(); ++i)
        if (bpmChanges[i].timeSec == moved.timeSec && bpmChanges[i].bpm == moved.bpm) { held.index = (int) i; break; }
}

void TimelineRuler::dragMeterFlag(int x)
{
    if (held.index >= (int) meterChanges.size()) return;
    auto moved = meterChanges[(size_t) held.index];
    moved.barIndex = juce::jmax(1, barAtTime(xToSeconds(x)) - 1);   // 1 小節目は最初の拍子のもの
    meterChanges[(size_t) held.index] = moved;
    if (onMeterChangesUpdated) onMeterChangesUpdated(meterChanges);
    for (size_t i = 0; i < meterChanges.size(); ++i)
        if (meterChanges[i].barIndex == moved.barIndex && meterChanges[i].numerator == moved.numerator
            && meterChanges[i].denominator == moved.denominator) { held.index = (int) i; break; }
}

void TimelineRuler::dragMarker(int x)
{
    if (held.index >= (int) markers.size()) return;
    auto moved = markers[(size_t) held.index];
    moved.time = juce::jmax(0.0, snapped(xToSeconds(x)));
    markers.erase(markers.begin() + held.index);
    const auto place = std::lower_bound(markers.begin(), markers.end(), moved, [](const Marker& a, const Marker& b) { return a.time < b.time; });
    held.index = (int) (place - markers.begin());
    markers.insert(place, moved);
}

// ── 離す ────────────────────────────────────────────────────────────

void TimelineRuler::mouseUp(const juce::MouseEvent&)
{
    const auto was = std::exchange(drag, Drag::none);
    if (was == Drag::undecided && onSeek) onSeek(pressedSecs);
    if (was == Drag::flag) dropOthersUnderFlag();
    commitMusicEdit();   // 何も変わっていなければ、受け手が Undo に積まない
}

namespace
{
// list の中で、kept 番目と同じ位置にあるほかのものを消す
template <typename Change, typename Same>
bool dropOthers(std::vector<Change>& list, int kept, Same&& same)
{
    const auto stay = list[(size_t) kept];
    const auto before = list.size();
    int i = 0;
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Change& c) { return i++ != kept && same(c, stay); }), list.end());
    return list.size() != before;
}
}

// 別の旗に重ねて離したら、動かした方を残す (同じ小節に拍子が 2 つあると、どちらが効くか決まらない)
void TimelineRuler::dropOthersUnderFlag()
{
    if (held.kind == FlagKind::tempo && held.index < (int) bpmChanges.size()
        && dropOthers(bpmChanges, held.index, [](const BpmChange& a, const BpmChange& b) { return std::abs(a.timeSec - b.timeSec) < 0.001; })
        && onBpmChangesUpdated)
        onBpmChangesUpdated(bpmChanges);
    if (held.kind == FlagKind::meter && held.index < (int) meterChanges.size()
        && dropOthers(meterChanges, held.index, [](const MeterChange& a, const MeterChange& b) { return a.barIndex == b.barIndex; })
        && onMeterChangesUpdated)
        onMeterChangesUpdated(meterChanges);
}

void TimelineRuler::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (const auto flag = flagAt(e.x, e.y); flag.kind == FlagKind::marker && onEditMarkerName) onEditMarkerName(flag.index);
}

// ── マウスの形 ──────────────────────────────────────────────────────

void TimelineRuler::mouseMove(const juce::MouseEvent& e)
{
    const bool adding = juce::ModifierKeys::currentModifiers.isCommandDown();
    setMouseCursor(flagAt(e.x, e.y).hit()                               ? juce::MouseCursor::PointingHandCursor
                 : adding && e.y >= 0 && e.y < rowSpan(Row::bars).y     ? juce::MouseCursor::CrosshairCursor
                 : !adding && loopHandleAt(e.x, e.y) != 0               ? juce::MouseCursor::LeftRightResizeCursor
                                                                        : juce::MouseCursor::IBeamCursor);
}

// Cmd を押した / 離した時に、マウスを動かさなくても形を変える
void TimelineRuler::modifierKeysChanged(const juce::ModifierKeys& mods)
{
    const auto at = getMouseXYRelative();
    if (!getLocalBounds().contains(at)) return;
    const auto now = juce::Time::getCurrentTime();
    using Mouse = juce::MouseInputSource;
    mouseMove({ juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), mods,
                Mouse::defaultPressure, Mouse::defaultOrientation, Mouse::defaultRotation, Mouse::defaultTiltX, Mouse::defaultTiltY,
                this, this, now, at.toFloat(), now, 1, false });
}

void TimelineRuler::mouseEnter(const juce::MouseEvent&) { setMouseCursor(juce::MouseCursor::IBeamCursor); }
void TimelineRuler::mouseExit(const juce::MouseEvent&)  { setMouseCursor(juce::MouseCursor::NormalCursor); }

// ── メニュー ────────────────────────────────────────────────────────

void TimelineRuler::showMenuAt(int x, int y)
{
    const auto flag = flagAt(x, y);
    switch (flag.kind)
    {
        case FlagKind::marker: showMarkerMenu(flag.index); break;
        case FlagKind::tempo:  showDeleteMenu(tr(u8"このテンポ変更を削除"), bpmChanges,   flag.index, onBpmChangesUpdated);   break;
        case FlagKind::meter:  showDeleteMenu(tr(u8"この拍子変更を削除"),   meterChanges, flag.index, onMeterChangesUpdated); break;
        case FlagKind::none:   showCommonMenu(xToSeconds(x)); break;
    }
}

void TimelineRuler::showMarkerMenu(int index)
{
    // メニューを開いている間に一覧が変わることがあるので、選んだ時にもう一度確かめる
    const auto edit = [this, index](std::function<void()> change)
    {
        return [this, index, change = std::move(change)]
        {
            if (index >= (int) markers.size()) return;
            beginMusicEdit();
            change();
            commitMusicEdit();
            repaint();
        };
    };
    ActionMenu m;
    m.sub(tr(u8"色"), [&](ActionMenu& colours)
    {
        static const std::pair<const char*, juce::uint32> palette[] {
            { "Orange", 0xffffaa44 }, { "Red",    0xffff5555 }, { "Green", 0xff55cc55 }, { "Blue", 0xff5599ff },
            { "Yellow", 0xffffdd44 }, { "Purple", 0xffaa66cc }, { "Pink",  0xffff66aa }, { "Cyan", 0xff44cccc } };
        for (const auto& [name, argb] : palette)
        {
            juce::PopupMenu::Item item(name);
            item.colour = juce::Colour(argb);
            colours.add(std::move(item), edit([this, index, c = item.colour] { markers[(size_t) index].colour = c; }));
        }
    });
    m.add(tr(u8"名前を変更"), [this, index] { if (index < (int) markers.size()) callCopied(onEditMarkerName, index); });
    m.separator();
    m.add(tr(u8"マーカーに色を表示"), [this] { callCopied(onToggleMarkerColors, !useMarkerColors); }, true, useMarkerColors);
    m.separator();
    m.add(tr(u8"このマーカーを削除"), edit([this, index] { markers.erase(markers.begin() + index); }));
    m.show(*this, {});
}

template <typename Change>
void TimelineRuler::showDeleteMenu(const juce::String& text, std::vector<Change>& list, int index,
                                   std::function<void(const std::vector<Change>&)>& updated)
{
    ActionMenu m;
    m.add(text, [this, &list, index, &updated]
    {
        if (index >= (int) list.size() || tempoLocked()) return;
        beginMusicEdit();
        list.erase(list.begin() + index);
        if (updated) updated(list);
        commitMusicEdit();
        repaint();
    }, !tempoLocked());
    m.show(*this, {});
}

void TimelineRuler::showCommonMenu(double secs)
{
    const auto showBars = [this](bool on) { return [this, on] { setBarsRowVisible(on); callCopied(onBarsRowVisibilityChanged, on); }; };
    const auto showTime = [this](bool on) { return [this, on] { setTimeRowVisible(on); callCopied(onTimeRowVisibilityChanged, on); }; };
    ActionMenu m;
    m.add(tr(u8"ここにマーカーを追加"), [this, secs] { callCopied(onAddMarker, secs); });
    m.separator();
    m.add(tr(u8"ループ範囲をクリア"),   [this] { callCopied(onClearLoop); });
    m.add(tr(u8"全マーカーをクリア"),   [this] { callCopied(onClearMarkers); });
    m.separator();
    m.add(tr(u8"小節を表示"),   showBars(true),  true, barsRowVisible);
    m.add(tr(u8"小節を非表示"), showBars(false), true, !barsRowVisible);
    m.separator();
    m.add(tr(u8"時刻を表示"),   showTime(true),  true, timeRowVisible);
    m.add(tr(u8"時刻を非表示"), showTime(false), true, !timeRowVisible);
    m.show(*this, {});
}
