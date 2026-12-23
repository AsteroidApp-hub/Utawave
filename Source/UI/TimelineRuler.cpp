// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// タイムラインの上の目盛り: 位置の計算と描画。クリックとメニューは TimelineRuler_Mouse.cpp

#include "TimelineRuler.h"
#include "../AppColours.h"
#include "RulerRangeMath.h"
#include "TextImageCache.h"

namespace
{
const juce::Font& numberFont() { static const juce::Font f { juce::FontOptions(10.5f) }; return f; }
const juce::Font& timeFont()   { static const juce::Font f { juce::FontOptions(9.5f) };  return f; }
const juce::Font& labelFont()  { static const juce::Font f { juce::FontOptions(10.0f, juce::Font::bold) }; return f; }

const juce::Colour kTempoColour { 0xff5a8aaa };
const juce::Colour kMeterColour { 0xffaa6a2a };

constexpr int kLastBar = 100000;   // 桁違いの小節番号や壊れたテンポで、数えるのが終わらなくならないように
}

TimelineRuler::TimelineRuler()
{
    setMouseCursor(juce::MouseCursor::IBeamCursor);
}

// ── 表示する内容 ────────────────────────────────────────────────────

// 次 / 前のマーカーへの移動やドラッグは時刻順が前提。MIDI の取り込みや曲の読み込みの一覧も並べ直す
void TimelineRuler::setMarkers(const std::vector<Marker>& list)
{
    markers = list;
    std::stable_sort(markers.begin(), markers.end(), [](const Marker& a, const Marker& b) { return a.time < b.time; });
    repaint();
}

void TimelineRuler::setLoopRange(double startSecs, double endSecs, bool active)
{
    loopStart  = startSecs;
    loopEnd    = endSecs;
    loopActive = active;
    repaint();
}

void TimelineRuler::setPlayheadX(double newX)
{
    if (std::abs(newX - playheadX) < 0.5) return;
    const int was = (int) (playheadX - scrollX), now = (int) (newX - scrollX);
    playheadX = newX;
    const int left = juce::jmin(was, now) - 2;
    repaint(left, 0, juce::jmax(was, now) + 3 - left, getHeight());   // 線が動いた帯だけ
}

void TimelineRuler::beginMusicEdit()
{
    beforeEdit = editLists();
}

void TimelineRuler::commitMusicEdit()
{
    if (!beforeEdit) return;
    const auto before = *std::exchange(beforeEdit, std::nullopt);
    if (onMusicEditCommitted) onMusicEditCommitted(before, editLists());
}

// ── 位置の計算 ──────────────────────────────────────────────────────

TimelineRuler::Span TimelineRuler::rowSpan(Row row) const
{
    const int heights[] { 16, 14, 14, barsRowVisible ? 20 : 0, timeRowVisible ? 16 : 0 };
    int y = 0;
    for (int r = 0; r < (int) row; ++r) y += heights[r];
    return { y, heights[(int) row] };
}

double TimelineRuler::timeToX(double secs) const
{
    return RulerRangeMath::timeToX(secs, currentBpm, pixelsPerBeat, scrollX);
}

double TimelineRuler::xToSeconds(int x) const
{
    return juce::jmax(0.0, (x + scrollX) / (pixelsPerBeat * (currentBpm / 60.0)));
}

void TimelineRuler::getMeterAtBar1(int bar1, int& outNum, int& outDen) const
{
    outNum = firstMeter.num;
    outDen = firstMeter.den;
    for (auto& m : meterChanges)
    {
        if (m.barIndex > bar1 - 1) break;
        outNum = m.numerator;
        outDen = m.denominator;
    }
}

double TimelineRuler::bpmAt(double secs) const
{
    double bpm = currentBpm;
    for (auto& b : bpmChanges)
    {
        if (b.timeSec > secs) break;
        bpm = b.bpm;
    }
    return bpm;
}

double TimelineRuler::barStartSecs(int bar1) const
{
    double secs = 0.0;
    for (int b = 1; b < juce::jmin(bar1, kLastBar + 1); ++b)
    {
        int num, den;
        getMeterAtBar1(b, num, den);
        secs = TempoMap::advance(secs, juce::jmax(1, num), currentBpm, bpmChanges);
    }
    return secs;
}

int TimelineRuler::barAtTime(double secs) const
{
    double at = 0.0;
    for (int bar = 1; bar <= kLastBar; ++bar)
    {
        int num, den;
        getMeterAtBar1(bar, num, den);
        for (int beat = juce::jmax(1, num); --beat >= 0;)
        {
            const double next = TempoMap::advance(at, 1.0, currentBpm, bpmChanges);
            // 小節の頭ちょうどは、計算の端数があってもその小節 (位置表示の barAndBeatAtTime と同じ)
            if (next > secs + TempoMap::kBeatTouch * (next - at)) return bar;
            at = next;
        }
    }
    return kLastBar + 1;
}

