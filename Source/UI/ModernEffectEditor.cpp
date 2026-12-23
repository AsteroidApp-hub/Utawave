// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ModernEffectEditor.h"
#include "../Localisation.h"
#include "../AppColours.h"

namespace
{
    constexpr int kTopH    = 32;
    constexpr int kKnobW   = 84;
    constexpr int kKnobRowH = 80;
    constexpr int kMargin  = 12;

    double intervalForUnit(const char* unit)
    {
        const juce::String u (unit);
        if (u == "Hz") return 1.0;
        if (u == "dB") return 0.1;
        if (u == "ms") return 0.1;
        if (u == ":1") return 0.1;
        if (u == "%")  return 1.0;
        return 0.01;
    }
}

ModernEffectEditor::ModernEffectEditor(BuiltInEffect& f, std::vector<int> knobParams, int graphHeight)
    : juce::AudioProcessorEditor(f), fx(f), knobParamIdx(std::move(knobParams)), graphH(graphHeight)
{
    setLookAndFeel(&laf);

    const auto& presets = fx.getPresets();
    showPresets = ! presets.empty();
    if (showPresets)
    {
        presetLabel.setText(tr(u8"プリセット"), juce::dontSendNotification);
        presetLabel.setColour(juce::Label::textColourId, AppColours::textDim);
        presetLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(presetLabel);

        for (int i = 0; i < (int) presets.size(); ++i)
            presetBox.addItem(tr(presets[(size_t) i].name), 100 + i);
        presetBox.setTextWhenNothingSelected(tr(u8"選択..."));
        presetBox.onChange = [this]
        {
            const int idx = presetBox.getSelectedId() - 100;
            if (idx < 0) return;
            fx.applyPreset(idx);
            for (int i = 0; i < knobs.size(); ++i)
                knobs[i]->setValue((double) fx.getP(knobParamIdx[(size_t) i]), juce::dontSendNotification);
            repaint();
        };
        addAndMakeVisible(presetBox);
    }

    for (int i = 0; i < (int) knobParamIdx.size(); ++i)
    {
        const auto& pi = fx.getParamInfo(knobParamIdx[(size_t) i]);
        auto* s = new juce::Slider();
        s->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        s->setRange((double) pi.minV, (double) pi.maxV, intervalForUnit(pi.unit));
        if (pi.skew > 0.0f && pi.skew != 1.0f) s->setSkewFactor((double) pi.skew);
        s->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 16);
        const bool hasUnit = pi.unit != nullptr && pi.unit[0] != '\0';
        s->setTextValueSuffix(hasUnit ? (juce::String(" ") + pi.unit) : juce::String());
        s->setColour(juce::Slider::rotarySliderFillColourId,    AppColours::accent);
        s->setColour(juce::Slider::rotarySliderOutlineColourId, AppColours::separatorLight);
        s->setColour(juce::Slider::textBoxTextColourId,         AppColours::text);
        s->setColour(juce::Slider::textBoxOutlineColourId,      juce::Colours::transparentBlack);
        s->setValue((double) fx.getP(knobParamIdx[(size_t) i]), juce::dontSendNotification);
        const int param = knobParamIdx[(size_t) i];
        s->onValueChange = [this, param, s] { fx.setP(param, (float) s->getValue()); clearPresetSelection(); };
        addAndMakeVisible(s);
        knobs.add(s);

        auto* lbl = new juce::Label();
        lbl->setText(tr(pi.label), juce::dontSendNotification);
        lbl->setJustificationType(juce::Justification::centred);
        lbl->setColour(juce::Label::textColourId, AppColours::text);
        lbl->setFont(juce::FontOptions(11.5f));
        addAndMakeVisible(lbl);
        knobLabels.add(lbl);
    }

    const int cols = juce::jmax(1, (int) knobParamIdx.size());
    const int w = juce::jmax(440, kMargin * 2 + cols * kKnobW);
    setSize(w, (showPresets ? kTopH : 0) + graphH + kKnobRowH + kMargin * 2);
    startTimerHz(30);
}

ModernEffectEditor::~ModernEffectEditor()
{
    stopTimer();   // 破棄中に timerCallback が onTick 等の仮想を呼ばないよう先に止める
    setLookAndFeel(nullptr);
}

