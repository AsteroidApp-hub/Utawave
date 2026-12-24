// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PianoRollPainter.h"
#include "../AppColours.h"

using GridLine = GridSnapMath::Line;
static constexpr int kTopH = PianoRollLayout::kTopH, kKeyboardW = PianoRollLayout::kKeyboardW;

void PianoRollPainter::paint(juce::Graphics& g) const
{
    g.fillAll(juce::Colour(0xff1a1c1f));
    rulerAndGrid(g);
    outsideClip(g, kTopH, layout.laneTop());
    if (const int end = clipEndX(); edit.clip.getDuration() > 0.0 && end >= kKeyboardW && end < layout.width)
    {
        g.setColour(AppColours::separatorLight);
        g.drawLine((float) end, (float) kTopH, (float) end, (float) layout.laneTop(), 1.5f);
    }
    keyboard(g);
    notes(g);
    laneFrame(g);
    if (scene.lane == ControlKind::Velocity) velocityBars(g);
    else                                     controlValues(g);
    cursors(g);
}

template <typename Fn> void PianoRollPainter::eachGridLine(Fn&& draw) const
{
    const auto&  grid  = edit.grid;
    const double left  = layout.timeAt(kKeyboardW), right = layout.timeAt(layout.width);
    const bool   fine  = grid.on() && (grid.advance(left, GridSnapMath::gridBeats(grid.mode)) - left) * layout.pixelsPerSec >= 4.0;
    grid.forEachLine(left - 1.0e-6, fine, [&](double t, GridLine kind, bool, int bar)
    {
        const int x = layout.xOf(t);
        if (t > right || x >= layout.width) return false;
        if (x >= kKeyboardW) draw(x, kind, bar);
        return true;
    });
}

// 上のボタンの段と小節番号の段、縦の線
void PianoRollPainter::rulerAndGrid(juce::Graphics& g) const
{
    static constexpr int kToolbarH = PianoRollLayout::kToolbarH;
    g.setColour(AppColours::panelBg);
    g.fillRect(0, 0, layout.width, kTopH);
    g.setColour(AppColours::separator.withAlpha(0.6f));
    g.drawLine(0.0f, (float) kToolbarH, (float) layout.width, (float) kToolbarH);
    g.setColour(AppColours::separator);
    g.drawLine(0.0f, (float) kTopH, (float) layout.width, (float) kTopH);

    g.setFont(juce::FontOptions(10.0f));
    eachGridLine([&](int x, GridLine kind, int bar)
    {
        g.setColour(kind == GridLine::Bar  ? AppColours::separatorLight
                  : kind == GridLine::Beat ? AppColours::separator : juce::Colour(0xff232527));
        g.drawLine((float) x, (float) kTopH, (float) x, (float) layout.laneTop());
        if (kind != GridLine::Bar) return;
        g.setColour(AppColours::text);
        g.drawText(juce::String(bar), x + 2, kToolbarH + 2, 40, PianoRollLayout::kRulerH - 4, juce::Justification::centredLeft);
    });
}

// クリップの終わりより右 (編集できない所) を暗くする
void PianoRollPainter::outsideClip(juce::Graphics& g, int top, int bottom) const
{
    if (edit.clip.getDuration() <= 0.0) return;
    const int x = juce::jmax(kKeyboardW, clipEndX());
    if (x >= layout.width) return;
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRect(x, top, layout.width - x, bottom - top);
}

// 再生バーとステップ入力の位置。下の欄には引かない (値の編集の邪魔になる)
void PianoRollPainter::cursors(juce::Graphics& g) const
{
    const int height = layout.laneTop() - kTopH;
    if (scene.hasPlayhead())   // クリップより前にいる間は左端に出す
        if (const int x = juce::jmax(kKeyboardW, layout.xOf(juce::jmax(0.0, scene.playhead))); x < layout.width)
        {
            g.setColour(AppColours::playhead);
            g.fillRect(x, kTopH, 1, juce::jmax(0, height));
        }
    if (! scene.step.isOn()) return;
    const int x = layout.xOf(scene.step.position());
    if (x < kKeyboardW || x >= layout.width) return;
    g.setColour(AppColours::accent);
    g.fillRect(x - 1, kTopH, 2, height);
    juce::Path mark;
    mark.addTriangle((float) x - 5.0f, (float) kTopH, (float) x + 5.0f, (float) kTopH, (float) x, (float) kTopH + 7.0f);
    g.fillPath(mark);
}

//==============================================================================
static juce::String noteName(int pitch) { return juce::MidiMessage::getMidiNoteName(pitch, true, true, 4); }   // "C4" など

