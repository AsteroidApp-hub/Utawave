// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールの描画。1 つの見た目 = 1 関数

#include "PianoRollEditor.h"
#include "../AppColours.h"

void PianoRollEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff1a1c1f));
    drawRulerAndGrid(g);
    drawOutsideClip(g, topH(), laneTop());
    if (const int end = timeToX(clip.getDuration()); clip.getDuration() > 0.0 && end >= keyboardW && end < getWidth())
    {
        g.setColour(AppColours::separatorLight);
        g.drawLine((float) end, (float) topH(), (float) end, (float) laneTop(), 1.5f);
    }
    drawKeyboard(g);
    drawNotes(g);
    drawLaneFrame(g);
    if (ctrlLane == CtrlLane::Velocity) drawVelocityBars(g);
    else                                drawCtrlLane(g);
    drawCursors(g);
    drawDragGuides(g);
    drawValueReadout(g);
}

// 上のボタンの段と小節番号の段、縦のグリッド線
void PianoRollEditor::drawRulerAndGrid(juce::Graphics& g) const
{
    using Line = GridSnapMath::Line;
    g.setColour(AppColours::panelBg);
    g.fillRect(0, 0, getWidth(), topH());
    g.setColour(AppColours::separator.withAlpha(0.6f));
    g.drawLine(0.0f, (float) toolbarH, (float) getWidth(), (float) toolbarH);
    g.setColour(AppColours::separator);
    g.drawLine(0.0f, (float) topH(), (float) getWidth(), (float) topH());

    g.setFont(juce::FontOptions(10.0f));
    drawGridLines([&](int x, Line kind, int bar)
    {
        g.setColour(kind == Line::Bar  ? AppColours::separatorLight
                  : kind == Line::Beat ? AppColours::separator : juce::Colour(0xff232527));
        g.drawLine((float) x, (float) topH(), (float) x, (float) laneTop());
        if (kind != Line::Bar) return;
        g.setColour(AppColours::text);
        g.drawText(juce::String(bar), x + 2, toolbarH + 2, 40, rulerH - 4, juce::Justification::centredLeft);
    });
}

// クリップの終わりより右 (編集できない所) を暗くする
void PianoRollEditor::drawOutsideClip(juce::Graphics& g, int top, int bottom) const
{
    if (clip.getDuration() <= 0.0) return;
    const int x = juce::jmax(keyboardW, timeToX(clip.getDuration()));
    if (x >= getWidth()) return;
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRect(x, top, getWidth() - x, bottom - top);
}

// 再生バーとステップ入力の位置。下の欄には引かない (数値の編集の邪魔になる)
void PianoRollEditor::drawCursors(juce::Graphics& g) const
{
    const int top = topH(), height = laneTop() - topH();
    if (playheadSec > -1e6)   // クリップより前にいる間は左端に出す
        if (const int x = juce::jmax(keyboardW, timeToX(juce::jmax(0.0, playheadSec))); x < getWidth())
        {
            g.setColour(AppColours::playhead);
            g.fillRect(x, top, 1, juce::jmax(0, height));
        }
    if (! stepMode) return;
    const int x = timeToX(juce::jmax(0.0, stepPosSec));
    if (x < keyboardW || x >= getWidth()) return;
    g.setColour(AppColours::accent);
    g.fillRect(x - 1, top, 2, height);
    juce::Path mark;
    mark.addTriangle((float) x - 5.0f, (float) top, (float) x + 5.0f, (float) top, (float) x, (float) top + 7.0f);
    g.fillPath(mark);
}

