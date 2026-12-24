// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Localisation.h"
#include "../Audio/builtin/BuiltInCompressor.h"
#include "../Audio/builtin/GainDynamics.h"

using namespace EffectGraph;

// コンプの画面: 右に IN / GR / OUT のメーター、左に入力 → 出力の音量のグラフ。
// グラフの丸 (横 = しきい値) と右端の丸 (縦 = レシオ) を直接動かせる。
class BuiltInCompressorEditor : public EffectEditor
{
public:
    explicit BuiltInCompressorEditor(BuiltInCompressor& c)
        : EffectEditor(c, { BuiltInCompressor::ThresholdDb, BuiltInCompressor::Ratio,
                            BuiltInCompressor::AttackMs, BuiltInCompressor::ReleaseMs,
                            BuiltInCompressor::MakeupDb }, "Compressor", 130),
          comp(c)
    {
        knobForParam(BuiltInCompressor::MakeupDb)->textFromValueFunction = [this](double manual)
        {
            return juce::String(comp.getP(BuiltInCompressor::AutoGain) > 0.5f ? comp.currentMakeupDb() : manual, 1);
        };
        addToggle(autoBtn, tr(u8"オートゲイン"), BuiltInCompressor::AutoGain);
        refreshControls();
        resized();   // 土台を作る時の resized() では、ここの部品はまだ置かれない
    }

private:
    static constexpr float kMetersW = 156.0f;
    static constexpr Axis  kLevels { -48.0f, 6.0f };
    enum Handle { Threshold, Ratio };

    BuiltInCompressor& comp;
    juce::TextButton autoBtn;
    float grabbedMakeup { 0.0f };   // 掴んだ時の持ち上げ量 (自動の時、レシオと一緒に動いて行き過ぎないように)
    Needle in, out;

    TransferCurve curve() const { return { graphArea().withTrimmedRight(kMetersW).reduced(14.0f).withTrimmedLeft(22.0f).withTrimmedBottom(12.0f), { -60.0f, 0.0f } }; }

    float outputOf(float inDb) const
    {
        const float over  = inDb - comp.getP(BuiltInCompressor::ThresholdDb);
        const float ratio = juce::jmax(1.0f, comp.getP(BuiltInCompressor::Ratio));
        return inDb - builtin::softKneeReductionDb(over, 1.0f - 1.0f / ratio, 6.0f) + comp.currentMakeupDb();
    }

    void refreshControls() override
    {
        const bool on = comp.getP(BuiltInCompressor::AutoGain) > 0.5f;
        autoBtn.setToggleState(on, juce::dontSendNotification);
        auto* makeup = knobForParam(BuiltInCompressor::MakeupDb);
        const bool modeChanged = makeup->isEnabled() == on;
        makeup->setEnabled(! on);
        if (modeChanged || on) makeup->updateText();
    }

    void onTick() override
    {
        in.follow(comp.getInputDb());
        out.follow(comp.getOutputDb());
    }

    void layoutOverlay(juce::Rectangle<int> g) override
    {
        autoBtn.setBounds(g.getRight() - 120, 16, 120, 30);
    }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const MeterColumn meters(area, kMetersW, 20.0f, 14.0f, 3);
        meters.drawScale(g, kLevels, 6, 0.22f);
        drawLevelBar(g, meters.bar(0), in.value, kLevels, mint, "IN");
        drawReductionBar(g, meters.bar(1), reductionDb(), 24.0f);
        drawLevelBar(g, meters.bar(2), out.value, kLevels, mint, "OUT");

        const auto c = curve();
        c.drawGrid(g, -60, 12);
        c.draw(g, [this](float db) { return outputOf(db); });

        const auto points = handles();
        drawHandle(g, points[Threshold], juce::Colours::white, ember);
        drawHandle(g, points[Ratio],     juce::Colours::white, ember);
    }

    std::vector<juce::Point<float>> handles() const override
    {
        const float threshold = comp.getP(BuiltInCompressor::ThresholdDb);
        return { curve().at(threshold, outputOf(threshold)), curve().at(0.0f, outputOf(0.0f)) };
    }

    void handleGrabbed(int) override { grabbedMakeup = comp.currentMakeupDb(); }

    void moveHandle(int handle, juce::Point<float> p) override
    {
        const auto c = curve();
        if (handle == Threshold) { setValue(BuiltInCompressor::ThresholdDb, c.axis.fromX(c.area, p.x)); return; }

        // 0 dB の入力が、丸の高さで出てくるレシオ
        const float over  = juce::jmax(1.0f, -comp.getP(BuiltInCompressor::ThresholdDb));
        const float slope = juce::jlimit(0.0f, 0.95f, (grabbedMakeup - c.axis.fromY(c.area, p.y)) / over);
        setValue(BuiltInCompressor::Ratio, 1.0f / (1.0f - slope));
    }
};

juce::AudioProcessorEditor* BuiltInCompressor::createEditor() { return new BuiltInCompressorEditor(*this); }
