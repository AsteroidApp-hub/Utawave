// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Localisation.h"

namespace
{
    double intervalFor(const juce::String& unit)
    {
        if (unit == "Hz" || unit == "%")                  return 1.0;
        if (unit == "dB" || unit == "ms" || unit == ":1") return 0.1;
        return 0.01;
    }
}

using namespace EffectGraph;

EmberLookAndFeel::EmberLookAndFeel()
{
    setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff22242a));
    setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff474a52));
    setColour(juce::ComboBox::textColourId, juce::Colours::white);
    setColour(juce::ComboBox::arrowColourId, muted);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, ember);
    setColour(juce::PopupMenu::highlightedTextColourId, screen);
}

void EmberLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h,
                                        float position, float start, float end, juce::Slider& slider)
{
    const auto centre = juce::Rectangle<int>(x, y, w, h).toFloat().getCentre();
    const float angle = start + position * (end - start);
    const float radius = juce::jmin(39.0f, (float) juce::jmin(w, h) * 0.5f);
    if (radius < 16.0f) return;
    const auto colour = slider.isEnabled() ? ember : muted.darker();
    for (int i = 0; i <= 30; ++i)
    {
        const float a = start + (end - start) * (float) i / 30.0f;
        g.setColour(muted.withAlpha(i % 5 == 0 ? 0.8f : 0.4f));
        g.drawLine({ centre.getPointOnCircumference(radius - 1, a),
                     centre.getPointOnCircumference(radius - (i % 5 == 0 ? 5 : 3), a) });
    }

    const auto arc = [&](float to, juce::Colour c)
    {
        juce::Path p;
        p.addCentredArc(centre.x, centre.y, radius - 8, radius - 8, 0, start, to, true);
        g.setColour(c);
        g.strokePath(p, juce::PathStrokeType(3, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    arc(end, juce::Colour(0xff42444b));
    if (position > 0) arc(angle, colour);

    const float r = radius - 12;
    const auto cap = Area(2*r, 2*r).withCentre(centre);
    g.setColour(juce::Colours::black.withAlpha(0.5f));
    g.fillEllipse(cap.expanded(1).translated(0, 2));
    const auto top = slider.isMouseOverOrDragging() ? 0xff747982 : 0xff5c606a;
    g.setGradientFill({ juce::Colour(top), centre.x, cap.getY(), juce::Colour(0xff22252a), centre.x, cap.getBottom(), false });
    g.fillEllipse(cap);
    g.setGradientFill({ juce::Colours::white.withAlpha(0.45f), centre.x, cap.getY(),
                        juce::Colours::transparentWhite, centre.x, centre.y, false });
    g.drawEllipse(cap.reduced(0.5f), 1.0f);
    g.setColour(slider.isEnabled() ? juce::Colours::white : muted);
    g.drawLine({ centre.getPointOnCircumference(r - 3, angle), centre.getPointOnCircumference(r - 15, angle) }, 2.5f);
}

void EmberLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    const bool active = b.getToggleState();
    auto r = b.getLocalBounds().toFloat().reduced(0.5f);
    if (b.getClickingTogglesState())
    {
        r = Area(28, 16).withCentre({ 15, r.getCentreY() });
        g.setColour(screen);
        g.fillRoundedRectangle(r, 8);
        g.setColour(active ? ember : muted);
        g.fillEllipse(active ? 15.0f : 5.0f, r.getY() + 3, 10, 10);
    }
    else
    {
        g.setColour(active ? ember.withAlpha(0.12f) : screen.withAlpha(down ? 1.0f : 0.6f));
        g.fillRoundedRectangle(r, 5);
    }
    g.setColour(active || over || b.hasKeyboardFocus(true) ? ember : juce::Colour(0xff45474d));
    g.drawRoundedRectangle(r, b.getClickingTogglesState() ? 8.0f : 5.0f, 1);
}

void EmberLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    const bool toggle = b.getClickingTogglesState();
    g.setColour(b.getToggleState() && !toggle ? ember : juce::Colours::white);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.drawFittedText(b.getButtonText(), b.getLocalBounds().withTrimmedLeft(toggle ? 32 : 0).reduced(3, 0),
                     juce::Justification::centred, 1);
}

EffectEditor::EffectEditor(BuiltInEffect& f, std::vector<int> knobParams, const juce::String& name, int extraWidth)
    : juce::AudioProcessorEditor(f), fx(f), title(name), extraControlsWidth(extraWidth)
{
    setLookAndFeel(&laf);
    if (! fx.getPresets().empty())
    {
        fillPresetBox(presetBox, fx, tr(u8"プリセット"));
        presetBox.onChange = [this]
        {
            const int idx = presetBox.getSelectedId() - kFirstPresetId;
            if (idx >= 0) applyPreset(idx);
        };
        addAndMakeVisible(presetBox);
    }
    setSize(660, 400);
    setKnobs(knobParams);
    startTimerHz(30);
}

void EffectEditor::applyPreset(int index)
{
    fx.applyPreset(index);
    presetBox.setSelectedId(kFirstPresetId + index, juce::dontSendNotification);
    for (auto& k : knobs) k->slider.setValue(fx.getP(k->param), juce::dontSendNotification);
    refreshControls();
    repaint();
}

void EffectEditor::setKnobs(const std::vector<int>& params)
{
    knobs.clear();
    for (int param : params) addKnob(param);
    resized();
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
    s.setComponentID(pi.id);
    s.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    s.setRange((double) pi.minV, (double) pi.maxV, intervalFor(pi.unit));
    s.setSkewFactor((double) pi.skew);
    s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 104, 21);
    s.setTextValueSuffix(pi.unit[0] != '\0' ? juce::String(" ") + pi.unit : juce::String());
    s.setColour(juce::Slider::textBoxTextColourId,         ember);
    s.setColour(juce::Slider::textBoxOutlineColourId,      juce::Colours::transparentBlack);
    s.setValue((double) fx.getP(param), juce::dontSendNotification);
    s.onValueChange = [this, param, &s] { setValue(param, (float) s.getValue()); };
    addAndMakeVisible(s);

    k.label.setText(tr(pi.label), juce::dontSendNotification);
    k.label.setJustificationType(juce::Justification::centred);
    k.label.setColour(juce::Label::textColourId, juce::Colours::white);
    k.label.setFont(juce::FontOptions(13.5f, juce::Font::bold));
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
    clearPreset();
    repaint(graph);
}

