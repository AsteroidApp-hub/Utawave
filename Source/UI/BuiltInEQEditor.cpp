// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "BuiltInEQEditor.h"
#include "../Localisation.h"

using namespace EffectGraph;

static_assert(SpectrumScope::N == BuiltInEQ::kAnalyzerSize, "SpectrumScope/analyzer size mismatch");

BuiltInEQEditor::BuiltInEQEditor(BuiltInEQ& e)
    : EffectEditor(e, {}, "EQ", 212), eq(e)
{
    nodes = {
        { BuiltInEQ::HpfHz,   -1,                 -1 },
        { BuiltInEQ::LowHz,   BuiltInEQ::LowDb,   BuiltInEQ::LowQ },
        { BuiltInEQ::LoMidHz, BuiltInEQ::LoMidDb, BuiltInEQ::LoMidQ },
        { BuiltInEQ::MidHz,   BuiltInEQ::MidDb,   BuiltInEQ::MidQ },
        { BuiltInEQ::HiMidHz, BuiltInEQ::HiMidDb, BuiltInEQ::HiMidQ },
        { BuiltInEQ::AirHz,   BuiltInEQ::AirDb,   -1 },
    };

    for (int i = 0; i < (int) bands.size(); ++i)
    {
        auto& button = bands[(size_t) i];
        const auto& node = nodes[(size_t) i];
        button.setButtonText(tr(eq.getParamInfo(node.gainParam < 0 ? node.freqParam : node.gainParam).label));
        button.onClick = [this, i] { selectBand(i); };
        addAndMakeVisible(button);
    }

    // RESET (全バンドをフラットへ)
    resetBtn.setButtonText(tr(u8"リセット"));
    resetBtn.setColour(juce::TextButton::buttonColourId,  AppColours::buttonBg);
    resetBtn.setColour(juce::TextButton::textColourOffId, AppColours::text);
    resetBtn.onClick = [this] { applyPreset(0); };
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
    selectBand(3);
}

BuiltInEQEditor::~BuiltInEQEditor()
{
    eq.setAnalyzerActive(false);
}

// ─── 音量 ⇔ 画面の位置 ───
float BuiltInEQEditor::gainToY(double db) const
{
    const double t = juce::jlimit(0.0, 1.0, (db + kGMax) / (2.0 * kGMax));
    return (float) (plot.getBottom() - t * plot.getHeight());
}
double BuiltInEQEditor::yToGain(float y) const
{
    const double t = juce::jlimit(0.0, 1.0, (double) (plot.getBottom() - y) / juce::jmax(1, plot.getHeight()));
    return -kGMax + t * 2.0 * kGMax;
}

