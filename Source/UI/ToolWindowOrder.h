// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

/** 別に開く窓を、メイン画面より手前に保つ。ほかのアプリに切り替えた時は、メイン画面と一緒に後ろへ回す。
    Mac は使っている間だけ手前の層に上げ (ToolWindowOrder_mac.mm)、Windows はメイン画面の持ち物にする (ToolWindowOrder_win.cpp)。 */
class ToolWindowOrder
{
public:
    ToolWindowOrder(juce::TopLevelWindow& window, juce::Component& mainScreen);
    ~ToolWindowOrder();
    void update();   // OS の窓が作り直された時と、表示した時に呼ぶ
    static bool isActive(juce::TopLevelWindow&);   // 今使っている窓か

private:
    juce::TopLevelWindow& window;
    juce::Component::SafePointer<juce::Component> mainScreen;
    friend struct ToolWindowOrderAccess;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToolWindowOrder)
};