void EffectEditor::resized()
{
    auto area = getLocalBounds().reduced(18, 0);
    auto top = area.removeFromTop(62).reduced(0, 16);
    top.removeFromRight(extraControlsWidth);
    if (presetBox.isVisible()) presetBox.setBounds(top.removeFromRight(158));

    auto knobRow = area.removeFromBottom(136).reduced(0, 9);
    knobRow.removeFromLeft(bandSelectorWidth());
    const int cw = juce::jmin(192, knobRow.getWidth() / juce::jmax(1, (int) knobs.size()));
    knobRow = knobRow.withSizeKeepingCentre(cw * (int) knobs.size(), knobRow.getHeight());
    for (auto& k : knobs)
    {
        auto cell = knobRow.removeFromLeft(cw);
        k->label.setBounds(cell.removeFromTop(19));
        k->slider.setBounds(cell);
    }
    graph = area;
    layoutOverlay(graph);
}

void EffectEditor::paint(juce::Graphics& g)
{
    g.setGradientFill({ juce::Colour(0xff32343a), 0, 0, juce::Colour(0xff202126), 0, (float) getHeight(), false });
    g.fillAll();
    g.setColour(ember);
    const int heights[] = { 7, 16, 22, 14, 8 };
    for (int i = 0; i < 5; ++i)
        g.fillRoundedRectangle(19.0f + 5.0f * (float) i, 31.0f - (float) heights[i] / 2, 3, (float) heights[i], 1.5f);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(17.0f, juce::Font::bold));
    g.drawText("Utawave", 50, 0, 74, 62, juce::Justification::centredLeft);
    g.setColour(muted.withAlpha(0.35f));
    g.fillRect(131, 21, 1, 20);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(19.0f, juce::Font::bold));
    g.drawText(title, 146, 0, 155, 62, juce::Justification::centredLeft);

    if (graph.isEmpty()) return;
    g.setColour(juce::Colours::white.withAlpha(0.10f));
    g.fillRoundedRectangle(graphArea().translated(0, 1), 8);
    g.setColour(screen);
    g.fillRoundedRectangle(graphArea(), 8);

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
