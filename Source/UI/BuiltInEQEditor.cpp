// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "BuiltInEQEditor.h"
#include "EffectEditor.h"
#include "../Localisation.h"

using namespace EffectGraph;

static_assert(SpectrumScope::N == BuiltInEQ::kAnalyzerSize, "SpectrumScope/analyzer size mismatch");

namespace
{
    constexpr int   kTopH   = 34;
    constexpr int   kMargin = 12;
    const juce::Colour kBg      { 0xff141414 };
    const juce::Colour kGraphBg { 0xff1c1c1c };

    const juce::Colour kHpfCol   { 0xff4aa3ff };
    const juce::Colour kLowCol   { 0xff3da85a };
    const juce::Colour kLoMidCol { 0xff2fb0a0 };
    const juce::Colour kMidCol   { 0xffe06422 };  // accent
    const juce::Colour kHiMidCol { 0xffe05a8a };
    const juce::Colour kAirCol   { 0xffc060ff };
}

BuiltInEQEditor::BuiltInEQEditor(BuiltInEQ& e)
    : juce::AudioProcessorEditor(e), eq(e)
{
    setLookAndFeel(&laf);

    nodes = {
        { BuiltInEQ::HpfHz,   -1,                 -1,                kHpfCol   },
        { BuiltInEQ::LowHz,   BuiltInEQ::LowDb,   BuiltInEQ::LowQ,   kLowCol   },
        { BuiltInEQ::LoMidHz, BuiltInEQ::LoMidDb, BuiltInEQ::LoMidQ, kLoMidCol },
        { BuiltInEQ::MidHz,   BuiltInEQ::MidDb,   BuiltInEQ::MidQ,   kMidCol   },
        { BuiltInEQ::HiMidHz, BuiltInEQ::HiMidDb, BuiltInEQ::HiMidQ, kHiMidCol },
        { BuiltInEQ::AirHz,   BuiltInEQ::AirDb,   -1,                kAirCol   },
    };

    // プリセット
    EffectEditor::fillPresetBox(presetBox, eq, tr(u8"プリセット"));
    presetBox.onChange = [this]
    {
        const int idx = presetBox.getSelectedId() - EffectEditor::kFirstPresetId;
        if (idx >= 0) { eq.applyPreset(idx); curveDirty = true; repaint(); }
    };
    addAndMakeVisible(presetBox);

    // RESET (全バンドをフラットへ)
    resetBtn.setButtonText(tr(u8"リセット"));
    resetBtn.setColour(juce::TextButton::buttonColourId,  AppColours::buttonBg);
    resetBtn.setColour(juce::TextButton::textColourOffId, AppColours::text);
    resetBtn.onClick = [this]
    {
        eq.applyPreset(0);   // フラット (preset 0)
        presetBox.setSelectedId(EffectEditor::kFirstPresetId, juce::dontSendNotification);
        curveDirty = true;
        repaint();
    };
    addAndMakeVisible(resetBtn);

    // SPECTRUM 表示 ON/OFF
    EffectEditor::styleToggle(spectrumBtn, tr(u8"スペクトラム"), juce::Colour(0xff2f9e44));
    spectrumBtn.setClickingTogglesState(true);
    spectrumBtn.setToggleState(true, juce::dontSendNotification);
    spectrumBtn.onClick = [this]
    {
        spectrumOn = spectrumBtn.getToggleState();
        eq.setAnalyzerActive(spectrumOn);
        repaint();
    };
    addAndMakeVisible(spectrumBtn);

    eq.setAnalyzerActive(true);
    setSize(720, 420);
    startTimerHz(30);
}

BuiltInEQEditor::~BuiltInEQEditor()
{
    stopTimer();   // 破棄中に timerCallback が走らないよう先に止める
    eq.setAnalyzerActive(false);
    setLookAndFeel(nullptr);
}

// ─── 音量 ⇔ 画面の位置 ───
float BuiltInEQEditor::gainToY(double db) const
{
    const double t = juce::jlimit(0.0, 1.0, (db + kGMax) / (2.0 * kGMax));
    return (float) (graph.getBottom() - t * graph.getHeight());
}
double BuiltInEQEditor::yToGain(float y) const
{
    const double t = juce::jlimit(0.0, 1.0, (double) (graph.getBottom() - y) / juce::jmax(1, graph.getHeight()));
    return -kGMax + t * 2.0 * kGMax;
}

