// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"
#include <array>

// 「無音区間をカット」の設定画面
class StripSilenceDialog : public juce::Component
{
public:
    struct Settings { double thresholdDb, minSilenceMs, padBeforeMs, padAfterMs, fadeMs; };

    static void open(std::function<void(const Settings&)> onApply)
    {
        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(new StripSilenceDialog(std::move(onApply)));
        opts.dialogTitle = tr(u8"無音区間をカット");
        opts.dialogBackgroundColour = juce::Colour(0xff2a2a2a);
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = false;
        opts.launchAsync();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14, 0).withTrimmedTop(14);
        for (auto& row : rows)
        {
            auto line = area.removeFromTop(30).withHeight(24);
            row.label.setBounds(line.removeFromLeft(110));
            row.slider.setBounds(line);
        }
        cancelBtn.setBounds(getWidth() - 220, getHeight() - 40, 100, 28);
        applyBtn .setBounds(getWidth() - 114, getHeight() - 40, 100, 28);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2a2a)); }

private:
    struct Row { juce::Label label; juce::Slider slider; };
    std::array<Row, 5> rows;   // Settings の順
    juce::TextButton   applyBtn, cancelBtn;

    explicit StripSilenceDialog(std::function<void(const Settings&)> onApply)
    {
        setup(0, tr(u8"閾値 (dB)"),     { -60.0, -20.0 },  1.0, -40.0, " dB");
        setup(1, tr(u8"最短無音時間"),  { 100.0, 2000.0 }, 50.0, 300.0, " ms");
        setup(2, tr(u8"前パディング"),  { 0.0, 500.0 },    10.0,  50.0, " ms");
        setup(3, tr(u8"後パディング"),  { 0.0, 500.0 },    10.0,  50.0, " ms");
        setup(4, tr(u8"境界フェード"),  { 0.0, 50.0 },      1.0,   5.0, " ms");

        applyBtn.setButtonText(tr(u8"適用"));
        applyBtn.onClick = [this, onApply]
        {
            const auto value = [this](size_t i) { return rows[i].slider.getValue(); };
            onApply({ value(0), value(1), value(2), value(3), value(4) });
            close(1);
        };
        cancelBtn.setButtonText(tr(u8"キャンセル"));
        cancelBtn.onClick = [this] { close(0); };
        addAndMakeVisible(applyBtn);
        addAndMakeVisible(cancelBtn);
        setSize(440, 280);
    }

    void setup(size_t index, const juce::String& text, juce::Range<double> range, double step, double value, const juce::String& unit)
    {
        auto& [label, s] = rows[index];
        label.setText(text, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, juce::Colours::white);
        label.setFont(juce::FontOptions(12.0f));
        addAndMakeVisible(label);

        s.setRange(range, step);
        s.setValue(value, juce::dontSendNotification);
        s.setTextValueSuffix(unit);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 22);
        s.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xff3a3a3a));
        s.setColour(juce::Slider::textBoxTextColourId,       juce::Colours::white);
        s.setColour(juce::Slider::textBoxOutlineColourId,    juce::Colour(0xff555555));
        s.setColour(juce::Slider::trackColourId,             juce::Colour(0xff6a90c0));
        addAndMakeVisible(s);
    }

    void close(int result)
    {
        if (auto* window = findParentComponentOfClass<juce::DialogWindow>()) window->exitModalState(result);
    }
};
