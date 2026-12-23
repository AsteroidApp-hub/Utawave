// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// ショートカット一覧の窓。開いたまま本体を操作できる。
// 閉じる操作 (× / 「閉じる」 / Esc) は、どれも onClose に届く (窓を片付けるのは持ち主)
class ShortcutsWindow : public juce::DialogWindow
{
public:
    ShortcutsWindow();
    std::function<void()> onClose;

    void closeButtonPressed() override { if (auto close = onClose) close(); }   // 呼ぶとこの窓ごと片付くので、写しを呼ぶ
    bool escapeKeyPressed() override   { closeButtonPressed(); return true; }
};