// ドラッグ中の目印: 範囲選択の囲みと、強さをまとめて付ける線
void PianoRollEditor::drawDragGuides(juce::Graphics& g) const
{
    if (dragMode == DragMode::RubberBand && ! rubberBand.isEmpty())
    {
        g.setColour(AppColours::accent.withAlpha(0.15f));
        g.fillRect(rubberBand);
        g.setColour(AppColours::accent.withAlpha(0.8f));
        g.drawRect(rubberBand, 1);
    }
    if (dragMode == DragMode::VelocityRamp && ctrlLane == CtrlLane::Velocity)
    {
        auto yOf = [this](float v) { return (float) (laneBottom() - (int) (v * (float) (laneBottom() - laneTop()))); };
        juce::Graphics::ScopedSaveState ss(g);
        clipToLane(g);
        g.setColour(AppColours::accent.withAlpha(0.9f));
        g.drawLine((float) timeToX(rampT0), yOf(rampV0), (float) timeToX(rampT1), yOf(rampV1), 1.5f);
    }
}

// 下の欄の中身だけに描く (左の見出しと、下のスクロールバーを除く)
void PianoRollEditor::clipToLane(juce::Graphics& g) const
{
    g.reduceClipRegion(keyboardW, laneTop() + 1, juce::jmax(0, getWidth() - keyboardW),
                       juce::jmax(0, laneBottom() - laneTop() - 1));
}

// 下の欄の下地: 背景、拍の線、左の見出し (値の目盛り)
void PianoRollEditor::drawLaneFrame(juce::Graphics& g) const
{
    using Line = GridSnapMath::Line;
    const int top = laneTop(), bottom = laneBottom();
    g.setColour(juce::Colour(0xff15171a));
    g.fillRect(0, top, getWidth(), velocityH);
    {
        juce::Graphics::ScopedSaveState ss(g);
        clipToLane(g);
        drawGridLines([&](int x, Line kind, int)
        {
            if (kind == Line::Sub) return;
            g.setColour(kind == Line::Bar ? juce::Colour(0xff2c2f33) : juce::Colour(0xff232527));
            g.drawVerticalLine(x, (float) (top + 1), (float) bottom);
        });
        drawOutsideClip(g, top + 1, bottom);
    }
    g.setColour(AppColours::panelBg);
    g.fillRect(0, top, keyboardW, velocityH);
    g.setColour(AppColours::separator);
    g.drawVerticalLine(keyboardW - 1, (float) top, (float) getHeight());

    struct Scale { const char* highest; const char* middle; const char* lowest; };
    const auto scale = ctrlLane == CtrlLane::PitchBend ? Scale { "+8192", "0", "-8192" }
                     : ctrlLane == CtrlLane::Pan       ? Scale { "R63",   "C", "L64" }
                     : ctrlLane == CtrlLane::Sustain   ? Scale { "ON",    "",  "OFF" }
                                                       : Scale { "127",   "",  "0" };
    auto label = [&](const char* text, int y) { g.drawText(text, 2, y, keyboardW - 8, 10, juce::Justification::centredRight); };
    g.setFont(juce::FontOptions(9.0f));
    g.setColour(AppColours::textDim);
    label(scale.highest, top + 23);
    label(scale.middle, (top + 23 + bottom - 12) / 2);
    label(scale.lowest, bottom - 12);

    g.setColour(AppColours::separatorLight);
    g.drawHorizontalLine(top, 0.0f, (float) getWidth());
}

// 強さの棒。ノートの頭に揃える (真ん中に置くと、長さを変えただけで棒が動く)
void PianoRollEditor::drawVelocityBars(juce::Graphics& g) const
{
    juce::Graphics::ScopedSaveState ss(g);
    clipToLane(g);
    for (int i = 0; i < (int) notes.size(); ++i)
    {
        const auto& n = notes[(size_t) i];
        const int x = timeToX(n.startSec) + 2;
        if (x < keyboardW || x > getWidth()) continue;
        const int  h   = (int) (n.velocity * (velocityH - kScrollBarH - 10));
        const int  y   = laneBottom() - 4 - h;
        const auto col = noteColour(i);
        g.setColour(col);
        g.fillRect(x - 2, y, 4, h);
        g.setColour(col.withAlpha(0.5f));
        g.drawLine((float) (x - 4), (float) y, (float) (x + 4), (float) y, 1.0f);
    }
}

