// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "UtawaveLookAndFeel.h"

class SettingsLookAndFeel final : public UtawaveLookAndFeel
{
public:
    inline static const juce::Colour orange { 0xffff994e }, mint { 0xff70ddc9 }, field { 0xff17191e },
                                     border { 0xff44474f }, text { 0xffe1e3ea };
    static constexpr int header = 62, footer = 62;

    SettingsLookAndFeel()
    {
        setColour(juce::ComboBox::backgroundColourId, field);
        setColour(juce::ComboBox::outlineColourId, border);
        setColour(juce::ComboBox::focusedOutlineColourId, orange);
        setColour(juce::ComboBox::textColourId, juce::Colours::white);
        setColour(juce::Label::textColourId, text);
        setColour(juce::ListBox::backgroundColourId, field);
        setColour(juce::ListBox::outlineColourId, border);
        setColour(juce::Slider::trackColourId, orange);
        setColour(juce::Slider::thumbColourId, orange);
        setColour(juce::Slider::backgroundColourId, field);
        setColour(juce::Slider::textBoxTextColourId, mint);
        setColour(juce::Slider::textBoxOutlineColourId, border);
        setColour(juce::Slider::textBoxBackgroundColourId, field);
    }

    static bool isPrimary(const juce::Button& b)
    {
        return b.getComponentID() == "close" || b.getComponentID() == "create";
    }

    static void sizePage(juce::Component& page, int width, int height)
    {
        if (auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForPoint(juce::Desktop::getMousePosition().toFloat()))
        {
            const auto area = display->userBounds.toNearestInt().reduced(16, 32);
            width = juce::jlimit(500, width, area.getWidth());
            height = juce::jlimit(320, height, area.getHeight());
        }
        page.setSize(width, height);
    }

    static void frame(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title, bool showFooter = true)
    {
        const int w = bounds.getWidth(), h = bounds.getHeight();
        g.setGradientFill({ juce::Colour(0xff33353c), 0, 0, juce::Colour(0xff222429), 0, (float) h, false });
        g.fillAll();
        if (showFooter)
        {
            g.setColour(juce::Colour(0xff181a1f));
            g.fillRect(0, h - footer, w, footer);
            g.setColour(border);
            g.fillRect(0, h - footer, w, 1);
        }
        g.setColour(border);
        g.fillRect(0, header, w, 1);
        g.fillRect(103, 20, 1, 22);
        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(17.0f, juce::Font::bold));
        g.drawText("Utawave", 24, 0, 76, header, juce::Justification::centredLeft);
        g.drawFittedText(title, 122, 0, w - 142, header, juce::Justification::centredLeft, 1);
    }

    juce::Font getComboBoxFont(juce::ComboBox&) override { return juce::Font(juce::FontOptions(14.0f)); }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        const bool nav = b.getComponentID() == "category";
        const auto box = b.getLocalBounds().toFloat().reduced(1);
        auto fill = isPrimary(b) ? orange : b.getToggleState() ? juce::Colour(0xff47342a)
                  : nav ? juce::Colour(0xff202228) : juce::Colour(0xff303239);
        g.setColour(down ? fill.darker() : over ? fill.brighter(0.1f) : fill);
        g.fillRoundedRectangle(box, 6);
        if (! nav || b.hasKeyboardFocus(false) || b.getToggleState())
        {
            g.setColour(b.hasKeyboardFocus(false) ? juce::Colours::white : b.getToggleState() ? orange : border);
            g.drawRoundedRectangle(box, 6, 1);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const bool nav = b.getComponentID() == "category";
        g.setColour(! b.isEnabled() ? text.withAlpha(0.45f) : isPrimary(b) ? field
                    : b.getToggleState() ? orange : text);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(nav ? 13 : 4, 1),
                         nav ? juce::Justification::centredLeft : juce::Justification::centred, 1);
    }

    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        const bool compact = b.getHeight() < 32;
        const float size = compact ? 16.0f : 20.0f;
        const auto box = juce::Rectangle<float>(size + 16, size).withCentre({ (float) b.getWidth() - (compact ? 24 : 20), b.getHeight() * 0.5f });
        const bool on = b.getToggleState();
        g.setColour(on ? orange : field);
        g.fillRoundedRectangle(box, 10);
        g.setColour(over || b.hasKeyboardFocus(false) ? juce::Colours::white : on ? orange : border);
        g.drawRoundedRectangle(box, 10, 1);
        g.setColour(on ? field : juce::Colour(0xffadb2bd));
        g.fillEllipse(box.getX() + (on ? 19 : 3), box.getY() + 3, size - 6, size - 6);
        g.setColour(text.withAlpha(b.isEnabled() ? 1.0f : 0.5f));
        g.setFont(juce::FontOptions(14.0f));
        g.drawFittedText(b.getButtonText(), b.getLocalBounds().withTrimmedRight(50).withTrimmedLeft(compact ? 8 : 0),
                         juce::Justification::centredLeft, compact ? 1 : 2);
    }
};