juce::Point<float> BuiltInEQEditor::nodePos(const Node& nd) const
{
    const float x = FrequencyAxis::toX(graph.toFloat(), eq.getP(nd.freqParam));
    const float y = gainToY(nd.gainParam >= 0 ? eq.getP(nd.gainParam) : 0.0);
    return { x, y };
}

int BuiltInEQEditor::hitTestNode(juce::Point<float> p) const
{
    std::vector<juce::Point<float>> points;
    for (const auto& nd : nodes) points.push_back(nodePos(nd));
    return nearestHandle(p, points, 18.0f);
}

juce::String BuiltInEQEditor::describe(const Node& nd) const
{
    const double hz = eq.getP(nd.freqParam);
    juce::String s = hz >= 10000.0 ? juce::String(hz / 1000.0, 0) + " kHz"
                   : hz >= 1000.0  ? juce::String(hz / 1000.0, 2) + " kHz"
                                   : juce::String((int) std::round(hz)) + " Hz";
    if (nd.gainParam >= 0) s += "   " + juce::String(eq.getP(nd.gainParam), 1) + " dB";
    if (nd.qParam >= 0)    s += "   Q " + juce::String(eq.getP(nd.qParam), 2);
    return s;
}

void BuiltInEQEditor::resized()
{
    auto area = getLocalBounds();
    auto top = area.removeFromTop(kTopH).reduced(kMargin, 5);
    resetBtn.setBounds(top.removeFromLeft(60));
    top.removeFromLeft(6);
    spectrumBtn.setBounds(top.removeFromLeft(104));
    presetBox.setBounds(top.removeFromRight(170));
    graph = area.reduced(kMargin).withTrimmedTop(0);
    curveDirty = true;   // graph 座標が変わったのでカーブ再計算
}

void BuiltInEQEditor::timerCallback()
{
    if (spectrumOn) scope.update([this](float* d, int n) { return eq.readAnalyzerSamples(d, n); });
    repaint(graph);
}

void BuiltInEQEditor::rebuildCurveIfNeeded()
{
    if (! curveDirty || graph.isEmpty()) return;
    curveDirty = false;

    const auto gf = graph.toFloat();
    const int w = juce::jmax(2, graph.getWidth());
    std::vector<double> freqs((size_t) w), db((size_t) w);
    for (int i = 0; i < w; ++i)
        freqs[(size_t) i] = FrequencyAxis::fromX(gf, gf.getX() + (float) i);
    eq.getMagnitudeResponse(freqs.data(), db.data(), w);

    const float y0 = gainToY(0.0);
    cachedCurve.clear();
    cachedCurveFill.clear();
    for (int i = 0; i < w; ++i)
    {
        const float x = gf.getX() + (float) i;
        const float y = gainToY(db[(size_t) i]);
        if (i == 0) { cachedCurve.startNewSubPath(x, y); cachedCurveFill.startNewSubPath(x, y0); cachedCurveFill.lineTo(x, y); }
        else        { cachedCurve.lineTo(x, y); cachedCurveFill.lineTo(x, y); }
    }
    cachedCurveFill.lineTo(gf.getRight() - 1.0f, y0);
    cachedCurveFill.closeSubPath();
}

void BuiltInEQEditor::paint(juce::Graphics& g)
{
    g.fillAll(kBg);
    if (graph.isEmpty()) return;
    g.setColour(kGraphBg);
    g.fillRoundedRectangle(graph.toFloat(), 4.0f);

    {
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(graph);
        drawGrid(g);
        if (spectrumOn)
        {
            const juce::Colour green { 0xff8fdf6a };
            scope.draw(g, graph.toFloat(), eq.getSampleRateForUi(), kSpectrum, green, green.withAlpha(0.75f));
        }
        rebuildCurveIfNeeded();
        g.setColour(juce::Colours::white.withAlpha(0.10f));
        g.fillPath(cachedCurveFill);
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.strokePath(cachedCurve, juce::PathStrokeType(2.0f));
    }

    drawNodes(g);
    if (const int shown = dragNode >= 0 ? dragNode : hoverNode; shown >= 0)
        drawReadout(g, nodes[(size_t) shown]);
}