// ピッチベンドとコントロールチェンジ: 点と、次の点まで続く値の線
void PianoRollEditor::drawCtrlLane(juce::Graphics& g) const
{
    juce::Graphics::ScopedSaveState ss(g);
    clipToLane(g);
    if (const int x1 = timeToX(ctrlSelT1), x2 = timeToX(ctrlSelT2); ctrlSelActive && x2 > x1)
    {
        const juce::Rectangle<int> range(x1, laneTop() + 1, x2 - x1, laneBottom() - laneTop() - 2);
        g.setColour(AppColours::accent.withAlpha(0.15f));
        g.fillRect(range);
        g.setColour(AppColours::accent.withAlpha(0.6f));
        g.drawRect(range, 1);
    }
    if (ctrlLane == CtrlLane::PitchBend || ctrlLane == CtrlLane::Pan)   // 真ん中が 0 のもの
    {
        g.setColour(AppColours::separator);
        g.drawHorizontalLine(laneValueToY(ctrlLane == CtrlLane::PitchBend ? 8192 : 64, ctrlLane), (float) keyboardW, (float) getWidth());
    }

    const auto col   = clip.getColour().brighter(0.2f);
    const int  right = clip.getDuration() > 0.0 ? juce::jmin(getWidth(), timeToX(clip.getDuration())) : getWidth();
    int  prevX = keyboardW;
    int  prevY = laneValueToY(laneEffectiveValueAt(juce::jmax(0.0, xToTime(keyboardW)), ctrlLane), ctrlLane);
    bool any   = false;
    g.setColour(col.withAlpha(0.85f));
    for (const auto& m : ctrlMsgs)
    {
        if (! msgMatchesLane(m, ctrlLane)) continue;
        const int x = timeToX(m.getTimeStamp());
        const int y = laneValueToY(laneMessageValue(m, ctrlLane), ctrlLane);
        if (x > prevX) g.drawHorizontalLine(prevY, (float) prevX, (float) juce::jmin(x, right));
        if (x >= keyboardW && x <= right)
        {
            g.drawVerticalLine(x, (float) juce::jmin(prevY, y), (float) juce::jmax(prevY, y));
            g.fillRect(x - 2, y - 2, 5, 5);
        }
        prevX = juce::jmax(prevX, x);
        prevY = y;
        any   = true;
    }
    g.setColour(col.withAlpha(any ? 0.85f : 0.30f));   // 点が 1 つも無い時は、今の値を薄く
    if (right > prevX) g.drawHorizontalLine(prevY, (float) prevX, (float) right);
}

void PianoRollEditor::drawKeyboard(juce::Graphics& g) const
{
    g.setColour(juce::Colour(0xff222428));
    g.fillRect(0, topH(), keyboardW, laneTop() - topH());
    for (int p = minPitch; p <= maxPitch; ++p)
    {
        const int y = pitchToY(p);
        if (y + pitchHeight < topH() || y > laneTop()) continue;
        const bool black = juce::MidiMessage::isMidiNoteBlack(p), isC = p % 12 == 0;
        const juce::Rectangle<int> key(0, y, keyboardW - 1, pitchHeight - 1);
        g.setColour(black ? juce::Colour(0xff111213) : juce::Colour(0xffe8e8e8));
        g.fillRect(key);
        if (p == auditionPitch)   // 押して鳴らしている鍵
        {
            g.setColour(AppColours::accent.withAlpha(0.55f));
            g.fillRect(key);
        }
        if (isC)
        {
            g.setColour(juce::Colour(0xff222428));
            g.setFont(juce::FontOptions(9.5f));
            g.drawText(noteNameFor(p), 2, y, keyboardW - 4, pitchHeight, juce::Justification::centredLeft);
        }
        g.setColour(juce::Colour(isC ? 0xff35383d : black ? 0xff202225 : 0xff2a2c2f));
        g.drawHorizontalLine(y + pitchHeight - 1, (float) keyboardW, (float) getWidth());
    }
    g.setColour(AppColours::separator);
    g.drawVerticalLine(keyboardW - 1, (float) topH(), (float) laneTop());
}

