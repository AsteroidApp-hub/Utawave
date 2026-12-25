// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "SettingsLookAndFeel.h"
#include "OpenDialog.h"
#include "../Localisation.h"

// 音の機器を選ぶ画面。曲を開いている時だけサンプリングレートを固定する
class AudioSettingsPage : public juce::Component,
                          private juce::ChangeListener
{
public:
    enum class Mode { startup, project };

    // closed は、機器の選択が終わって画面が消える時に呼ばれる
    AudioSettingsPage(juce::AudioDeviceManager& dm, Mode pageMode, std::function<void()> closed = {})
        : devices(dm), mode(pageMode), onClosed(std::move(closed)),
          selector(std::make_unique<juce::AudioDeviceSelectorComponent>(dm, 0, 2, 2, 2, false, false, false, false))
    {
        setLookAndFeel(&theme);
        addAndMakeVisible(viewport);
        viewport.setViewedComponent(selector.get(), false);
        viewport.setScrollBarsShown(true, false);
        viewport.setScrollBarThickness(9);
        selector->setItemHeight(34);
        closeBtn.setComponentID("close");
        closeBtn.setButtonText(tr(u8"閉じる"));
        closeBtn.onClick = [this] { closeDialog(*this); };
        addAndMakeVisible(closeBtn);
        theme.sizePage(*this, 660, juce::jlimit(400, 560, selector->getHeight() + theme.header + theme.footer + 20));
        refresh();
        refreshSoon();
        devices.addChangeListener(this);
    }

    ~AudioSettingsPage() override
    {
        devices.removeChangeListener(this);
        viewport.setViewedComponent(nullptr, false);
        selector.reset();
        setLookAndFeel(nullptr);
        if (onClosed) onClosed();
    }

    void resized() override
    {
        viewport.setBounds(12, theme.header + 12, getWidth() - 24, getHeight() - theme.header - theme.footer - 20);
        selector->setSize(viewport.getWidth() - viewport.getScrollBarThickness(), viewport.getHeight());
        closeBtn.setBounds(getWidth() - 136, getHeight() - 48, 112, 34);
    }

    void paint(juce::Graphics& g) override
    {
        theme.frame(g, getLocalBounds(), tr(u8"オーディオI/F の設定"));
        g.setColour(theme.mint);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawFittedText(summary, 340, 0, getWidth() - 364, theme.header, juce::Justification::centredRight, 1);
        if (mode == Mode::project)
        {
            g.setColour(theme.text);
            g.setFont(juce::FontOptions(13.0f));
            g.drawFittedText(tr(u8"サンプリングレートはプロジェクト設定により固定されています"),
                             24, getHeight() - theme.footer, getWidth() - 174, theme.footer, juce::Justification::centredLeft, 2);
        }
    }

private:
    void refresh()
    {
        if (mode == Mode::project) lockSampleRate(*selector);
        summary = tr(u8"未選択");
        if (auto* device = devices.getCurrentAudioDevice())
            summary = juce::String(juce::roundToInt(device->getCurrentSampleRate())) + " Hz   /   "
                    + juce::String(device->getCurrentBufferSizeSamples()) + " samples";
        repaint();
    }

    // 機器を替えた時に選択欄が作り直されてから表示を更新する
    void changeListenerCallback(juce::ChangeBroadcaster*) override { refreshSoon(); }
    void refreshSoon()
    {
        juce::MessageManager::callAsync([safe = SafePointer<AudioSettingsPage>(this)] {
            if (safe != nullptr) safe->refresh();
        });
    }

    static void lockSampleRate(juce::Component& c)
    {
        if (auto* box = dynamic_cast<juce::ComboBox*>(&c))
        {
            for (int i = 0; i < box->getNumItems(); ++i)
                if (box->getItemText(i).endsWithIgnoreCase("hz"))   // サンプリングレートの選択肢は「48000 Hz」の形
                {
                    box->setEnabled(false);
                    box->setTooltip(tr(u8"サンプリングレートはプロジェクト設定により固定されています"));
                    break;
                }
        }
        for (auto* child : c.getChildren()) lockSampleRate(*child);
    }

    juce::AudioDeviceManager& devices;
    const Mode mode;
    std::function<void()> onClosed;
    SettingsLookAndFeel theme;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> selector;
    juce::Viewport viewport;
    juce::TextButton closeBtn;
    juce::String summary;
};
