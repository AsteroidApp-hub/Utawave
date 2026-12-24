// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Audio/builtin/BuiltInGate.h"

using namespace EffectGraph;

// ゲートの画面: 左に IN / GR のメーター、右に入力 → 出力の音量のグラフ (しきい値で段が付く)。
// 段の上の丸 (横 = しきい値) と下の丸 (縦 = レンジ) を直接動かせる。今の入力の位置と、開いているかも出す。
class BuiltInGateEditor : public EffectEditor
{
public:
    explicit BuiltInGateEditor(BuiltInGate& g)
        : EffectEditor(g, { BuiltInGate::ThresholdDb, BuiltInGate::RangeDb, BuiltInGate::AttackMs,
                            BuiltInGate::HoldMs, BuiltInGate::ReleaseMs }, 224, 580),
          gate(g) {}

private:
    static constexpr float kMetersW = 124.0f;
    static constexpr Axis  kLevels { -80.0f, 0.0f };   // メーターとグラフで共通
    enum Handle { Threshold, Range };

    BuiltInGate& gate;
    Needle in;
    float openness { 0.0f };   // 0 = 閉じている、1 = 開いている (ゆっくり動かす)

    TransferCurve curve() const { return { graphArea().withTrimmedLeft(kMetersW).reduced(8.0f), kLevels }; }

    float outputOf(float inDb) const
    {
        return inDb >= gate.getP(BuiltInGate::ThresholdDb) ? inDb
                                                            : juce::jmax(kLevels.min, inDb - gate.getP(BuiltInGate::RangeDb));
    }

    void onTick() override
    {
        in.follow(gate.getInputDb());
        openness += ((gate.isOpen() ? 1.0f : 0.0f) - openness) * 0.3f;
    }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const auto green = AppColours::playGreen;
        const float threshold = gate.getP(BuiltInGate::ThresholdDb);

        // メーター。IN は、開いている間は緑
        const MeterColumn meters(area, kMetersW, 26.0f, 24.0f, 2);
        meters.drawScale(g, kLevels, 10, 0.20f);
        const auto inBar = meters.bar(0);
        drawLevelBar(g, inBar, in.value, kLevels, AppColours::fxCyan.interpolatedWith(green, juce::jlimit(0.0f, 1.0f, openness)), "IN");
        drawReductionBar(g, meters.bar(1), reductionDb(), gate.getP(BuiltInGate::RangeDb));
        drawBarLabel(g, meters.bar(1), "GR");
        g.setColour(AppColours::accent);
        g.drawHorizontalLine((int) kLevels.toY(inBar, threshold), inBar.getX() - 3, inBar.getRight() + 3);

        // グラフ。通る範囲 (しきい値より上) を薄い緑に
        const auto c = curve();
        const auto points = handles();
        c.drawGrid(g, -80, 20);
        g.setColour(green.withAlpha(0.10f));
        g.fillRect(c.area.withLeft(points[Threshold].x));
        c.draw(g, [this](float db) { return outputOf(db); });

        // 今の入力の位置
        const auto now = c.at(in.value, outputOf(in.value));
        g.setColour(green.withAlpha(0.25f + 0.55f * openness));
        g.drawLine(now.x, c.area.getY(), now.x, c.area.getBottom(), 1.5f);
        g.setColour(green.brighter(0.2f).withAlpha(0.4f + 0.6f * openness));
        g.fillEllipse(now.x - 4, now.y - 4, 8, 8);

        // 段 (= 下げる量) と、その上下の丸
        g.setColour(AppColours::accent.withAlpha(0.6f));
        g.drawLine({ points[Threshold], points[Range] }, 2.0f);
        drawHandle(g, points[Threshold], juce::Colours::white, AppColours::accent);
        drawHandle(g, points[Range],     AppColours::accent, juce::Colours::white);

        drawStatus(g, { c.area.getRight() - 86, c.area.getY() + 6, 80, 22 });
    }

    void drawStatus(juce::Graphics& g, Area r) const
    {
        const bool open = openness > 0.5f;
        const auto colour = open ? AppColours::playGreen : AppColours::stopGrey;
        g.setColour(colour.withAlpha(0.18f + 0.5f * openness));
        g.fillRoundedRectangle(r.expanded(3.0f * openness), 11.0f);
        g.setColour(colour);
        g.drawRoundedRectangle(r, 11.0f, 1.5f);
        g.fillEllipse(r.getX() + 8, r.getCentreY() - 4, 8, 8);
        g.setColour(juce::Colours::white.withAlpha(0.92f));
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText(open ? "OPEN" : "CLOSED", r.withTrimmedLeft(20), juce::Justification::centredLeft);
    }

    std::vector<juce::Point<float>> handles() const override
    {
        const float threshold = gate.getP(BuiltInGate::ThresholdDb);
        return { curve().at(threshold, threshold), curve().at(threshold, threshold - gate.getP(BuiltInGate::RangeDb)) };
    }

    void moveHandle(int handle, juce::Point<float> p) override
    {
        const auto c = curve();
        if (handle == Threshold) setValue(BuiltInGate::ThresholdDb, c.axis.fromX(c.area, p.x));
        else                     setValue(BuiltInGate::RangeDb, gate.getP(BuiltInGate::ThresholdDb) - c.axis.fromY(c.area, p.y));
    }
};

juce::AudioProcessorEditor* BuiltInGate::createEditor() { return new BuiltInGateEditor(*this); }