juce::Colour PianoRollEditor::noteColour(int noteIdx) const
{
    return selected.count(noteIdx) > 0 ? clip.getColour().brighter(0.4f) : clip.getColour();
}

void PianoRollEditor::drawNotes(juce::Graphics& g) const
{
    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(keyboardW, topH(), juce::jmax(0, getWidth() - keyboardW), juce::jmax(0, laneTop() - topH()));
    for (int i = 0; i < (int) notes.size(); ++i)
    {
        const auto& n = notes[(size_t) i];
        const int x1 = timeToX(n.startSec), x2 = timeToX(n.startSec + n.durationSec), y = pitchToY(n.pitch);
        if (x2 < keyboardW || x1 > getWidth() || y + pitchHeight < topH() || y > laneTop()) continue;
        const juce::Rectangle<int> box(x1, y + 1, juce::jmax(2, x2 - x1) - 1, pitchHeight - 2);
        const auto col = noteColour(i);
        g.setColour(col);
        g.fillRect(box);
        g.setColour(juce::Colours::black.withAlpha(0.4f));
        g.drawRect(box, 1);
        if (pitchHeight < 10 || x2 - x1 < 26) continue;   // 音の名前が入る大きさの時だけ
        g.setColour(col.contrasting(0.7f).withAlpha(0.85f));
        g.setFont(juce::FontOptions((float) juce::jmin(10, pitchHeight - 3)));
        g.drawText(noteNameFor(n.pitch), x1 + 3, y + 1, x2 - x1 - 5, pitchHeight - 2, juce::Justification::centredLeft);
    }
}

// 音の名前 ("C4" など)
juce::String PianoRollEditor::noteNameFor(int pitch)
{
    return juce::MidiMessage::getMidiNoteName(pitch, true, true, 4);
}

void PianoRollEditor::drawValueReadout(juce::Graphics& g) const
{
    if (ctrlReadout.isEmpty()) return;
    g.setFont(juce::FontOptions(11.0f));
    const int w = juce::GlyphArrangement::getStringWidthInt(
                      juce::Font(juce::FontOptions(11.0f)), ctrlReadout) + 12;
    const int h = 18;
    int x = ctrlReadoutPos.x + 14;
    int y = ctrlReadoutPos.y - h - 6;
    x = juce::jlimit(0, juce::jmax(0, getWidth() - w), x);
    y = juce::jlimit(0, juce::jmax(0, getHeight() - h), y);
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillRoundedRectangle((float) x, (float) y, (float) w, (float) h, 3.0f);
    g.setColour(juce::Colours::white);
    g.drawText(ctrlReadout, x, y, w, h, juce::Justification::centred);
}

// 見えている範囲のグリッド線を渡す (x 座標, 種類, 小節番号)。詰まりすぎる細線は省く
void PianoRollEditor::drawGridLines(const std::function<void(int, GridSnapMath::Line, int)>& draw) const
{
    const double at    = clip.getStartPosition();
    const double right = xToTime(getWidth());
    const double left  = xToTime(keyboardW);
    const bool   fine  = gridOn() && (moveByBeats(left, GridSnapMath::gridBeats(snapMode)) - left) * pixelsPerSec >= 4.0;
    GridSnapMath::forEachLine(at + left - 1.0e-6, fine ? snapMode : SnapMode::Off, timing,
        [&](double t, GridSnapMath::Line kind, bool, int bar)
        {
            const int x = timeToX(t - at);
            if (t - at > right || x >= getWidth()) return false;
            if (x >= keyboardW) draw(x, kind, bar);
            return true;
        });
}
