// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Localisation.h"

namespace
{
    constexpr int kTopH     = 32;
    constexpr int kKnobW    = 84;
    constexpr int kKnobRowH = 80;
    constexpr int kMargin   = 12;

    double intervalFor(const juce::String& unit)
    {
        if (unit == "Hz" || unit == "%")                  return 1.0;
        if (unit == "dB" || unit == "ms" || unit == ":1") return 0.1;
        return 0.01;
    }
}

EffectEditor::EffectEditor(BuiltInEffect& f, std::vector<int> knobParams, int graphHeight, int minWidth)
    : juce::AudioProcessorEditor(f), fx(f), graphH(graphHeight)
{
    setLookAndFeel(&laf);

    // プリセットが無いエフェクトには、上の段ごと出さない
    const bool hasPresets = ! fx.getPresets().empty();
    if (hasPresets)
    {
        presetLabel.setText(tr(u8"プリセット"), juce::dontSendNotification);
        presetLabel.setColour(juce::Label::textColourId, AppColours::textDim);
        presetLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(presetLabel);

        fillPresetBox(presetBox, fx, tr(u8"選択..."));
        presetBox.onChange = [this]
        {
            const int idx = presetBox.getSelectedId() - kFirstPresetId;
            if (idx < 0) return;
            fx.applyPreset(idx);
            for (auto& k : knobs) k->slider.setValue((double) fx.getP(k->param), juce::dontSendNotification);
            refreshControls();
            repaint();
        };
        addAndMakeVisible(presetBox);
    }

    for (int param : knobParams) addKnob(param);

    setSize(juce::jmax(minWidth, kMargin * 2 + (int) knobs.size() * kKnobW),
            (hasPresets ? kTopH : 0) + graphH + kKnobRowH + kMargin * 2);
    startTimerHz(30);
}

EffectEditor::~EffectEditor()
{
    stopTimer();   // 片付けの途中で onTick などが呼ばれないよう、先に止める
    setLookAndFeel(nullptr);
}

void EffectEditor::addKnob(int param)
{
    const auto& pi = fx.getParamInfo(param);
    knobs.push_back(std::make_unique<Knob>());
    auto& k = *knobs.back();
    k.param = param;

    auto& s = k.slider;
    s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    s.setRange((double) pi.minV, (double) pi.maxV, intervalFor(pi.unit));
    s.setSkewFactor((double) pi.skew);
    s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 16);
    s.setTextValueSuffix(pi.unit[0] != '\0' ? juce::String(" ") + pi.unit : juce::String());
    s.setColour(juce::Slider::rotarySliderFillColourId,    AppColours::accent);
    s.setColour(juce::Slider::rotarySliderOutlineColourId, AppColours::separatorLight);
    s.setColour(juce::Slider::textBoxTextColourId,         AppColours::text);
    s.setColour(juce::Slider::textBoxOutlineColourId,      juce::Colours::transparentBlack);
    s.setValue((double) fx.getP(param), juce::dontSendNotification);
    s.onValueChange = [this, param, &s] { setValue(param, (float) s.getValue()); };
    addAndMakeVisible(s);

    k.label.setText(tr(pi.label), juce::dontSendNotification);
    k.label.setJustificationType(juce::Justification::centred);
    k.label.setColour(juce::Label::textColourId, AppColours::text);
    k.label.setFont(juce::FontOptions(11.5f));
    addAndMakeVisible(k.label);
}

juce::Slider* EffectEditor::knobForParam(int param) const
{
    for (auto& k : knobs) if (k->param == param) return &k->slider;
    return nullptr;
}

void EffectEditor::fillPresetBox(juce::ComboBox& box, const BuiltInEffect& fx, const juce::String& placeholder)
{
    int id = kFirstPresetId;
    for (const auto& p : fx.getPresets()) box.addItem(tr(p.name), id++);
    box.setTextWhenNothingSelected(placeholder);
}

void EffectEditor::styleToggle(juce::TextButton& b, const juce::String& text, juce::Colour on, juce::Colour offText, juce::Colour onText)
{
    b.setButtonText(text);
    b.setColour(juce::TextButton::buttonColourId,   AppColours::buttonBg);
    b.setColour(juce::TextButton::buttonOnColourId, on);
    b.setColour(juce::TextButton::textColourOffId,  offText);
    b.setColour(juce::TextButton::textColourOnId,   onText);
}

void EffectEditor::addToggle(juce::TextButton& b, const juce::String& text, int param)
{
    styleToggle(b, text);
    b.setClickingTogglesState(true);
    b.setToggleState(fx.getP(param) > 0.5f, juce::dontSendNotification);
    b.onClick = [this, param, &b]
    {
        setValue(param, b.getToggleState() ? 1.0f : 0.0f);
        refreshControls();
        repaint();
    };
    addAndMakeVisible(b);
}

void EffectEditor::setValue(int param, float value)
{
    fx.setP(param, value);
    presetBox.setSelectedId(0, juce::dontSendNotification);
    repaint(graph);
}

void EffectEditor::resized()
{
    auto area = getLocalBounds().reduced(kMargin, kMargin);
    if (presetBox.isVisible())
    {
        auto top = area.removeFromTop(kTopH);
        presetBox.setBounds(top.removeFromRight(170).reduced(0, 4));
        presetLabel.setBounds(top.removeFromRight(76).reduced(0, 4));
    }

    auto knobRow = area.removeFromBottom(kKnobRowH);
    const int cw = knobRow.getWidth() / juce::jmax(1, (int) knobs.size());
    for (auto& k : knobs)
    {
        auto cell = knobRow.removeFromLeft(cw);
        k->label.setBounds(cell.removeFromBottom(15));
        k->slider.setBounds(cell.reduced(6, 2));
    }

    graph = area.withTrimmedBottom(6);
    layoutOverlay(graph);
}

void EffectEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff141414));
    if (graph.isEmpty()) return;
    g.setColour(juce::Colour(0xff1c1c1c));
    g.fillRoundedRectangle(graphArea(), 4.0f);

    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(graph);
    paintGraph(g, graphArea());
}

void EffectEditor::mouseDown(const juce::MouseEvent& e)
{
    dragMoved = false;
    held = -1;
    if (! graph.contains(e.getPosition())) return;

    if (dragArea().contains(e.position))
    {
        held = 0;
        grabOffset = {};
        moveHandle(0, e.position);
        return;
    }
    const auto points = handles();
    held = EffectGraph::nearestHandle(e.position, points, 22.0f);
    if (held < 0) return;
    grabOffset = points[(size_t) held] - e.position;
    handleGrabbed(held);
}

void EffectEditor::mouseDrag(const juce::MouseEvent& e)
{
    dragMoved = dragMoved || e.getDistanceFromDragStart() >= 3;
    if (dragMoved && held >= 0) moveHandle(held, e.position + grabOffset);
}

void EffectEditor::mouseUp(const juce::MouseEvent&) { held = -1; }

void EffectEditor::timerCallback()
{
    for (auto& k : knobs)
    {
        auto& s = k->slider;
        if (s.isMouseButtonDown() || s.hasKeyboardFocus(true)) continue;
        const double v = (double) fx.getP(k->param);
        if (std::abs(s.getValue() - v) > 1.0e-4) s.setValue(v, juce::dontSendNotification);
    }

    if (fx.hasReductionMeter()) reduction.follow(fx.getReductionDb(), 0.2f);
    refreshControls();
    onTick();
    repaint(graph);
}