// ── 描画 ────────────────────────────────────────────────────────────

void TimelineRuler::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::rulerBg);
    drawRowLines(g);
    if (pixelsPerBeat < 0.5) return;

    drawBars(g);
    drawTempoRow(g);
    drawMeterRow(g);
    drawLoopRange(g);
    drawMarkerRow(g);

    const auto x = (float) (playheadX - scrollX);
    if (x >= 0.0f && x <= (float) getWidth())
    {
        g.setColour(AppColours::playhead);
        g.fillRect(x - 1.0f, 0.0f, 2.0f, (float) getHeight());
    }
}

void TimelineRuler::drawRowLines(juce::Graphics& g) const
{
    const auto line = [&](int y) { g.drawLine(0.0f, (float) y, (float) getWidth(), (float) y, 1.0f); };
    g.setColour(AppColours::separator);
    line(rowSpan(Row::tempo).y);
    line(rowSpan(Row::meter).y);
    if (barsRowVisible) line(rowSpan(Row::bars).y);
    if (timeRowVisible) line(rowSpan(Row::time).y);
    line(getHeight() - 1);
}

// 小節を頭から順に数え、見えている所だけを描く (途中のテンポ変更で小節の幅が変わるため)
void TimelineRuler::drawBars(juce::Graphics& g) const
{
    const auto clip = g.getClipBounds();
    std::vector<double> beatTimes;   // 小節の中の拍の時刻 (先頭は小節の頭)
    double at = 0.0;
    for (int bar = 1; bar <= kLastBar; ++bar)
    {
        int num, den;
        getMeterAtBar1(bar, num, den);
        beatTimes.clear();
        for (int beat = juce::jmax(1, num); --beat >= 0;)
        {
            beatTimes.push_back(at);
            at = TempoMap::advance(at, 1.0, currentBpm, bpmChanges);
        }
        const double x = timeToX(beatTimes.front()), right = timeToX(at);
        if (x > getWidth()) break;
        if (right < 0 || right < clip.getX() || x > clip.getRight()) continue;

        if (barsRowVisible) drawBarsRow(g, bar, x, right - x, beatTimes);
        if (timeRowVisible && right - x >= 36.0)   // 狭い時は数字が重なるので出さない
        {
            const auto row  = rowSpan(Row::time);
            const int  secs = (int) (beatTimes.front() + 1.0e-6);   // 10.9999... を 0:10 にしない
            TextImageCache::getInstance().drawText(g, juce::String::formatted("%d:%02d", secs / 60, secs % 60),
                                                   (int) x + 3, row.y + 2, 60, row.h - 4,
                                                   timeFont(), AppColours::rulerText, juce::Justification::centredLeft);
        }
    }
}

// 縮小して小節が狭くなったら、線は 12px、番号は 36px 以上あくように間引く。番号は 4 の倍数だけ残す。
// 曲の頭の線と番号は、どれだけ縮小しても残す
void TimelineRuler::drawBarsRow(juce::Graphics& g, int bar, double x, double width, const std::vector<double>& beatTimes) const
{
    const auto widen = [width](int stride, double gap)
    {
        while (stride * width < gap && stride < 1000000) stride *= 2;
        return stride;
    };
    const int lineEvery  = widen(1, 12.0);
    const int labelEvery = width < 24.0 ? widen(4, 36.0) : 1;

    const auto row = rowSpan(Row::bars);
    if (bar == 1 || bar % lineEvery == 0)
    {
        g.setColour(AppColours::rulerLineBright);
        g.drawLine((float) x, (float) row.y, (float) x, (float) row.bottom(), 1.0f);
    }
    if (bar == 1 || bar % labelEvery == 0)
        TextImageCache::getInstance().drawText(g, juce::String(bar), (int) x + 3, row.y + 2, 40, row.h - 4,
                                               numberFont(), AppColours::rulerText, juce::Justification::centredLeft);
    if (width < (double) beatTimes.size() * 8.0) return;
    g.setColour(AppColours::rulerLine);
    for (size_t i = 1; i < beatTimes.size(); ++i)
    {
        const auto bx = (float) (int) timeToX(beatTimes[i]);
        g.drawLine(bx, (float) (row.y + row.h / 2), bx, (float) row.bottom(), 1.0f);
    }
}

namespace
{
// テンポと拍子の行: 下地 → 左端の今の値 → 変わる所の旗
struct ChangeRow
{
    juce::Graphics& g;
    int             y, h, width;
    juce::Colour    colour, textColour;
    juce::Rectangle<int> clip = g.getClipBounds();

