// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 左のトラック欄の 1 トラック分: 描画とメーター

#include "TrackHeaderView.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "Meter.h"

namespace
{
    constexpr int kMeterX = 30, kMeterH = 6, kPeakY = 60, kVuY = 69;
    const juce::Colour kMeterBack { 0xff1a1a1a }, kVuBlue { 0xff5599cc }, kSoloBlue { 0xff44aaff };

    // 角の丸い小さなボタン (テイクの ↑ と S)
    void drawSmallButton(juce::Graphics& g, juce::Rectangle<int> area, const juce::String& text, const juce::Font& font,
                         juce::Colour back, juce::Colour textColour)
    {
        g.setColour(back);
        g.fillRoundedRectangle(area.toFloat(), 2.0f);
        g.setColour(textColour);
        g.setFont(font);
        g.drawText(text, area, juce::Justification::centred);
        g.setColour(AppColours::separator);
        g.drawRoundedRectangle(area.toFloat(), 2.0f, 1.0f);
    }
    void drawLine(juce::Graphics& g, int left, int right, int bottom, float thickness = 1.0f)
    {
        g.drawLine((float) left, (float) bottom - 1.0f, (float) right, (float) bottom - 1.0f, thickness);
    }
}

void TrackHeaderView::paint(juce::Graphics& g)
{
    drawBackground(g);
    if (track.isInsertSlotsVisible() && getWidth() > controlsWidth + 8) drawInserts(g);
    drawRowLabels(g);
    if (rows().meters && !track.isClickTrack()) drawMeters(g);
    if (takesShown()) drawTakes(g);

    if (takesShown())
    {
        g.setColour(AppColours::separatorLight.withAlpha(0.5f));
        drawLine(g, 4, getWidth() - 4, getHeight(), 2.0f);
    }
    else
    {
        g.setColour(AppColours::separator);
        drawLine(g, 0, getWidth(), getHeight());
    }
}

void TrackHeaderView::drawBackground(juce::Graphics& g)
{
    const int h = mainHeight();
    const int controls = track.isInsertSlotsVisible() ? controlsRight() : getWidth();   // INS の枠は塗らない

    g.fillAll(AppColours::headerBg);
    if (selected)
    {
        g.setColour(AppColours::accent.withAlpha(0.12f));
        g.fillRect(0, 0, controls, h);
        g.setColour(AppColours::accent.withAlpha(0.6f));
        g.drawRect(0, 0, controls, h, 1);
    }
    g.setColour(track.getColour());
    g.fillRect(0, 0, 4, getHeight());

    if (track.isFolderTrack())   // まとめ役だと分かるように、トラックの色を薄く敷く
    {
        g.setColour(track.getColour().withAlpha(0.10f));
        g.fillRect(4, 0, controls - 4, h);
    }
    if (track.isRecArmed())
    {
        g.setColour(AppColours::recRed.withAlpha(0.08f));
        g.fillRect(4, 0, getWidth() - 4, h);
    }
}

// 枠は縮めず、トラックが低い時は下を隠す
void TrackHeaderView::drawInserts(juce::Graphics& g)
{
    const int h = mainHeight();
    g.setColour(juce::Colour(0xff121316));
    g.fillRect(controlsWidth, 0, 4, h);
    g.setColour(juce::Colour(0xff232529));
    g.fillRect(controlsWidth + 4, 0, getWidth() - controlsWidth - 4, h);

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(controlsWidth, 0, getWidth() - controlsWidth, juce::jmin(insFrameH, h));
    paintRack(g);
}

void TrackHeaderView::drawRowLabels(juce::Graphics& g)
{
    g.setColour(AppColours::textDim);
    g.setFont(juce::FontOptions(10.0f));
    const auto label = [&g](const char* text, int x, int y) { g.drawText(text, x, y, 22, 12, juce::Justification::centredLeft); };
    if (rows().vol)                  label("Vol", 6, 30);
    if (rows().pan && showsPan())    label("Pan", 6, 44);
    if (rows().pan && showsReverb()) label("Rev", panSlider.getRight() + 6, 44);
}