juce::Point<float> BuiltInEQEditor::nodePos(const Node& nd) const
{
    const float x = FrequencyAxis::toX(plot.toFloat(), eq.getP(nd.freqParam));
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

void BuiltInEQEditor::selectBand(int index)
{
    if (selectedBand == index) return;
    selectedBand = index;
    for (int i = 0; i < (int) bands.size(); ++i)
        bands[(size_t) i].setToggleState(i == index, juce::dontSendNotification);
    const auto& node = nodes[(size_t) index];
    std::vector<int> params { node.freqParam };
    if (node.gainParam >= 0) params.push_back(node.gainParam);
    if (node.qParam >= 0) params.push_back(node.qParam);
    setKnobs(params);
    repaint();
}

void BuiltInEQEditor::layoutOverlay(juce::Rectangle<int> area)
{
    resetBtn.setBounds(area.getRight() - 72, 16, 72, 30);
    spectrumBtn.setBounds(area.getRight() - 202, 16, 124, 30);
    for (int i = 0; i < (int) bands.size(); ++i)
        bands[(size_t) i].setBounds(area.getX() + (i % 3) * 79, area.getBottom() + 29 + (i / 3) * 42, 74, 36);
    plot = area.reduced(16, 12);
    curveDirty = true;
}

void BuiltInEQEditor::refreshControls()
{
    // プリセット・ノブ・外部からの復元もカーブに反映する。
    for (int i = 0; i < (int) lastValues.size(); ++i)
    {
        const auto value = eq.getP(i);
        if (std::exchange(lastValues[(size_t) i], value) != value) curveDirty = true;
    }
}

void BuiltInEQEditor::onTick()
{
    if (spectrumOn) scope.update([this](float* d, int n) { return eq.readAnalyzerSamples(d, n); });
}

void BuiltInEQEditor::rebuildCurveIfNeeded()
{
    if (! curveDirty || plot.isEmpty()) return;
    curveDirty = false;

    const auto gf = plot.toFloat();
    const int w = juce::jmax(2, plot.getWidth());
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

void BuiltInEQEditor::paintGraph(juce::Graphics& g, Area)
{
    if (plot.isEmpty()) return;
    drawGrid(g);
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(plot);
        if (spectrumOn)
            scope.draw(g, plot.toFloat(), eq.getSampleRateForUi(), kSpectrum, mint, mint.withAlpha(0.75f));
        rebuildCurveIfNeeded();
        g.setColour(ember.withAlpha(0.15f));
        g.fillPath(cachedCurveFill);
        g.setColour(ember);
        g.strokePath(cachedCurve, juce::PathStrokeType(2.0f));
    }

    drawNodes(g);
    if (const int shown = dragNode >= 0 ? dragNode : hoverNode; shown >= 0)
        drawReadout(g, nodes[(size_t) shown]);
}

void BuiltInEQEditor::drawGrid(juce::Graphics& g) const
{
    const auto r = plot.toFloat();
    g.setFont(10.0f);
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        drawVerticalMark(g, FrequencyAxis::toX(r, f), r, plot.getBottom() - 14, FrequencyAxis::label(f), 0.30f);
    for (int db = -12; db <= 12; db += 6)
    {
        const float y = gainToY(db);
        g.setColour(AppColours::rulerLine.withAlpha(db == 0 ? 0.6f : 0.28f));
        g.drawHorizontalLine((int) y, r.getX(), r.getRight());
        if (db == 0) continue;
        g.setColour(muted);
        g.drawText((db > 0 ? "+" : "") + juce::String(db), plot.getX() + 3, (int) y - 13, 30, 13, juce::Justification::left);
    }
}

void BuiltInEQEditor::drawNodes(juce::Graphics& g) const
{
    g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    for (int i = 0; i < (int) nodes.size(); ++i)
    {
        const auto& nd = nodes[(size_t) i];
        const bool hot = i == dragNode || i == hoverNode || i == selectedBand;
        const float size = hot ? 20.0f : 16.0f;
        const auto r = Area(size, size).withCentre(nodePos(nd));
        g.setColour(hot ? ember : screen);
        g.fillEllipse(r);
        g.setColour(ember);
        g.drawEllipse(r, 1.5f);
        g.setColour(hot ? screen : juce::Colours::white);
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
    const auto r = plot.toFloat();
    const Area box(juce::jlimit(r.getX(), juce::jmax(r.getX(), r.getRight()  - (float) w), p.x - (float) w * 0.5f),
                   juce::jlimit(r.getY(), juce::jmax(r.getY(), r.getBottom() - 22.0f),     p.y - 30.0f), (float) w, 20.0f);
    g.setColour(juce::Colour(0xee0a0a0a));
    g.fillRoundedRectangle(box, 4.0f);
    g.setColour(ember);
    g.drawRoundedRectangle(box, 4.0f, 1.0f);
    g.setColour(juce::Colours::white);
    g.drawText(text, box, juce::Justification::centred);
}

// ─── マウス操作 (ノードドラッグ) ───
void BuiltInEQEditor::mouseDown(const juce::MouseEvent& e)
{
    dragNode = hitTestNode(e.position);
    dragMoved = false;
    if (dragNode >= 0)
    {
        selectBand(dragNode);
        dragOffset = nodePos(nodes[(size_t) dragNode]) - e.position;
    }
}

void BuiltInEQEditor::mouseDrag(const juce::MouseEvent& e)
{
    dragMoved = dragMoved || e.getDistanceFromDragStart() >= 3;
    if (dragNode < 0 || ! dragMoved) return;
    const auto& nd = nodes[(size_t) dragNode];
    const auto pos = e.position + dragOffset;

    eq.setP(nd.freqParam, (float) FrequencyAxis::fromX(plot.toFloat(), pos.x));
    if (nd.gainParam >= 0) eq.setP(nd.gainParam, (float) yToGain(pos.y));
    valuesChanged();
}

void BuiltInEQEditor::valuesChanged()
{
    clearPreset();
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
        repaint(plot);
    }
}

// ノード上でホイール → そのバンドの Q を調整 (ピークのみ。乗算で対数的な操作感)
void BuiltInEQEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const int h = hitTestNode(e.position);
    if (h < 0) return;
    const auto& nd = nodes[(size_t) h];
    if (nd.qParam < 0) return;   // HPF / シェルフは Q なし

    selectBand(h);
    eq.setP(nd.qParam, eq.getP(nd.qParam) * std::exp(wheel.deltaY * 1.6f));
    hoverNode = h;   // 数字を出す
    valuesChanged();
}

// 内蔵 EQ の専用エディタを返す (UI 依存をこの TU に閉じ込める)
juce::AudioProcessorEditor* BuiltInEQ::createEditor()
{
    return new BuiltInEQEditor(*this);
}
