// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// 設定などの画面を、1 枚の窓として開く (中身は窓が持つ。Esc で閉じる)
inline juce::DialogWindow* openDialog(juce::Component* content, const juce::String& title,
                                      juce::Colour background = juce::Colour(0xff2a2a2a), bool resizable = false)
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(content);
    options.dialogTitle                  = title;
    options.dialogBackgroundColour       = background;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar            = true;
    options.resizable                    = resizable;
    return options.launchAsync();
}

// 画面の中から、自分の窓を閉じる
inline void closeDialog(const juce::Component& content, int result = 0)
{
    if (auto* window = content.findParentComponentOfClass<juce::DialogWindow>()) window->exitModalState(result);
}
