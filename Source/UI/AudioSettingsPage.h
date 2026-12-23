// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"

// 音の機器を選ぶ画面 (曲を開いている時)。サンプリングレートは曲に合わせるので、ここでは選べないようにする
class AudioSettingsPage : public juce::Component,
                          private juce::ChangeListener
{
public:
    // closed は、機器の選択が終わって画面が消える時に呼ばれる
    AudioSettingsPage(juce::AudioDeviceManager& dm, std::function<void()> closed)
        : devices(dm), onClosed(std::move(closed)),
          selector(std::make_unique<juce::AudioDeviceSelectorComponent>(dm, 0, 2, 2, 2, false, false, false, false))
    {
        addAndMakeVisible(*selector);
        selector->setSize(480, 380);                              // 高さは、選択欄の数に合わせて選択部品が決め直す
        setSize(selector->getWidth(), selector->getHeight());
        lockSampleRate(*this);
        lockSoon();   // 選択肢は、出した後に入ることがある
        devices.addChangeListener(this);
    }
    ~AudioSettingsPage() override
    {
        devices.removeChangeListener(this);
        selector.reset();   // 先に、機器の変更を受け取るのを止める
        if (onClosed) onClosed();
    }
    void resized() override { selector->setBounds(getLocalBounds()); }

private:
    // 機器の種類を替えると、選択肢の部品は作り直される
    void changeListenerCallback(juce::ChangeBroadcaster*) override { lockSoon(); }
    void lockSoon()
    {
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<AudioSettingsPage>(this)] { if (safe != nullptr) lockSampleRate(*safe); });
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
        else if (auto* label = dynamic_cast<juce::Label*>(&c); label != nullptr && label->getText().containsIgnoreCase("sample rate"))
            label->setColour(juce::Label::textColourId, juce::Colours::grey.withAlpha(0.6f));
        for (auto* child : c.getChildren()) lockSampleRate(*child);
    }

    juce::AudioDeviceManager&                           devices;
    std::function<void()>                               onClosed;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> selector;
};