// 左右の大きい方を 1 本で出す
void TrackHeaderView::drawMeters(juce::Graphics& g)
{
    const int width = controlsRight() - kMeterX - 4;
    const auto xOf  = [width](float db) { return (int) (MeterDraw::dbToNorm(db) * (float) width); };
    // limit までは below、その先は above の色。limit の位置に線を引く
    const auto draw = [&](int y, float db, float limit, juce::Colour below, juce::Colour above)
    {
        g.setColour(kMeterBack);
        g.fillRect(kMeterX, y, width, kMeterH);
        const int level = xOf(db), edge = xOf(limit);
        g.setColour(below);
        g.fillRect(kMeterX, y, juce::jmin(level, edge), kMeterH);
        if (level > edge)
        {
            g.setColour(above);
            g.fillRect(kMeterX + edge, y, level - edge, kMeterH);
        }
    };
    const auto mark = [&](int y, float limit)
    {
        if (limit <= -60.0f || limit >= 0.0f) return;
        const auto x = (float) (kMeterX + xOf(limit));
        g.setColour(AppColours::accent.withAlpha(0.7f));
        g.drawLine(x, (float) (y - 1), x, (float) (y + kMeterH + 1), 1.0f);
    };

    draw(kPeakY, juce::jmax(inPeakL, inPeakR), MeterDraw::kYellowDb, AppColours::meterGreen, AppColours::meterYellow);
    if (peakClipShown)   // 0 dBFS に届いた: 右端を赤く
    {
        const int red = juce::jmax(3, width / 36);
        g.setColour(AppColours::meterRed);
        g.fillRect(kMeterX + width - red, kPeakY, red, kMeterH);
    }
    draw(kVuY, juce::jmax(inVUL, inVUR), vuReferenceLevel, kVuBlue, AppColours::meterYellow);
    mark(kPeakY, MeterDraw::kYellowDb);
    mark(kVuY, vuReferenceLevel);

    g.setColour(AppColours::textDim);
    g.setFont(juce::FontOptions(9.0f));
    g.drawText("Peak", 6, kPeakY - 1, 22, kMeterH + 2, juce::Justification::centredLeft);
    g.drawText("VU",   6, kVuY - 1,   22, kMeterH + 2, juce::Justification::centredLeft);
}

void TrackHeaderView::drawTakes(juce::Graphics& g)
{
    const int w = getWidth(), h = track.getLaneHeight();
    g.setColour(AppColours::separator);
    drawLine(g, 0, w, mainHeight());

    for (int li = 1; li < track.getLaneCount(); ++li)
    {
        const int y = track.getLaneTop(li);
        g.setColour(AppColours::panelBg.darker(0.15f));
        g.fillRect(subLaneIndent, y, w - subLaneIndent, h);
        g.setColour(AppColours::background.withAlpha(0.8f));
        g.fillRect(4, y, subLaneIndent - 4, h);
        g.setColour(track.getColour().withAlpha(0.6f));
        g.fillRect(subLaneIndent - 3, y + 5, 2, h - 10);

        g.setColour(AppColours::textDim);
        g.setFont(juce::FontOptions(11.0f));
        g.drawText("Take " + juce::String(li), subLaneIndent + 4, y + (h - 16) / 2, 80, 16, juce::Justification::centredLeft);

        const auto* lane  = track.getLane(li);
        const bool soloed = lane != nullptr && lane->soloed, usable = canPromote(li);
        drawSmallButton(g, takeButtonArea(TakeButton::solo, li), "S", juce::FontOptions(11.0f),
                        soloed ? kSoloBlue : AppColours::buttonBg, soloed ? juce::Colours::black : AppColours::textDim);
        drawSmallButton(g, takeButtonArea(TakeButton::promote, li), juce::String::fromUTF8(u8"↑"), juce::FontOptions(12.0f, juce::Font::bold),
                        usable ? AppColours::accent : AppColours::buttonBg,
                        usable ? juce::Colours::black : AppColours::textDim.withAlpha(0.45f));
        drawLine(g, 0, w, y + h);
    }
}

// Peak は上がる時だけすぐ、下がる時はゆっくり。VU は上下とも穏やかに動かす
void TrackHeaderView::updateInputLevels(float peakL, float peakR, float vuL, float vuR)
{
    const auto peak = [](float now, float target) { return target >= now ? target : now * 0.78f + target * 0.22f; };
    const auto vu   = [](float now, float target) { return now * 0.62f + target * 0.38f; };
    const float pl = peak(inPeakL, peakL), pr = peak(inPeakR, peakR), vl = vu(inVUL, vuL), vr = vu(inVUR, vuR);

    // 割れたかどうかは、ならす前の値で見る。停止後のメーターの更新は 1500ms で終わるので、
    // 赤が消えないまま残らないように、必ずそれより短くする
    constexpr juce::uint32 holdMs = 1200;
    const auto now = juce::Time::getMillisecondCounter();
    if (juce::jmax(peakL, peakR) >= MeterDraw::kRedDb) peakClipUntilMs = now + holdMs;
    const bool clip = now < peakClipUntilMs;

    const auto same = [](float a, float b) { return std::abs(a - b) < 0.3f; };   // 見て分からない差は描き直さない
    if (clip == peakClipShown && same(pl, inPeakL) && same(pr, inPeakR) && same(vl, inVUL) && same(vr, inVUR)) return;

    inPeakL = pl; inPeakR = pr; inVUL = vl; inVUR = vr;
    peakClipShown = clip;
    repaint(0, kPeakY - 2, controlsRight(), 20);
}
