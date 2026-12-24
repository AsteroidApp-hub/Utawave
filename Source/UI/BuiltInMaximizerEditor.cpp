// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Localisation.h"
#include "../Audio/builtin/BuiltInMaximizer.h"

using namespace EffectGraph;

// マキシマイザーの画面: 左に IN / GR / OUT のメーター、右に入力と出力の音量が流れるグラフ。
// 出力 (水色) が、上限のオレンジの線を越えない様子が見える。線は上下に動かせる。
class BuiltInMaximizerEditor : public EffectEditor
{
public:
    explicit BuiltInMaximizerEditor(BuiltInMaximizer& m)
        : EffectEditor(m, { BuiltInMaximizer::DriveDb, BuiltInMaximizer::CeilingDb }, 224, 600), maxr(m)
    {
        inHist.fill(kLevels.min);
        outHist.fill(kLevels.min);
    }

private:
    static constexpr int   kHistN   = 200;      // グラフの点の数 (30Hz で約 6.6 秒分)
    static constexpr float kMetersW = 132.0f;
    static constexpr Axis  kLevels { -48.0f, 6.0f };   // メーターとグラフで共通
    using History = std::array<float, (size_t) kHistN>;

    BuiltInMaximizer& maxr;
    History inHist, outHist;
    int    histPos { 0 };        // 次に書く所 = いちばん古い点
    Needle in, out;
    float  loudGlow { 0.0f };    // 押さえた量に合わせて光る

    Area scopeArea() const { return graphArea().withTrimmedLeft(kMetersW).reduced(8.0f); }

    void onTick() override
    {
        in.follow(maxr.getInputDb());
        out.follow(maxr.getOutputDb());
        inHist [(size_t) histPos] = maxr.getInputDb();
        outHist[(size_t) histPos] = maxr.getOutputDb();
        histPos = (histPos + 1) % kHistN;
        loudGlow += (juce::jlimit(0.0f, 1.0f, reductionDb() / 6.0f) - loudGlow) * 0.25f;
    }

    void drawHistory(juce::Graphics& g, Area c, const History& hist, juce::Colour col, float fillAlpha, bool glow) const
    {
        FilledLine line(c);
        for (int i = 0; i < kHistN; ++i)
            line.add(c.getX() + (float) i / (float) (kHistN - 1) * c.getWidth(),
                     kLevels.toY(c, hist[(size_t) ((histPos + i) % kHistN)]));
        line.fill(g, col, fillAlpha, fillAlpha * 0.12f);
        if (glow)   // 重ねて描いて、光って見せる
        {
            line.stroke(g, col.withAlpha(0.25f), 5.0f);
            line.stroke(g, col.withAlpha(0.5f), 2.6f);
        }
        line.stroke(g, col, glow ? 1.6f : 1.1f);
    }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const MeterColumn meters(area, kMetersW, 24.0f, 22.0f, 3);
        meters.drawScale(g, kLevels, 6, 0.22f);
        drawLevelBar(g, meters.bar(0), in.value, kLevels, AppColours::fxBlue, "IN");
        drawReductionBar(g, meters.bar(1), reductionDb(), BuiltInMaximizer::kFullScaleGrDb);
        drawBarLabel(g, meters.bar(1), "GR");
        drawLevelBar(g, meters.bar(2), out.value, kLevels, AppColours::fxCyan, "OUT");

        const auto c = scopeArea();
        g.setColour(AppColours::rulerLine.withAlpha(0.20f));
        for (int db = -42; db <= 6; db += 12)
            g.drawHorizontalLine((int) kLevels.toY(c, (float) db), c.getX(), c.getRight());
        drawHistory(g, c, inHist,  AppColours::fxBlue, 0.20f, false);
        drawHistory(g, c, outHist, AppColours::fxCyan, 0.45f, true);

        drawCeiling(g, c);
        drawReductionText(g, c);
    }

    // 上限の線。これより上 (音が届かない所) を薄く塗る
    void drawCeiling(juce::Graphics& g, Area c) const
    {
        const float ceiling = maxr.getP(BuiltInMaximizer::CeilingDb);
        const float y = kLevels.toY(c, ceiling);
        g.setColour(AppColours::accent.withAlpha(0.10f));
        g.fillRect(c.withBottom(y));
        g.setColour(AppColours::accent);
        g.drawLine(c.getX(), y, c.getRight(), y, isDragging() ? 2.4f : 1.6f);
        g.fillRoundedRectangle(c.getRight() - 30.0f, y - 7.0f, 28.0f, 14.0f, 3.0f);
        g.setColour(juce::Colours::black);
        g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        g.drawText(juce::String(ceiling, 1), (int) (c.getRight() - 30.0f), (int) (y - 7.0f), 28, 14, juce::Justification::centred);
    }

    void drawReductionText(juce::Graphics& g, Area c) const
    {
        if (loudGlow > 0.02f)
        {
            const Area badge(c.getX() + 8.0f, c.getBottom() - 26.0f, 58.0f, 18.0f);
            g.setColour(AppColours::accent.withAlpha(0.25f + 0.55f * loudGlow));
            g.fillRoundedRectangle(badge.expanded(2.0f * loudGlow), 4.0f);
            g.setColour(juce::Colours::white.withAlpha(0.6f + 0.4f * loudGlow));
            g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            g.drawText("LOUD", badge, juce::Justification::centred);
        }
        g.setColour(AppColours::textDim);
        g.setFont(10.0f);
        g.drawText(tr(u8"押さえ込み") + " " + juce::String(reductionDb(), 1) + " dB",
                   (int) (c.getX() + 8), (int) (c.getY() + 4), 180, 14, juce::Justification::left);
    }

    Area dragArea() const override { return scopeArea().expanded(0.0f, 6.0f); }
    void moveHandle(int, juce::Point<float> p) override { setValue(BuiltInMaximizer::CeilingDb, kLevels.fromY(scopeArea(), p.y)); }
};

juce::AudioProcessorEditor* BuiltInMaximizer::createEditor() { return new BuiltInMaximizerEditor(*this); }