    bool visible() const { return clip.getY() <= y + h && clip.getBottom() > y; }

    void background(const juce::String& now, juce::Colour nowColour) const
    {
        g.setColour(colour.withAlpha(0.15f));
        g.fillRect(0, y, width, h);
        g.setFont(labelFont());
        if (clip.getX() >= 200) return;
        g.setColour(nowColour);
        g.drawText(now, 6, y, 200, h, juce::Justification::centredLeft);
    }
    void flag(double secsX, const juce::String& text, int textWidth) const
    {
        const auto x = (float) secsX;
        if (x < -40 || x > (float) width || x + (float) textWidth < (float) clip.getX() || x > (float) clip.getRight()) return;
        g.setColour(colour);
        g.fillRect(x, (float) y, 2.0f, (float) h);
        g.setColour(textColour);
        g.drawText(text, (int) x + 4, y, textWidth, h, juce::Justification::centredLeft);
    }
};
}

// 左端に出す値は、曲の頭ではなく「今見えている左端」のもの
void TimelineRuler::drawTempoRow(juce::Graphics& g) const
{
    const auto span = rowSpan(Row::tempo);
    const ChangeRow row { g, span.y, span.h, getWidth(), kTempoColour, juce::Colour(0xffccddee) };
    if (!row.visible()) return;
    row.background(juce::String(bpmAt(xToSeconds(0)), 2) + " BPM", juce::Colour(0xffaaccdd));
    for (auto& b : bpmChanges) row.flag(timeToX(b.timeSec), juce::String(b.bpm, 1), 60);
}

void TimelineRuler::drawMeterRow(juce::Graphics& g) const
{
    const auto span = rowSpan(Row::meter);
    const ChangeRow row { g, span.y, span.h, getWidth(), kMeterColour, juce::Colour(0xffffcc88) };
    if (!row.visible()) return;
    const auto text = [](int num, int den) { return juce::String(num) + "/" + juce::String(den); };
    int num, den;
    getMeterAtBar1(barAtTime(xToSeconds(0)), num, den);
    row.background("Meter  " + text(num, den), juce::Colour(0xffddbb99));
    for (auto& m : meterChanges) row.flag(timeToX(barStartSecs(m.barIndex + 1)), text(m.numerator, m.denominator), 50);
}

// ルーラー範囲 (ループ・書き出し範囲)。小節番号の行だけを白で塗る。編集の範囲選択は青
void TimelineRuler::drawLoopRange(juce::Graphics& g) const
{
    const auto row = rowSpan(Row::bars);
    const auto x1 = (float) timeToX(loopStart), x2 = (float) timeToX(loopEnd);
    if (loopEnd <= loopStart || row.h <= 0 || x2 <= 0.0f || x1 >= (float) getWidth()) return;

    const auto y = (float) row.y, h = (float) row.h;
    const auto white = [&](float alpha) { g.setColour(juce::Colours::white.withAlpha(alpha)); };
    white(loopActive ? 0.22f : 0.12f);
    g.fillRect(x1, y, x2 - x1, h);
    white(loopActive ? 0.85f : 0.55f);
    g.drawLine(x1, y, x1, y + h, 1.5f);
    g.drawLine(x2, y, x2, y + h, 1.5f);

    constexpr float tw = 7.0f, th = 9.0f;   // 両端の三角
    if (x2 - x1 <= tw * 2.0f) return;
    white(loopActive ? 0.95f : 0.7f);
    juce::Path left, right;
    left .addTriangle(x1, y, x1 + tw, y, x1, y + th);
    right.addTriangle(x2, y, x2 - tw, y, x2, y + th);
    g.fillPath(left);
    g.fillPath(right);
}

void TimelineRuler::drawMarkerRow(juce::Graphics& g) const
{
    const auto row = rowSpan(Row::marker);
    g.setColour(juce::Colour(0xff2a2a2a));
    g.fillRect(0, row.y, getWidth(), row.h);
    g.setFont(numberFont());
    for (auto& m : markers)
    {
        const auto x = (float) timeToX(m.time);
        if (x < -10.0f || x > (float) getWidth() + 10.0f) continue;
        g.setColour(useMarkerColors ? m.colour : Marker().colour);
        juce::Path flag;
        flag.addTriangle(x, (float) row.y, x + 12.0f, (float) row.y, x, (float) (row.bottom() - 2));
        g.fillPath(flag);
        g.drawText(m.name.isEmpty() ? juce::String("Marker") : m.name, (int) x + 14, row.y, 200, row.h,
                   juce::Justification::centredLeft, true);
    }
}
