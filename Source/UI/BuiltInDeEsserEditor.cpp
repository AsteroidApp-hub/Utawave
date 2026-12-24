// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "SpectrumScope.h"
#include "../Localisation.h"
#include "../Audio/builtin/BuiltInDeEsser.h"

using namespace EffectGraph;
static_assert(SpectrumScope::N == BuiltInDeEsser::kAnalyzerSize, "SpectrumScope/analyzer size mismatch");

// ディエッサーの画面: 音の成分のグラフに、押さえる高さの範囲を重ねる。範囲の左端を横に動かせる。右に GR のメーター。
class BuiltInDeEsserEditor : public EffectEditor
{
public:
    explicit BuiltInDeEsserEditor(BuiltInDeEsser& d)
        : EffectEditor(d, { BuiltInDeEsser::FreqHz, BuiltInDeEsser::ThresholdDb, BuiltInDeEsser::Ratio }, "De-Esser"), de(d)
    {
        de.setAnalyzerActive(true);
    }
    ~BuiltInDeEsserEditor() override { de.setAnalyzerActive(false); }

private:
    static constexpr Axis kLevels { -72.0f, 0.0f };

    BuiltInDeEsser& de;
    SpectrumScope scope;

    void onTick() override { scope.update([this](float* dst, int n) { return de.readAnalyzerSamples(dst, n); }); }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const auto p = plotArea(area);
        drawLevelScale(g, kLevels, p, area.getX() + 2.0f, 24.0f, -72, 0, 12, 0.20f);
        for (double f : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
            drawVerticalMark(g, FrequencyAxis::toX(p, f), p, (int) p.getBottom() + 1, FrequencyAxis::label(f), 0.20f);

        scope.draw(g, p, de.getSampleRateForUi(), kLevels, mint, mint.withAlpha(0.8f));

        // 押さえる範囲
        const float x = FrequencyAxis::toX(p, de.getP(BuiltInDeEsser::FreqHz));
        g.setColour(ember.withAlpha(0.14f));
        g.fillRect(p.withLeft(x));
        g.setColour(ember);
        g.drawLine(x, p.getY(), x, p.getBottom(), 2.0f);
        const float y = kLevels.toY(p, de.getP(BuiltInDeEsser::ThresholdDb));
        const float dash[] { 4.0f, 4.0f };
        g.drawDashedLine({ p.getX(), y, p.getRight(), y }, dash, 2);
        drawHandle(g, { x, y }, ember, juce::Colours::white.withAlpha(0.9f), 1.5f);
        g.setColour(muted);
        g.setFont(11.0f);
        g.drawText(tr(u8"サ行"), (int) x - 82, (int) p.getY() + 4, 74, 16, juce::Justification::right);

        drawReductionBar(g, sideBar(area, 18.0f), reductionDb(), 18.0f);
    }

    Area dragArea() const override { return plotArea(graphArea()); }
    void moveHandle(int, juce::Point<float> p) override
    {
        setValue(BuiltInDeEsser::FreqHz, (float) FrequencyAxis::fromX(plotArea(graphArea()), p.x));
    }
};

juce::AudioProcessorEditor* BuiltInDeEsser::createEditor() { return new BuiltInDeEsserEditor(*this); }