void PianoRollPainter::keyboard(juce::Graphics& g) const
{
    const int rowH = layout.pitchHeight;
    g.setColour(juce::Colour(0xff222428));
    g.fillRect(0, kTopH, kKeyboardW, layout.laneTop() - kTopH);
    for (int p = 0; p <= NoteEditor::kHighestPitch; ++p)
    {
        const int y = layout.yOf(p);
        if (y + rowH < kTopH || y > layout.laneTop()) continue;
        const bool black = juce::MidiMessage::isMidiNoteBlack(p), isC = p % 12 == 0;
        const juce::Rectangle<int> key(0, y, kKeyboardW - 1, rowH - 1);
        g.setColour(black ? juce::Colour(0xff111213) : juce::Colour(0xffe8e8e8));
        g.fillRect(key);
        if (p == scene.preview.pressedKey())
        {
            g.setColour(AppColours::accent.withAlpha(0.55f));
            g.fillRect(key);
        }
        if (isC)
        {
            g.setColour(juce::Colour(0xff222428));
            g.setFont(juce::FontOptions(9.5f));
            g.drawText(noteName(p), 2, y, kKeyboardW - 4, rowH, juce::Justification::centredLeft);
        }
        g.setColour(juce::Colour(isC ? 0xff35383d : black ? 0xff202225 : 0xff2a2c2f));
        g.drawHorizontalLine(y + rowH - 1, (float) kKeyboardW, (float) layout.width);
    }
    g.setColour(AppColours::separator);
    g.drawVerticalLine(kKeyboardW - 1, (float) kTopH, (float) layout.laneTop());
}

juce::Colour PianoRollPainter::noteColour(int index) const
{
    const auto colour = edit.clip.getColour();
    return edit.selected.count(index) > 0 ? colour.brighter(0.4f) : colour;
}

void PianoRollPainter::notes(juce::Graphics& g) const
{
    const int rowH = layout.pitchHeight;
    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(layout.noteArea());
    for (int i = 0; i < (int) edit.notes.size(); ++i)
    {
        const auto& n = edit.notes[(size_t) i];
        const int x1 = layout.xOf(n.start), x2 = layout.xOf(n.end()), y = layout.yOf(n.pitch);
        if (x2 < kKeyboardW || x1 > layout.width || y + rowH < kTopH || y > layout.laneTop()) continue;
        const juce::Rectangle<int> box(x1, y + 1, juce::jmax(2, x2 - x1) - 1, rowH - 2);
        const auto colour = noteColour(i);
        g.setColour(colour);
        g.fillRect(box);
        g.setColour(juce::Colours::black.withAlpha(0.4f));
        g.drawRect(box, 1);
        if (rowH < 10 || x2 - x1 < 26) continue;   // 音の名前が入る大きさの時だけ
        g.setColour(colour.contrasting(0.7f).withAlpha(0.85f));
        g.setFont(juce::FontOptions((float) juce::jmin(10, rowH - 3)));
        g.drawText(noteName(n.pitch), x1 + 3, y + 1, x2 - x1 - 5, rowH - 2, juce::Justification::centredLeft);
    }
}

//==============================================================================
// 下の欄の下地: 背景、拍の線、左の見出し (値の目盛り)
void PianoRollPainter::laneFrame(juce::Graphics& g) const
{
    const int top = layout.laneTop(), bottom = layout.laneBottom();
    g.setColour(juce::Colour(0xff15171a));
    g.fillRect(0, top, layout.width, layout.laneHeight());
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(layout.laneArea());
        eachGridLine([&](int x, GridLine kind, int)
        {
            if (kind == GridLine::Sub) return;
            g.setColour(kind == GridLine::Bar ? juce::Colour(0xff2c2f33) : juce::Colour(0xff232527));
            g.drawVerticalLine(x, (float) (top + 1), (float) bottom);
        });
        outsideClip(g, top + 1, bottom);
    }
    g.setColour(AppColours::panelBg);
    g.fillRect(0, top, kKeyboardW, layout.laneHeight());
    g.setColour(AppColours::separator);
    g.drawVerticalLine(kKeyboardW - 1, (float) top, (float) layout.height);

    struct Scale { const char* highest; const char* middle; const char* lowest; };
    const auto scale = scene.lane == ControlKind::PitchBend ? Scale { "+8192", "0", "-8192" }
                     : scene.lane == ControlKind::Pan       ? Scale { "R63",   "C", "L64" }
                     : scene.lane == ControlKind::Sustain   ? Scale { "ON",    "",  "OFF" }
                                                            : Scale { "127",   "",  "0" };
    const auto label = [&](const char* text, int y) { g.drawText(text, 2, y, kKeyboardW - 8, 10, juce::Justification::centredRight); };
    g.setFont(juce::FontOptions(9.0f));
    g.setColour(AppColours::textDim);
    label(scale.highest, top + 23);
    label(scale.middle, (top + 23 + bottom - 12) / 2);
    label(scale.lowest, bottom - 12);

    g.setColour(AppColours::separatorLight);
    g.drawHorizontalLine(top, 0.0f, (float) layout.width);
}

