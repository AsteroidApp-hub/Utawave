// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "GridSnapMath.h"

/** ピアノロールの上の段のボタンと箱。押した時にすることは PianoRollEditor が決める。 */
class PianoRollToolbar
{
public:
    PianoRollToolbar();
    void addTo(juce::Component& parent);
    void layout(int width);

    juce::DrawableButton follow { "follow", juce::DrawableButton::ImageOnButtonBackground };   // 再生バーを追う (F)
    juce::DrawableButton pen    { "pen",    juce::DrawableButton::ImageOnButtonBackground };   // ペン (D)
    juce::DrawableButton step   { "step",   juce::DrawableButton::ImageOnButtonBackground };   // ステップ入力 (I)。MIDI キーボードがある時だけ見せる
    juce::ComboBox       grid, stepLength;                                                      // stepLength はステップ入力の間だけ見せる

    static SnapMode chosenIn(const juce::ComboBox& box)             { return (SnapMode) (box.getSelectedId() - 1); }
    static void     showIn(juce::ComboBox& box, SnapMode mode)      { box.setSelectedId((int) mode + 1, juce::dontSendNotification); }
};
