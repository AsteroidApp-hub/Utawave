// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// ms ミリ秒後に fn を 1 回だけ実行する (message thread)。
// juce::Timer::callAfterDelay は、fn の中で案内を出して閉じるまで待つと、その間にもう一度 fn を
// 呼んで自分を二重に片付け、落ちる。片付けが済んでから実行するために 1 段挟む
inline void callLater(int ms, std::function<void()> fn)
{
    juce::Timer::callAfterDelay(ms, [fn = std::move(fn)]() mutable { juce::MessageManager::callAsync(std::move(fn)); });
}