void ModernEffectEditor::drawReductionMeter(juce::Graphics& g, juce::Rectangle<float> area, float fullScaleDb)
{
    constexpr float kMeterW = 26.0f;
    auto m = juce::Rectangle<float>(area.getRight() - kMeterW + 4, area.getY() + 6,
                                    kMeterW - 8, juce::jmax(1.0f, area.getHeight() - 24));
    g.setColour(AppColours::meterBg);
    g.fillRoundedRectangle(m, 2.0f);
    const float frac = juce::jlimit(0.0f, 1.0f, smReductionDb / juce::jmax(1.0f, fullScaleDb));
    if (frac > 0.001f)
    {
        auto fill = m.removeFromTop(m.getHeight() * frac);
        g.setColour(frac > 0.8f ? AppColours::meterRed : frac > 0.4f ? AppColours::meterYellow : AppColours::accent);
        g.fillRoundedRectangle(fill, 2.0f);
    }
    g.setColour(AppColours::textDim);
    g.setFont(10.0f);
    g.drawText("GR", (int) (area.getRight() - kMeterW + 2), (int) (area.getBottom() - 16),
               (int) kMeterW, 14, juce::Justification::centred);
}

void ModernEffectEditor::drawLevelBar(juce::Graphics& g, juce::Rectangle<float> r, float db,
                                      float minDb, float maxDb, juce::Colour col, const juce::String& label)
{
    g.setColour(AppColours::meterBg);
    g.fillRoundedRectangle(r, 2.0f);
    const float frac = juce::jlimit(0.0f, 1.0f, (db - minDb) / juce::jmax(1.0f, maxDb - minDb));
    if (frac > 0.001f)
    {
        auto fillR = r.withTop(r.getBottom() - r.getHeight() * frac);
        juce::ColourGradient grad(col, r.getX(), r.getBottom(), col.brighter(0.4f), r.getX(), r.getY(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(fillR, 2.0f);
    }
    if (label.isNotEmpty())
    {
        g.setColour(AppColours::textDim);
        g.setFont(10.0f);
        g.drawText(label, r.getX() - 6, r.getBottom() + 2, r.getWidth() + 12, 12, juce::Justification::centred);
    }
}

void ModernEffectEditor::resized()
{
    auto area = getLocalBounds().reduced(kMargin, kMargin);
    if (showPresets)
    {
        auto top = area.removeFromTop(kTopH);
        presetBox.setBounds(top.removeFromRight(170).reduced(0, 4));
        presetLabel.setBounds(top.removeFromRight(76).reduced(0, 4));
    }

    auto knobRow = area.removeFromBottom(kKnobRowH);
    const int cols = juce::jmax(1, knobs.size());
    const int cw = knobRow.getWidth() / cols;
    for (int i = 0; i < knobs.size(); ++i)
    {
        juce::Rectangle<int> cell(knobRow.getX() + i * cw, knobRow.getY(), cw, knobRow.getHeight());
        knobLabels[i]->setBounds(cell.removeFromBottom(15));
        knobs[i]->setBounds(cell.reduced(6, 2));
    }

    graph = area.withTrimmedBottom(6);
    layoutOverlay(graph);
}

juce::Slider* ModernEffectEditor::knobForParam(int param) const
{
    for (int i = 0; i < (int) knobParamIdx.size(); ++i)
        if (knobParamIdx[(size_t) i] == param) return knobs[i];
    return nullptr;
}

void ModernEffectEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff141414));
    if (graph.isEmpty()) return;
    const auto gf = graph.toFloat();
    g.setColour(juce::Colour(0xff1c1c1c));
    g.fillRoundedRectangle(gf, 4.0f);

    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(graph);
    paintGraph(g, gf);
}

void ModernEffectEditor::mouseDown(const juce::MouseEvent& e)
{
    graphDragMoved = false;
    if (graph.contains(e.getPosition())) onGraphMouseDown(e);
}
void ModernEffectEditor::mouseDrag(const juce::MouseEvent& e)
{
    graphDragMoved = graphDragMoved || e.getDistanceFromDragStart() >= 3;
    if (graphDragMoved) onGraphMouseDrag(e);
}
void ModernEffectEditor::mouseUp(const juce::MouseEvent& e)   { onGraphMouseUp(e); }

void ModernEffectEditor::timerCallback()
{
    // ノブを fx の値へ追従 (ドラッグ/テキスト入力中は触らない)
    for (int i = 0; i < knobs.size(); ++i)
    {
        auto* s = knobs[i];
        if (s->isMouseButtonDown() || s->hasKeyboardFocus(true)) continue;
        const double v = (double) fx.getP(knobParamIdx[(size_t) i]);
        if (std::abs(s->getValue() - v) > 1.0e-4) s->setValue(v, juce::dontSendNotification);
    }

    if (fx.hasReductionMeter())
    {
        const float t = fx.getReductionDb();
        smReductionDb = t > smReductionDb ? t : smReductionDb * 0.8f + t * 0.2f;
    }
    onTick();
    repaint(graph);
}