// 強さの棒。ノートの頭に揃える (真ん中に置くと、長さを変えただけで棒が動く)
void PianoRollPainter::velocityBars(juce::Graphics& g) const
{
    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(layout.laneArea());
    for (int i = 0; i < (int) edit.notes.size(); ++i)
    {
        const auto& n = edit.notes[(size_t) i];
        const int x = layout.xOf(n.start) + 2;
        if (x < kKeyboardW || x > layout.width) continue;
        const int  h      = (int) (n.velocity * (layout.laneHeight() - PianoRollLayout::kScrollBarH - 10));
        const int  y      = layout.laneBottom() - 4 - h;
        const auto colour = noteColour(i);
        g.setColour(colour);
        g.fillRect(x - 2, y, 4, h);
        g.setColour(colour.withAlpha(0.5f));
        g.drawLine((float) (x - 4), (float) y, (float) (x + 4), (float) y, 1.0f);
    }
}

// ピッチベンドとコントロールチェンジ: 点と、次の点まで続く値の線
void PianoRollPainter::controlValues(juce::Graphics& g) const
{
    const auto kind = scene.lane;
    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(layout.laneArea());
    if (const int x1 = layout.xOf(scene.laneRange.from), x2 = layout.xOf(scene.laneRange.to); scene.laneRange.active && x2 > x1)
    {
        const auto range = layout.laneArea().withX(x1).withWidth(x2 - x1).withTrimmedBottom(1);
        g.setColour(AppColours::accent.withAlpha(0.15f));
        g.fillRect(range);
        g.setColour(AppColours::accent.withAlpha(0.6f));
        g.drawRect(range, 1);
    }
    if (Control::hasCentre(kind))
    {
        g.setColour(AppColours::separator);
        g.drawHorizontalLine(layout.yOfValue(Control::resting(kind), kind), (float) kKeyboardW, (float) layout.width);
    }

    const auto colour = edit.clip.getColour().brighter(0.2f);
    const int  right  = edit.clip.getDuration() > 0.0 ? juce::jmin(layout.width, clipEndX()) : layout.width;
    int  lastX = kKeyboardW;
    int  lastY = layout.yOfValue(edit.controls.valueAt(juce::jmax(0.0, layout.timeAt(kKeyboardW)), kind), kind);
    bool any   = false;
    g.setColour(colour.withAlpha(0.85f));
    for (const auto& m : edit.controls.list)
    {
        if (! Control::matches(m, kind)) continue;
        const int x = layout.xOf(m.getTimeStamp()), y = layout.yOfValue(Control::valueOf(m, kind), kind);
        if (x > lastX) g.drawHorizontalLine(lastY, (float) lastX, (float) juce::jmin(x, right));
        if (x >= kKeyboardW && x <= right)
        {
            g.drawVerticalLine(x, (float) juce::jmin(lastY, y), (float) juce::jmax(lastY, y));
            g.fillRect(x - 2, y - 2, 5, 5);
        }
        lastX = juce::jmax(lastX, x);
        lastY = y;
        any   = true;
    }
    g.setColour(colour.withAlpha(any ? 0.85f : 0.30f));   // 点が 1 つも無い時は、今の値を薄く
    if (right > lastX) g.drawHorizontalLine(lastY, (float) lastX, (float) right);
}

void PianoRollPainter::paintReadout(juce::Graphics& g) const
{
    if (scene.readout.isEmpty()) return;
    const juce::Font font(juce::FontOptions(11.0f));
    static constexpr int kHeight = 18;
    const int w = juce::GlyphArrangement::getStringWidthInt(font, scene.readout) + 12;
    const juce::Rectangle<int> box(juce::jlimit(0, juce::jmax(0, layout.width - w), scene.readoutAt.x + 14),
                                   juce::jlimit(0, juce::jmax(0, layout.height - kHeight), scene.readoutAt.y - kHeight - 6), w, kHeight);
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillRoundedRectangle(box.toFloat(), 3.0f);
    g.setColour(juce::Colours::white);
    g.setFont(font);
    g.drawText(scene.readout, box, juce::Justification::centred);
}
