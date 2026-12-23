// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// 使い方のガイド (同梱の HTML) を、普段使っているブラウザで開く
namespace HelpGuide
{
    juce::File bundledFile();                      // 今の言語のもの (無ければ日本語)。同梱されていなければ空
    void open(const juce::String& anchor = {});    // anchor = 開く場所 (HTML の id)
}