void BuiltInEQEditor::drawGrid(juce::Graphics& g) const
{
    const auto r = graph.toFloat();
    g.setFont(10.0f);
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        drawVerticalMark(g, FrequencyAxis::toX(r, f), r, graph.getBottom() - 14, FrequencyAxis::label(f), 0.30f);
    for (int db = -12; db <= 12; db += 6)
    {
        const float y = gainToY(db);
        g.setColour(AppColours::rulerLine.withAlpha(db == 0 ? 0.6f : 0.28f));
        g.drawHorizontalLine((int) y, r.getX(), r.getRight());
        if (db == 0) continue;
        g.setColour(AppColours::textDim);
        g.drawText((db > 0 ? "+" : "") + juce::String(db), graph.getX() + 3, (int) y - 13, 30, 13, juce::Justification::left);
    }
}

void BuiltInEQEditor::drawNodes(juce::Graphics& g) const
{
    g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    for (int i = 0; i < (int) nodes.size(); ++i)
    {
        const auto& nd = nodes[(size_t) i];
        const bool hot = i == dragNode || i == hoverNode;
        const float size = hot ? 20.0f : 16.0f;
        const auto r = Area(size, size).withCentre(nodePos(nd));
        g.setColour(nd.colour.withAlpha(hot ? 1.0f : 0.9f));
        g.fillEllipse(r);
        g.setColour(juce::Colours::white.withAlpha(hot ? 1.0f : 0.7f));
        g.drawEllipse(r, 1.5f);
        g.setColour(juce::Colours::white);
        g.drawText(juce::String(i + 1), r, juce::Justification::centred);
    }
}

// 点のすぐ上に数字を出す (グラフからはみ出さない所へ寄せる)
void BuiltInEQEditor::drawReadout(juce::Graphics& g, const Node& nd) const
{
    const auto text = describe(nd);
    g.setFont(12.0f);
    const int w = juce::jmax(72, juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), text) + 16);
    const auto p = nodePos(nd);
    const auto r = graph.toFloat();
    const Area box(juce::jlimit(r.getX(), juce::jmax(r.getX(), r.getRight()  - (float) w), p.x - (float) w * 0.5f),
                   juce::jlimit(r.getY(), juce::jmax(r.getY(), r.getBottom() - 22.0f),     p.y - 30.0f), (float) w, 20.0f);
    g.setColour(juce::Colour(0xee0a0a0a));
    g.fillRoundedRectangle(box, 4.0f);
    g.setColour(nd.colour);
    g.drawRoundedRectangle(box, 4.0f, 1.0f);
    g.setColour(juce::Colours::white);
    g.drawText(text, box, juce::Justification::centred);
}

// ─── マウス操作 (ノードドラッグ) ───
void BuiltInEQEditor::mouseDown(const juce::MouseEvent& e)
{
    dragNode = hitTestNode(e.position);
    dragMoved = false;
    if (dragNode >= 0) dragOffset = nodePos(nodes[(size_t) dragNode]) - e.position;
}

void BuiltInEQEditor::mouseDrag(const juce::MouseEvent& e)
{
    dragMoved = dragMoved || e.getDistanceFromDragStart() >= 3;
    if (dragNode < 0 || ! dragMoved) return;
    const auto& nd = nodes[(size_t) dragNode];
    const auto pos = e.position + dragOffset;

    eq.setP(nd.freqParam, (float) FrequencyAxis::fromX(graph.toFloat(), pos.x));
    if (nd.gainParam >= 0) eq.setP(nd.gainParam, (float) yToGain(pos.y));
    valuesChanged();
}

void BuiltInEQEditor::valuesChanged()
{
    presetBox.setSelectedId(0, juce::dontSendNotification);
    curveDirty = true;
    repaint();
}

void BuiltInEQEditor::mouseUp(const juce::MouseEvent&)
{
    dragNode = -1;
}

void BuiltInEQEditor::mouseMove(const juce::MouseEvent& e)
{
    const int h = hitTestNode(e.position);
    if (h != hoverNode)
    {
        hoverNode = h;
        setMouseCursor(h >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
        repaint(graph);
    }
}

// ノード上でホイール → そのバンドの Q を調整 (ピークのみ。乗算で対数的な操作感)
void BuiltInEQEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const int h = hitTestNode(e.position);
    if (h < 0) return;
    const auto& nd = nodes[(size_t) h];
    if (nd.qParam < 0) return;   // HPF / シェルフは Q なし

    eq.setP(nd.qParam, eq.getP(nd.qParam) * std::exp(wheel.deltaY * 1.6f));
    hoverNode = h;   // 数字を出す
    valuesChanged();
}

// 内蔵 EQ の専用エディタを返す (UI 依存をこの TU に閉じ込める)
juce::AudioProcessorEditor* BuiltInEQ::createEditor()
{
    return new BuiltInEQEditor(*this);
}
